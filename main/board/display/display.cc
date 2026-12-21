// Board wiring and JD9853 panel sequence from Pai Touch (see ../LICENSE).
#include "board/board.h"
#include "board/pins.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_touch_cst826.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "scanout.h"
#include "rotation.h"
#include "spi_dma.h"

namespace {
constexpr int kLcdClockHz = 80000000;
constexpr int kLcdQueueDepth = 2;
static_assert(pai::kWidth % PAI_LCD_TRANSFER_LINES == 0);

struct LcdCommand {
    uint8_t command;
    uint8_t data[32];
    uint8_t length;
    uint16_t delay_ms;
};

// BOE WV020JAU-N80 / JD9853 supplier sequence dated 2024-05-17.
constexpr LcdCommand kLcdCommands[] = {
    {0x01, {}, 0, 10},
    {0xDF, {0x98, 0x53}, 2, 0},
    {0xDE, {0x00}, 1, 0},
    {0xB2, {0x25}, 1, 0},
    {0xB7, {0x00, 0x29, 0x00, 0x51}, 4, 0},
    {0xBB, {0x47, 0x1F, 0x46, 0x71, 0x73, 0xF0}, 6, 0},
    {0xBC, {0x77}, 1, 0},
    {0xC0, {0x44, 0xA4}, 2, 0},
    {0xC1, {0x12}, 1, 0},
    {0xC3, {0x7D, 0x07, 0x14, 0x06, 0xC8, 0x71, 0x6C, 0x77}, 8, 0},
    {0xC4, {0x08, 0x00, 0x94, 0xA9, 0x25, 0x0A, 0x16, 0x79,
            0x25, 0x0A, 0x16, 0x82}, 12, 0},
    {0xC8, {0x3F, 0x33, 0x2B, 0x25, 0x29, 0x28, 0x22, 0x21,
            0x20, 0x1F, 0x1E, 0x14, 0x0F, 0x0A, 0x06, 0x00,
            0x3F, 0x33, 0x2B, 0x25, 0x29, 0x28, 0x22, 0x21,
            0x20, 0x1F, 0x1E, 0x14, 0x0F, 0x0A, 0x06, 0x00}, 32, 0},
    {0xD0, {0x04, 0x06, 0x6B, 0x0F, 0x00}, 5, 0},
    {0xD7, {0x00, 0x30}, 2, 0},
    {0xE6, {0x10}, 1, 0},
    {0xDE, {0x01}, 1, 0},
    {0xB7, {0x03, 0x13, 0xEF, 0x35, 0x35}, 5, 0},
    {0xC1, {0x14, 0x15, 0xC0}, 3, 0},
    {0xC2, {0x06, 0x3A}, 2, 0},
    {0xC4, {0x72, 0x12}, 2, 0},
    {0xC5, {0x03}, 1, 0},
    {0xBB, {0x04}, 1, 0},
    {0xD7, {0x12}, 1, 0},
    {0xBE, {0x00}, 1, 0},
    {0xDE, {0x02}, 1, 0},
    {0xBD, {0x03, 0x53}, 2, 0},
    {0xDE, {0x00}, 1, 0},
    {0x35, {0x00}, 1, 0},
    {0x36, {0x00}, 1, 0},
    {0x3A, {0x05}, 1, 0},
    {0x2A, {0x00, 0x00, 0x00, 0xEF}, 4, 0},
    {0x2B, {0x00, 0x00, 0x01, 0x27}, 4, 0},
    {0x11, {}, 0, 120},
    {0xDE, {0x03}, 1, 0},
    {0xB5, {0x23}, 1, 0},
    {0xDE, {0x00}, 1, 0},
    {0x29, {}, 0, 1},
};

// The presenter applies the fixed panel mount rotation outside LVGL. Undo
// the same quarter-turn for the controller's native 240x296 coordinates.
void ReadTouch(lv_indev_t* input, lv_indev_data_t* data) {
    auto touch = static_cast<esp_lcd_touch_handle_t>(lv_indev_get_driver_data(input));
    esp_lcd_touch_point_data_t point{};
    uint8_t count = 0;
    data->state = LV_INDEV_STATE_RELEASED;
    if (esp_lcd_touch_read_data(touch) != ESP_OK ||
        esp_lcd_touch_get_data(touch, &point, &count, 1) != ESP_OK || !count ||
        point.x >= pai::kHeight || point.y >= pai::kWidth) return;
    auto point_ui = pai::ToLogical(point.x, point.y);
    data->point = {point_ui.x, point_ui.y};
    data->state = LV_INDEV_STATE_PRESSED;
}

bool InitTouch(lv_display_t* display) {
    esp_lcd_touch_handle_t touch = nullptr;
    i2c_master_bus_handle_t bus = nullptr;
    esp_lcd_panel_io_handle_t touch_io = nullptr;
    i2c_master_bus_config_t bus_config = {};
    bus_config.i2c_port = PAI_TOUCH_I2C_PORT;
    bus_config.sda_io_num = PAI_TOUCH_SDA;
    bus_config.scl_io_num = PAI_TOUCH_SCL;
    bus_config.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_config.glitch_ignore_cnt = 7;
    bus_config.flags.enable_internal_pullup = true;
    if (i2c_new_master_bus(&bus_config, &bus) != ESP_OK) return false;

    esp_lcd_panel_io_i2c_config_t io = {};
    io.dev_addr = ESP_LCD_TOUCH_IO_I2C_CST826_ADDRESS;
    io.control_phase_bytes = 1;
    io.lcd_cmd_bits = 8;
    io.flags.disable_control_phase = true;
    io.scl_speed_hz = 400000;
    if (esp_lcd_new_panel_io_i2c(bus, &io, &touch_io) != ESP_OK) return false;
    esp_lcd_touch_config_t touch_config = {};
    touch_config.x_max = pai::kHeight;
    touch_config.y_max = pai::kWidth;
    touch_config.rst_gpio_num = PAI_TOUCH_RESET;
    touch_config.int_gpio_num = PAI_TOUCH_INTERRUPT;
    if (esp_lcd_touch_new_i2c_cst826(touch_io, &touch_config, &touch) != ESP_OK) return false;
    lvgl_port_lock(0);
    lv_indev_t* input = lv_indev_create();
    if (input) {
        lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
        lv_indev_set_display(input, display);
        lv_indev_set_driver_data(input, touch);
        lv_indev_set_read_cb(input, ReadTouch);
        lv_timer_set_period(lv_indev_get_read_timer(input), 5);
    }
    lvgl_port_unlock();
    return input != nullptr;
}
} // namespace

void pai::InitDisplay() {
    const ledc_timer_config_t backlight_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 25000,
        .clk_cfg = LEDC_AUTO_CLK,
        .deconfigure = false,
    };
    ledc_channel_config_t backlight_channel = {};
    backlight_channel.gpio_num = PAI_LCD_BACKLIGHT;
    backlight_channel.speed_mode = LEDC_LOW_SPEED_MODE;
    backlight_channel.channel = LEDC_CHANNEL_0;
    backlight_channel.timer_sel = LEDC_TIMER_0;
    ESP_ERROR_CHECK(ledc_timer_config(&backlight_timer));
    ESP_ERROR_CHECK(ledc_channel_config(&backlight_channel));

    spi_bus_config_t bus = {};
    bus.mosi_io_num = PAI_LCD_MOSI;
    bus.miso_io_num = GPIO_NUM_NC;
    bus.sclk_io_num = PAI_LCD_CLOCK;
    bus.quadwp_io_num = GPIO_NUM_NC;
    bus.quadhd_io_num = GPIO_NUM_NC;
    bus.max_transfer_sz = kPaiLcdTransferBytes;
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io = {};
    io.cs_gpio_num = PAI_LCD_CS;
    io.dc_gpio_num = PAI_LCD_DC;
    io.spi_mode = 3;
    io.pclk_hz = kLcdClockHz;
    io.trans_queue_depth = kLcdQueueDepth;
    io.lcd_cmd_bits = 8;
    io.lcd_param_bits = 8;
    esp_lcd_panel_io_handle_t panel_io = nullptr;
    esp_lcd_panel_handle_t panel = nullptr;
    io.flags.psram_dma_direct = true;
    PaiTouchDisplayDmaBeginBinding(SPI2_HOST);
    auto io_result = esp_lcd_new_panel_io_spi(SPI2_HOST, &io, &panel_io);
    PaiTouchDisplayDmaEndBinding();
    ESP_ERROR_CHECK(io_result);

    esp_lcd_panel_dev_config_t panel_config = {};
    panel_config.reset_gpio_num = PAI_LCD_RESET;
    panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_config.bits_per_pixel = 16;
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io, &panel_config, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    vTaskDelay(pdMS_TO_TICKS(120));
    for (const auto& command : kLcdCommands) {
        ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(
            panel_io, command.command,
            command.length == 0 ? nullptr : command.data, command.length));
        if (command.delay_ms != 0) vTaskDelay(pdMS_TO_TICKS(command.delay_ms));
    }
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, false));
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel, false));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, false, false));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

    lvgl_port_cfg_t port = ESP_LVGL_PORT_INIT_CONFIG();
    port.task_affinity = 1;
    port.timer_period_ms = 2;
    port.task_max_sleep_ms = 100;
    port.task_stack = 10240;
    ESP_ERROR_CHECK(lvgl_port_init(&port));
    lvgl_port_lock(0);
    lv_display_t* display = pai::InitScanout(panel_io);
    lvgl_port_unlock();
    if (!InitTouch(display)) ESP_LOGW("pai", "CST826 unavailable");
    else ESP_LOGI("pai", "JD9853 296x240 and CST826 ready");
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 615));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0));
}
