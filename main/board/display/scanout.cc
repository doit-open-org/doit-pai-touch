// SPDX-License-Identifier: Apache-2.0
#include "scanout.h"
#include "rotation.h"
#include "board/pins.h"
#include "spi_dma.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_commands.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace pai {
namespace {
constexpr char kTag[] = "scanout";
constexpr size_t kFrameBytes = kWidth * kHeight * sizeof(uint16_t);
constexpr int kSplit = (kWidth / 2 / kTileSize) * kTileSize;
static_assert(kFrameBytes % kPaiLcdTransferBytes == 0);

struct Frame {
    uint16_t* pixels;
    // Each physical buffer may have skipped different LVGL updates.
    Rows dirty{0, kHeight};
};
Frame frames[2];
uint16_t* logical;
esp_lcd_panel_io_handle_t panel;
QueueHandle_t available, ready;
SemaphoreHandle_t rotated, te;
TaskHandle_t worker;
Frame* job;
volatile uint32_t te_count;

uint16_t* AllocateFrame() {
    auto* ptr = heap_caps_aligned_calloc(64, 1, kFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_ERROR_CHECK(ptr ? ESP_OK : ESP_ERR_NO_MEM);
    return static_cast<uint16_t*>(ptr);
}

void RotateSecondHalf(void*) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        RotateColumns(logical, job->pixels, kSplit, kWidth, job->dirty);
        xSemaphoreGive(rotated);
    }
}

void Flush(lv_display_t* display, const lv_area_t* area, uint8_t*) {
    // Direct mode has one persistent logical framebuffer. LVGL may report
    // several areas for the same refresh, so rotate only on its last flush.
    for (auto& frame : frames) frame.dirty.Include({area->y1, area->y2 + 1});
    if (lv_display_flush_is_last(display)) {
        // Reuse a frame still waiting in the queue before blocking on DMA.
        // Only the submit task can release a frame that is on the wire.
        if (!xQueueReceive(ready, &job, 0)) xQueueReceive(available, &job, portMAX_DELAY);
        xTaskNotifyGive(worker);
        RotateColumns(logical, job->pixels, 0, kSplit, job->dirty);
        xSemaphoreTake(rotated, portMAX_DELAY);
        job->dirty = {};
        xQueueSend(ready, &job, portMAX_DELAY);
    }
    lv_display_flush_ready(display);
}

void IRAM_ATTR OnTe(void*) {
    BaseType_t wake = pdFALSE;
    te_count = te_count + 1;
    xSemaphoreGiveFromISR(te, &wake);
    if (wake) portYIELD_FROM_ISR();
}

void WaitForTe() {
    static unsigned missed;
    xSemaphoreTake(te, 0);
    const uint32_t before = te_count;
    while (te_count == before) {
        if (!xSemaphoreTake(te, pdMS_TO_TICKS(45))) {
            if (te_count == before && missed++ % 60 == 0)
                ESP_LOGW(kTag, "Timeout waiting for GPIO39 TE (%u)", missed);
            return;
        }
    }
}

esp_err_t SendFrame(const uint16_t* frame) {
    constexpr uint8_t cols[] = {0, 0, (kHeight - 1) >> 8, uint8_t(kHeight - 1)};
    constexpr uint8_t rows[] = {0, 0, (kWidth - 1) >> 8, uint8_t(kWidth - 1)};
    auto err = esp_lcd_panel_io_tx_param(panel, LCD_CMD_CASET, cols, sizeof(cols));
    if (err == ESP_OK) err = esp_lcd_panel_io_tx_param(panel, LCD_CMD_RASET, rows, sizeof(rows));
    // IDF 6.2 queues one transaction per tx_color. Keep the address window
    // active across all chunks, with exactly one RAMWR and one TE per frame.
    auto* bytes = reinterpret_cast<const uint8_t*>(frame);
    for (size_t pos = 0; err == ESP_OK && pos < kFrameBytes; pos += kPaiLcdTransferBytes) {
        err = esp_lcd_panel_io_tx_color(panel, pos ? -1 : LCD_CMD_RAMWR, bytes + pos, kPaiLcdTransferBytes);
    }
    // A commandless polling transfer drains both in-flight SPI descriptors.
    while (esp_lcd_panel_io_tx_param(panel, -1, nullptr, 0) != ESP_OK) {
        err = ESP_FAIL;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return err;
}

void Submit(void*) {
    unsigned completed = 0;
    for (;;) {
        Frame* frame;
        xQueueReceive(ready, &frame, portMAX_DELAY);
        for (int attempt = 0; attempt < 3; ++attempt) {
            const auto faults = PaiTouchDisplayDmaFaults();
            WaitForTe();
            const auto start = esp_timer_get_time();
            const auto result = SendFrame(frame->pixels);
            if (result == ESP_OK && faults == PaiTouchDisplayDmaFaults()) {
                ++completed;
                if (completed == 2 || completed % 500 == 0)
                    ESP_LOGI(kTag, "frames=%u TE=%u transfer=%u us DMA faults=%u",
                             completed, unsigned(te_count), unsigned(esp_timer_get_time() - start),
                             unsigned(faults));
                break;
            }
            ESP_LOGW(kTag, "Frame attempt %d failed (%s), SRAM staging=%d",
                     attempt + 1, esp_err_to_name(result), PaiTouchDisplayDmaUsesStaging());
        }
        xQueueSend(available, &frame, portMAX_DELAY);
    }
}
} // namespace

lv_display_t* InitScanout(esp_lcd_panel_io_handle_t io) {
    panel = io;
    logical = AllocateFrame();
    available = xQueueCreate(2, sizeof(Frame*));
    ready = xQueueCreate(1, sizeof(Frame*));
    rotated = xSemaphoreCreateBinary();
    te = xSemaphoreCreateBinary();
    ESP_ERROR_CHECK(available && ready && rotated && te ? ESP_OK : ESP_ERR_NO_MEM);
    for (auto& frame : frames) {
        frame.pixels = AllocateFrame();
        auto* ptr = &frame;
        xQueueSend(available, &ptr, 0);
    }
    gpio_config_t config = {};
    config.mode = GPIO_MODE_INPUT;
    config.pin_bit_mask = 1ULL << PAI_LCD_TE;
    config.intr_type = GPIO_INTR_POSEDGE;
    ESP_ERROR_CHECK(gpio_config(&config));
    auto err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (err != ESP_ERR_INVALID_STATE) ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(gpio_isr_handler_add(PAI_LCD_TE, OnTe, nullptr));
    const uint8_t mode = 0;
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, LCD_CMD_TEON, &mode, 1));

    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(RotateSecondHalf, "lcd_rotate", 3072, nullptr,
                    4, &worker, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(Submit, "lcd_submit", 4096, nullptr, 5, nullptr)
                    == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    auto* display = lv_display_create(kWidth, kHeight);
    ESP_ERROR_CHECK(display ? ESP_OK : ESP_ERR_NO_MEM);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, logical, nullptr, kFrameBytes, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, Flush);
    lv_timer_set_period(lv_display_get_refr_timer(display), 12);
    return display;
}
} // namespace pai
