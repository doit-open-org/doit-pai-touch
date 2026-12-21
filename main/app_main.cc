#include "app/chat.h"
#include "app/speaker.h"
#include "app/ui.h"
#include "board/board.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "nvs_flash.h"
#include "wifi/manager.h"

extern "C" void app_main() {
    // The factory NVS also contains the device identity. Never erase it on error.
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    chat::Init();
    pai::InitVoice(chat::Wake);
    pai::InitDisplay();
    speaker::Init();

    auto& wifi = pai_wifi::Manager::GetInstance();
    pai_wifi::Config cfg;
    cfg.ssid_prefix = "PaiTouch";
    cfg.station_for_picker = true;
    ESP_ERROR_CHECK(wifi.Initialize(cfg) ? ESP_OK : ESP_FAIL);
    esp_sntp_config_t clock = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    clock.start = false;
    clock.wait_for_sync = false;
    ESP_ERROR_CHECK(esp_netif_sntp_init(&clock));
    wifi.SetEventCallback([](pai_wifi::Event event) {
        if (event == pai_wifi::Event::Connected) {
            ESP_LOGI("pai", "Wi-Fi connected, IP acquired");
            esp_netif_sntp_start();
        } else if (event == pai_wifi::Event::Disconnected) {
            ESP_LOGW("pai", "Wi-Fi disconnected");
        }
    });
    wifi.StartStation();
    ui::Init();
    chat::Run();
}
