#include "app/speaker.h"
#include "app/soft_start.h"
#include "board/board.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "opus.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>

namespace {
constexpr int kSamples = speaker::SoftStart::kBlockSamples;
constexpr int kPreroll = 24;  // 240 ms to absorb network and decoder jitter
struct Packet {
    unsigned generation;
    int len;
    uint8_t bytes[];
};
struct Block {
    unsigned generation;
    int16_t pcm[kSamples];
};
QueueHandle_t packets, blocks;
std::atomic<unsigned> generation{0}; // Odd during a session, even when closed.
std::atomic<int> pending{0};
std::atomic<uint32_t> last_play_ms{0};
std::atomic<unsigned> sent{0}, rejected{0}, max_decode_us{0}, max_gap_us{0}, breaks{0};

uint32_t Millis() { return esp_timer_get_time() / 1000; }

void Decode(void*) {
    // libopus converts even a 24/48 kHz server stream to the JL701 rate.
    int err;
    auto* decoder = opus_decoder_create(16000, 1, &err);
    ESP_ERROR_CHECK(decoder ? ESP_OK : ESP_ERR_NO_MEM);
    static int16_t pcm[1920]; // 120 ms, the maximum duration of an Opus packet.
    unsigned previous = 0;
    Block block{};
    int used = 0;
    for (;;) {
        Packet* p = nullptr;
        xQueueReceive(packets, &p, portMAX_DELAY);
        if (p->generation == generation.load()) {
            if (previous != p->generation) {
                opus_decoder_ctl(decoder, OPUS_RESET_STATE);
                previous = block.generation = p->generation;
                used = 0;
            }
            const auto start = esp_timer_get_time();
            int samples = opus_decode(decoder, p->bytes, p->len, pcm, 1920, 0);
            unsigned elapsed = esp_timer_get_time() - start;
            if (elapsed > max_decode_us) max_decode_us = elapsed;
            if (samples < 0) ++rejected;
            for (int i = 0; i < samples && previous == generation.load();) {
                int count = std::min(kSamples - used, samples - i);
                memcpy(block.pcm + used, pcm + i, count * sizeof(int16_t));
                used += count;
                i += count;
                if (used == kSamples) {
                    ++pending;
                    xQueueSend(blocks, &block, portMAX_DELAY);
                    used = 0;
                }
            }
        }
        free(p);
        --pending;
    }
}

void WaitForNextBlock(TickType_t& clock) {
    // Keep one clock through silence and speech. Avoid a burst after a stall.
    const auto now = xTaskGetTickCount();
    if (now - clock >= pdMS_TO_TICKS(10)) clock = now;
    xTaskDelayUntil(&clock, pdMS_TO_TICKS(10));
}

void Transmit(void*) {
    static constexpr int16_t silence[kSamples]{};
    speaker::SoftStart startup;
    Block block;
    unsigned playing = 0;
    int64_t last = 0;
    TickType_t clock = 0;
    for (;;) {
        // Once started, the queue provides the next block before its deadline.
        // Wait briefly for a late packet before starting a new buffered burst.
        if (!xQueueReceive(blocks, &block, playing ? pdMS_TO_TICKS(12) : portMAX_DELAY)) {
            playing = 0;
            continue;
        }
        if (block.generation != playing && block.generation == generation.load()) {
            const bool first = startup.Begin(block.generation);
            const auto start = Millis();
            int silent_blocks = 0;
            clock = xTaskGetTickCount();
            // Prime the JL701 while filling the existing jitter buffer. Keep
            // the first voice block intact and check cancellation every 10 ms.
            while (block.generation == generation.load()) {
                const bool buffered = uxQueueMessagesWaiting(blocks) + 1 >= kPreroll ||
                                      Millis() - start >= 285;
                if (buffered && (!first || silent_blocks >= speaker::SoftStart::kSilentBlocks)) break;
                if (first) {
                    if (!pai::WritePcm(silence, kSamples)) ++rejected;
                    ++silent_blocks;
                    WaitForNextBlock(clock);
                } else {
                    vTaskDelay(pdMS_TO_TICKS(3));
                }
            }
            if (block.generation == generation.load()) {
                if (!first && sent.load()) ++breaks;
                else last = 0;
                playing = block.generation;
                if (!first) clock = xTaskGetTickCount();
            }
        }
        if (block.generation == generation.load()) {
            startup.Apply(block.pcm, kSamples);
            auto now = esp_timer_get_time();
            const unsigned gap = last ? now - last : 0;
            if (gap > max_gap_us) max_gap_us = gap;
            last = now;
            if (!pai::WritePcm(block.pcm, kSamples)) ++rejected;
            ++sent;
            WaitForNextBlock(clock);
            last_play_ms = Millis();
        }
        --pending;
    }
}
} // namespace

void speaker::Init() {
    packets = xQueueCreate(256, sizeof(Packet*));
    blocks = xQueueCreateWithCaps(96, sizeof(Block), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_ERROR_CHECK(packets && blocks ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(Decode, "opus_out", 24576, nullptr, 6, nullptr, 1)
                    == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(Transmit, "jl701_pcm", 4096, nullptr, 11, nullptr, 1)
                    == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}

void speaker::Begin() { generation.fetch_or(1); }
void speaker::Stop() {
    if (generation.load() & 1) ++generation;
}

bool speaker::Busy() {
    // Leave time for the JL701 and late UDP packets after the MQTT stop event.
    return pending.load() || Millis() - last_play_ms.load() < 180;
}

void speaker::Report() {
    unsigned count = sent.exchange(0);
    ESP_LOGI("speaker", "PCM %u ms, max gap %u us, rebuffer %u, max decode %u us, errors %u",
             count * 10, max_gap_us.exchange(0), breaks.exchange(0),
             max_decode_us.exchange(0), rejected.exchange(0));
}

void speaker::Receive(const uint8_t* data, int len, void*) {
    // The transport owns data only until this callback returns. Never wait for UART.
    const unsigned current = generation.load();
    if (!(current & 1) || !data || len <= 0 || len > 1500) return;
    auto* p = static_cast<Packet*>(heap_caps_malloc(sizeof(Packet) + len, MALLOC_CAP_SPIRAM));
    if (!p) { ++rejected; return; }
    p->generation = current;
    p->len = len;
    memcpy(p->bytes, data, len);
    ++pending;
    if (xQueueSend(packets, &p, 0) != pdTRUE) {
        --pending;
        free(p);
        ++rejected;
    }
}
