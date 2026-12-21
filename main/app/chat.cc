#include "app/chat.h"
#include "app/session.h"
#include "app/speaker.h"
#include "app/ui.h"
#include "board/board.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_xiaozhi_chat.h"
#include "esp_xiaozhi_info.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "opus.h"
#include "wifi/manager.h"
#include <atomic>
#include <cstring>

namespace {
using ui::State;
constexpr char TAG[] = "xiaozhi";
constexpr int kSilenceMs = 30000;
auto& wifi = pai_wifi::Manager::GetInstance();
esp_xiaozhi_chat_handle_t client;
bool mqtt;
int frame_ms = 60;
std::atomic<bool> connected{false}, failed{false}, accepting{false};
struct WakeRequest {
    char word[32];
};
QueueHandle_t wake_requests;
chat::Session session;
using Phase = chat::Session::Phase;

int64_t Now() { return esp_timer_get_time() / 1000; }
void Delay(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

void Connection(void*, esp_event_base_t, int32_t id, void*) {
    if (id == ESP_XIAOZHI_CHAT_EVENT_CONNECTED) connected = true;
    if (id == ESP_XIAOZHI_CHAT_EVENT_DISCONNECTED) connected = false;
}

void Event(esp_xiaozhi_chat_event_t id, void* data, void*) {
    if (id == ESP_XIAOZHI_CHAT_EVENT_CHAT_ERROR) {
        auto* error = static_cast<esp_xiaozhi_chat_error_info_t*>(data);
        if (error) ESP_LOGW(TAG, "%s: %s", error->source, esp_err_to_name(error->code));
        failed = true;
    } else if (id == ESP_XIAOZHI_CHAT_EVENT_CHAT_TTS_STATE && data) {
        auto* t = static_cast<esp_xiaozhi_chat_tts_state_t*>(data);
        if (t->state == ESP_XIAOZHI_CHAT_TTS_STATE_START) {
            session.Reply();
        } else if (t->state == ESP_XIAOZHI_CHAT_TTS_STATE_STOP) {
            session.Drain();
        }
    } else if (id == ESP_XIAOZHI_CHAT_EVENT_CHAT_TEXT && data) {
        auto* text = static_cast<esp_xiaozhi_chat_text_data_t*>(data);
        bool user = text->role == ESP_XIAOZHI_CHAT_TEXT_ROLE_USER;
        if (!text->text) return;
        if (user) session.Transcript(text->text);
        else session.Reply(text->text);
        ESP_LOGI(TAG, "%s text received", user ? "STT" : "TTS");
    }
}

esp_err_t Bootstrap() {
    ui::Show(State::Connecting);
    esp_xiaozhi_chat_info_t info{};
    auto ret = esp_xiaozhi_chat_get_info(&info);
    if (ret == ESP_OK && (info.has_activation_code || info.has_activation_challenge)) {
        ui::Show(State::Activation, info.activation_code ? info.activation_code : "");
        ESP_LOGI(TAG, "Activation pending. Check the display.");
        for (int n = 0; n < 30 && wifi.IsConnected(); ++n) {
            Delay(3000);
            if (!info.has_activation_challenge) break;
            ret = esp_xiaozhi_chat_activate(&info, nullptr);
            if (ret != ESP_ERR_TIMEOUT) break;
        }
        esp_xiaozhi_chat_free_info(&info);
        // Re-fetch credentials after activation or when the code expires.
        return ESP_ERR_NOT_FINISHED;
    }
    if (ret == ESP_OK && !info.has_mqtt_config && !info.has_websocket_config)
        ret = ESP_ERR_NOT_FOUND;
    if (ret == ESP_OK) {
        esp_xiaozhi_chat_config_t cfg = ESP_XIAOZHI_CHAT_DEFAULT_CONFIG();
        cfg.audio_callback = speaker::Receive;
        cfg.event_callback = Event;
        cfg.has_mqtt_config = mqtt = info.has_mqtt_config;
        cfg.has_websocket_config = info.has_websocket_config;
        ESP_LOGI(TAG, "Bootstrap OK, using %s", mqtt ? "MQTT + UDP" : "WebSocket");
        ret = esp_xiaozhi_chat_init(&cfg, &client);
    }
    esp_xiaozhi_chat_free_info(&info);
    if (ret != ESP_OK) return ret;
    connected = failed = false;
    ret = esp_xiaozhi_chat_start(client);
    if (ret != ESP_OK) return ret;
    const auto deadline = Now() + 18000;
    while (wifi.IsConnected() && !connected && !failed && Now() < deadline) Delay(50);
    return connected ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t Listen() {
    if (session.Current() != Phase::Listening) return ESP_OK;
    pai::FlushMic();
    auto ret = esp_xiaozhi_chat_send_start_listening(client, ESP_XIAOZHI_CHAT_LISTENING_MODE_AUTO);
    if (ret == ESP_OK) {
        session.Listening();
        ESP_LOGI(TAG, "Listening");
    }
    return ret;
}

esp_err_t Talk(const char* word) {
    session.Open();
    esp_xiaozhi_chat_audio_t input{};
    input.format = "opus";
    input.sample_rate = 16000;
    input.channels = 1;
    input.frame_duration = frame_ms;
    auto ret = esp_xiaozhi_chat_open_audio_channel(client, &input, nullptr, 0);
    if (ret != ESP_OK) return ret;
    esp_xiaozhi_chat_audio_t output{};
    esp_xiaozhi_chat_get_audio_params(client, &output);
    ESP_LOGI(TAG, "Channel open, Opus TX %d ms, RX %d Hz / %d ms", frame_ms,
             output.sample_rate, output.frame_duration);
    if (!output.format || strcmp(output.format, "opus")) return ESP_ERR_NOT_SUPPORTED;
    if (ui::InSettings() || !session.Activate()) return ESP_OK;
    if (*word) ret = esp_xiaozhi_chat_send_wake_word(client, word);
    if (ret == ESP_OK) ret = Listen();
    int64_t deadline = Now() + kSilenceMs;
    int64_t drain_since = 0;
    unsigned sent = 0;
    uint8_t packet[1500];
    while (ret == ESP_OK && !failed && wifi.IsConnected() && pai::Ready() &&
           !ui::InSettings() && session.Current() != Phase::Closing &&
           esp_xiaozhi_chat_is_audio_channel_opened(client)) {
        WakeRequest command{};
        if (xQueueReceive(wake_requests, &command, pdMS_TO_TICKS(8))) {
            // Another hardware wake during a reply interrupts the current answer.
            if (session.Interrupt()) {
                ret = esp_xiaozhi_chat_send_abort_speaking(client,
                    ESP_XIAOZHI_CHAT_ABORT_SPEAKING_REASON_WAKE_WORD_DETECTED);
                if (ret == ESP_OK && session.Activate()) ret = Listen();
            }
            deadline = Now() + kSilenceMs;
            continue;
        }
        const auto state = session.Current();
        if (state == Phase::Closing) break;
        if (state == Phase::Draining) {
            if (!drain_since) drain_since = Now();
            if (Now() - drain_since >= 200 && !speaker::Busy() && session.Resume()) {
                speaker::Report();
                ret = Listen();
                deadline = Now() + kSilenceMs;
            }
        } else {
            drain_since = 0;
            if (state == Phase::Listening && !speaker::Busy()) {
                const int n = pai::ReadMic(packet, sizeof(packet));
                if (n > 0 && session.Current() == Phase::Listening) {
                    ret = esp_xiaozhi_chat_send_audio_data(client,
                        reinterpret_cast<const char*>(packet), n);
                    if (ret == ESP_OK && ++sent == 1) ESP_LOGI(TAG, "First mic packet sent (%d bytes)", n);
                }
            }
        }
        if (speaker::Busy()) deadline = Now() + kSilenceMs;
        if (Now() >= deadline) break;
    }
    ESP_LOGI(TAG, "End of conversation (%u microphone packets sent)", sent);
    return ret;
}

void Serve() {
    ESP_LOGI(TAG, "Transport connected");
    xQueueReset(wake_requests);
    session.Ready();
    accepting = true;
    while (wifi.IsConnected() && !failed && (connected || !mqtt)) {
        WakeRequest command{};
        if (!xQueueReceive(wake_requests, &command, pdMS_TO_TICKS(150))) {
            pai::FlushMic();
            continue;
        }
        if (ui::InSettings() || !pai::Ready()) continue;
        // Avoid AP beacon buffering during a real-time UDP conversation.
        wifi_ps_type_t power_save = WIFI_PS_MIN_MODEM;
        esp_wifi_get_ps(&power_save);
        esp_wifi_set_ps(WIFI_PS_NONE);
        auto ret = Talk(command.word);
        // "listen.stop" submits an utterance for a response. Ending the
        // conversation cancels it instead, then closes the session (goodbye).
        session.Close();
        pai::FlushMic();
        if (esp_xiaozhi_chat_is_audio_channel_opened(client)) {
            auto aborted = esp_xiaozhi_chat_send_abort_speaking(client,
                ESP_XIAOZHI_CHAT_ABORT_SPEAKING_REASON_STOP_LISTENING);
            if (aborted != ESP_OK) ESP_LOGW(TAG, "Abort: %s", esp_err_to_name(aborted));
        }
        auto closed = esp_xiaozhi_chat_close_audio_channel(client);
        esp_wifi_set_ps(power_save);
        xQueueReset(wake_requests);
        if (ret != ESP_OK || closed != ESP_OK) {
            ESP_LOGW(TAG, "Channel: %s, close: %s", esp_err_to_name(ret), esp_err_to_name(closed));
            failed = true;
            break;
        }
        session.Ready();
        ESP_LOGI(TAG, "Channel closed, ready for wake");
    }
    accepting = false;
}

void CheckMic() {
    // Some JL701 firmware answers the 20 ms request with 60 ms SILK packets.
    // Use the actual Opus TOC to describe the wire format in the cloud hello.
    uint8_t data[1500];
    int64_t deadline = Now() + 6000;
    while (Now() < deadline) {
        const int n = pai::ReadMic(data, sizeof(data));
        if (n > 0) {
            int samples = opus_packet_get_nb_samples(data, n, 16000);
            if (samples == 320 || samples == 640 || samples == 960) {
                frame_ms = samples / 16;
                ESP_LOGI(TAG, "JL701 microphone: Opus %d ms (%d bytes)", frame_ms, n);
                return;
            }
        }
        Delay(20);
    }
    ESP_LOGW(TAG, "No microphone packet yet, assuming %d ms", frame_ms);
}
} // namespace

void chat::Init() {
    wake_requests = xQueueCreate(1, sizeof(WakeRequest));
    ESP_ERROR_CHECK(wake_requests ? ESP_OK : ESP_ERR_NO_MEM);
    esp_xiaozhi_protocol_capabilities_t caps{};
    caps.udp_probe = true;
    ESP_ERROR_CHECK(esp_xiaozhi_protocol_set_capabilities(&caps));
    ESP_ERROR_CHECK(esp_event_handler_register(ESP_XIAOZHI_CHAT_EVENTS, ESP_EVENT_ANY_ID,
                                               Connection, nullptr));
}

void chat::Wake(const char* word) {
    if (!accepting || ui::InSettings() || session.Current() == Phase::Closing) return;
    WakeRequest cmd{};
    strlcpy(cmd.word, word, sizeof(cmd.word));
    xQueueOverwrite(wake_requests, &cmd);
}

void chat::End() {
    // Cancellation is latched independently of wake events. The chat task
    // observes it within its next poll and owns all network shutdown calls.
    if (session.Close()) ESP_LOGI(TAG, "End requested");
}

void chat::Run() {
    CheckMic();
    for (;;) {
        if (!wifi.IsConnected()) {
            ui::Show(State::Offline);
            while (!wifi.IsConnected()) Delay(200);
        }
        esp_err_t ret = Bootstrap();
        if (ret == ESP_ERR_NOT_FINISHED) continue;
        if (ret == ESP_OK) Serve();
        else ESP_LOGW(TAG, "Startup: %s", esp_err_to_name(ret));
        if (client) {
            // The component retains its handle when shutdown times out.
            while (esp_xiaozhi_chat_deinit(client) != ESP_OK) Delay(500);
            client = 0;
        }
        if (wifi.IsConnected()) {
            ui::Show(State::Error, "请检查 Wi-Fi 和小智服务");
            Delay(5000);
        }
    }
}
