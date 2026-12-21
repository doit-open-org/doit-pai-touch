// JL701 audio and wake word adapters for Pai Touch.
#include "board/board.h"
#include "board/pins.h"
#include "jl701_audio_link.h"
#include "rpc_701.h"
#include "rpc_wrap.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace {
constexpr char TAG[] = "pai_voice";
pai::WakeHandler on_wake;
std::mutex lock;
wake_word_list_t catalog{};
bool have_sequence;
uint32_t last_sequence;
int64_t last_wake;

bool IsWakeWord(const wake_word_info_t& entry) {
    // JL701 type 0 is a wake word. Other entries are offline commands.
    size_t n = strnlen(entry.word_name, sizeof(entry.word_name));
    return entry.type == 0 && n > 0 && n < 32;
}

void Recognized(void*, esp_event_base_t, int32_t id, void* data) {
    if (!data || !pai::Ready()) return;
    auto* ex = id == VB_EVT_ASR_WORD_EX ? static_cast<event_asr_word_ex_t*>(data) : nullptr;
    auto* old = static_cast<event_asr_word_t*>(data);
    const char* word = ex ? ex->word : old->word;
    size_t len = ex ? ex->word_len : old->word_len;
    if (!len || len >= 32 || strnlen(word, 32) != len) return;
    {
        std::lock_guard guard(lock);
        bool match = false;
        for (size_t i = 0; i < catalog.n_words; ++i) {
            const auto& entry = catalog.words_list[i];
            if (IsWakeWord(entry) && !strcmp(entry.word_name, word)) {
                match = true;
                break;
            }
        }
        if (!match) return;
        if (ex) {
            if (have_sequence && ex->seq == last_sequence) return;
            have_sequence = true;
            last_sequence = ex->seq;
        }
        const auto now = esp_timer_get_time();
        if (last_wake && now - last_wake < 800000) return;
        last_wake = now;
    }
    ESP_LOGI(TAG, "Wake: %s", word);
    on_wake(word);
}

// A catalog RPC may time out. Never run it on the UART, event or heartbeat task.
void WatchLink(void*) {
    int64_t retry = 0;
    for (;;) {
        if (!pai::Ready()) {
            std::lock_guard guard(lock);
            free(catalog.words_list);
            catalog = {};
            have_sequence = false;
            retry = 0;
        } else if (!catalog.n_words && esp_timer_get_time() >= retry) {
            wake_word_list_t list{};
            int result = rpc_get_wake_word_list(&list);
            size_t found = 0;
            if (result == RPC_ERR_SUCCESS && list.words_list) {
                for (size_t i = 0; i < list.n_words; ++i) {
                    if (IsWakeWord(list.words_list[i])) {
                        ESP_LOGI(TAG, "Wake word: %s", list.words_list[i].word_name);
                        ++found;
                    }
                }
            }
            if (found) {
                std::lock_guard guard(lock);
                catalog = list;
            } else {
                ESP_LOGW(TAG, "No wake words (%d), retrying. Touch is available.", result);
                free(list.words_list);
                retry = esp_timer_get_time() + 10000000;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
} // namespace

void pai::InitVoice(WakeHandler wake) {
    on_wake = wake;
    const jl701_audio_link_config_t config{
        .uart_num = PAI_JL701_UART,
        .tx_pin = PAI_JL701_TX,
        .rx_pin = PAI_JL701_RX,
        .baud_rate = PAI_JL701_BAUD,
        .pa_io = -1,
        .pa_en_level = 0,
        .volume_percent = 55,
    };
    ESP_ERROR_CHECK(jl701_audio_link_start(&config) ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(esp_event_handler_register(RPC_VB_EVENT, VB_EVT_ASR_WORD, Recognized, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_register(RPC_VB_EVENT, VB_EVT_ASR_WORD_EX, Recognized, nullptr));
    ESP_ERROR_CHECK(xTaskCreate(WatchLink, "jl701_words", 4096, nullptr, 3, nullptr) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
}

void pai::FirstWakeWord(char (&word)[32]) {
    std::lock_guard guard(lock);
    word[0] = 0;
    for (size_t i = 0; i < catalog.n_words; ++i) {
        if (IsWakeWord(catalog.words_list[i])) {
            strlcpy(word, catalog.words_list[i].word_name, sizeof(word));
            break;
        }
    }
}

bool pai::Ready() { return jl701_audio_link_ready(); }
void pai::FlushMic() { audio_opus_frame_flush(); }
int pai::ReadMic(uint8_t* packet, size_t capacity) {
    return audio_opus_frame_try_read(packet, capacity);
}
bool pai::WritePcm(const int16_t* pcm, size_t samples) {
    return jl701_audio_link_write_pcm(pcm, samples);
}
