#include "app/ui.h"
#include "app/chat.h"
#include "board/board.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "wifi/manager.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

LV_FONT_DECLARE(font_puhui_16_4);

namespace {
using ui::State;
using pai_wifi::Manager;
auto& wifi = Manager::GetInstance();
constexpr unsigned bg = 0x101B29, card = 0x203145, mint = 0x6CE5C4, ink = 0x10222A;
constexpr unsigned white = 0xF0F6FB, muted = 0xADC0D5, amber = 0xFFBC83;
constexpr int width = pai::kWidth, height = pai::kHeight;
struct Model {
    State state = State::Offline;
    char detail[256]{};
};
std::mutex model_lock;
Model model;
std::atomic<bool> settings{false};

enum class Page { Home, Networks, Password, Joining, Portal };
Page page = Page::Home, next = Page::Home;
lv_obj_t *root, *title, *caption, *action, *action_label, *network, *list, *password;
lv_obj_t* bars[9];
pai_wifi::Snapshot scan;
uint32_t ticket;
char selected[33];
bool security;
bool saved;
State shown;
bool first_update;
bool was_portal;
uint32_t page_started;

lv_obj_t* Box(lv_obj_t* parent, int x, int y, int w, int h, unsigned color, int radius = 12) {
    auto* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_clickable(obj, false);
    return obj;
}

lv_obj_t* Text(lv_obj_t* parent, const char* text, int w, unsigned color = white) {
    auto* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, &font_puhui_16_4, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(label, w);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    return label;
}

void Update(lv_obj_t* label, const char* text) {
    if (strcmp(lv_label_get_text(label), text)) lv_label_set_text(label, text);
}

lv_obj_t* Button(lv_obj_t* parent, int x, int y, int w, int h, const char* text,
                 lv_event_cb_t click, unsigned color = card, void* data = nullptr) {
    auto* b = Box(parent, x, y, w, h, color, h / 3);
    lv_obj_set_clickable(b, true);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x457888), LV_STATE_PRESSED);
    lv_obj_add_event_cb(b, click, LV_EVENT_CLICKED, data);
    auto* label = Text(b, text, w - 8, color == card ? white : ink);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(label, 21);
    return b;
}

void Networks(lv_event_t*) { next = Page::Networks; }
void Home(lv_event_t*) { next = Page::Home; }

void MakeHome() {
    first_update = true;
    auto* logo = Text(root, "小智 AI", 78, mint);
    lv_obj_align(logo, LV_ALIGN_TOP_LEFT, 5, 14);
    network = Button(root, 130, 6, 154, 35, "Wi-Fi", Networks);
    for (int i = 0; i < 9; ++i) bars[i] = Box(root, 0, 0, 7, 12, mint, 4);
    title = Text(root, "", 270);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 99);
    caption = Text(root, "", 266, muted);
    lv_obj_set_height(caption, 54);
    lv_obj_set_style_text_line_space(caption, 3, 0);
    lv_label_set_long_mode(caption, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(caption, LV_ALIGN_TOP_MID, 0, 127);
    action = Button(root, 32, 184, 232, 44, "", [](lv_event_t*) {
        if (shown == State::Offline || shown == State::Error) next = Page::Networks;
        else if (shown == State::Ready) chat::Wake("");
        else if (shown == State::Listening || shown == State::Speaking || shown == State::Opening)
            chat::End();
    }, mint);
    action_label = lv_obj_get_child(action, 0);
}

void UpdateHome() {
    Model m;
    {
        std::lock_guard guard(model_lock);
        m = model;
    }
    pai_wifi::ConnectedAp ap{};
    bool online = wifi.GetConnectedAccessPoint(&ap);
    char ssid[56];
    snprintf(ssid, sizeof(ssid), "Wi-Fi   %.32s", online ?
             reinterpret_cast<const char*>(ap.record.ssid) : "未连接");
    Update(lv_obj_get_child(network, 0), ssid);
    const char* button = "请稍候";
    const char* status = "正在连接小智";
    char hint[100]{};
    State prev = shown;
    shown = online ? m.state : State::Offline;
    switch (shown) {
    case State::Offline:
        status = "等待 Wi-Fi 连接";
        button = "选择网络";
        strlcpy(hint, "请连接 2.4 GHz 无线网络", sizeof(hint));
        break;
    case State::Connecting: break;
    case State::Activation:
        status = "请在 xiaozhi.me 添加设备";
        button = "等待激活";
        break;
    case State::Ready: {
        char word[32];
        pai::FirstWakeWord(word);
        status = "小智已就绪";
        if (word[0]) snprintf(hint, sizeof(hint), "说“%s”唤醒我", word);
        else strlcpy(hint, "轻触下方按钮开始对话", sizeof(hint));
        button = "开始对话";
        break;
    }
    case State::Opening: status = "正在打开语音通道"; button = "取消"; break;
    case State::Listening: status = "请说话"; button = "结束对话"; break;
    case State::Speaking: status = "小智正在回答"; button = "结束对话"; break;
    case State::Closing: status = "正在结束对话"; break;
    case State::Error: status = "连接失败，稍后重试"; button = "检查网络"; break;
    }
    Update(title, status);
    Update(action_label, button);
    const bool active = shown == State::Speaking || shown == State::Listening;
    if (first_update || shown != prev) {
        lv_obj_set_style_bg_color(action, lv_color_hex(active ? amber : mint), 0);
        lv_obj_set_style_text_font(caption, shown == State::Activation ?
                                   &lv_font_montserrat_28 : &font_puhui_16_4, 0);
    }
    Update(caption, hint[0] ? hint : m.detail);
    if (!active && !first_update && shown == prev) return;
    first_update = false;
    constexpr int wave[] = {10, 18, 29, 16, 40, 24, 33, 18, 10};
    for (int i = 0; i < 9; ++i) {
        int h = wave[active ? (i + lv_tick_get() / 120) % 9 : i];
        lv_obj_set_height(bars[i], h);
        lv_obj_set_pos(bars[i], 92 + i * 13, 68 - h / 2);
    }
}

void Join(lv_event_t*) {
    bool ok = false;
    if (!security) {
        ok = wifi.Connect(selected, "");
    } else {
        const char* secret = lv_textarea_get_text(password);
        if (saved && !secret[0]) ok = wifi.ConnectSaved(selected);
        else if (strlen(secret) >= 8) ok = wifi.Connect(selected, secret);
        else {
            Update(title, "密码至少 8 位");
            return;
        }
    }
    if (ok) next = Page::Joining;
    else Update(title, "网络忙，请稍后重试");
}

void Pick(lv_event_t* e) {
    auto* row = static_cast<const pai_wifi::Network*>(lv_event_get_user_data(e));
    strlcpy(selected, row->ssid, sizeof(selected));
    security = row->authmode != WIFI_AUTH_OPEN;
    if (security) next = Page::Password;
    else Join(nullptr);
}

void Rescan(lv_event_t*) {
    lv_obj_clean(list);
    scan.reset();
    ticket = wifi.RequestScan(true, true);
    Update(title, ticket ? "正在扫描…" : "请重试");
}

void MakeNetworks() {
    Button(root, 8, 5, 58, 34, "返回", Home);
    title = Text(root, "Wi-Fi", 158);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 12);
    Button(root, 230, 5, 58, 34, "刷新", Rescan);
    list = Box(root, 9, 45, 278, 148, bg, 0);
    lv_obj_set_scrollable(list, true);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    Button(root, 9, 198, 278, 36, "用手机配网", [](lv_event_t*) {
        next = Page::Portal;
    }, mint);
    Rescan(nullptr);
}

void UpdateNetworks() {
    if (!ticket) return;
    auto state = wifi.ReadScan(ticket, scan);
    if (state == pai_wifi::ScanStatus::Waiting) return;
    ticket = 0;
    if (state == pai_wifi::ScanStatus::Failed || !scan->count) {
        Update(title, "未发现网络");
        return;
    }
    Update(title, "选择 Wi-Fi");
    int y = 0;
    for (size_t i = 0; i < scan->count; ++i) {
        const auto& row = scan->rows[i];
        bool duplicate = false;
        for (size_t j = 0; j < i; ++j)
            if (!strcmp(row.ssid, scan->rows[j].ssid)) duplicate = true;
        if (duplicate) continue;
        auto* b = Button(list, 0, y, 274, 43, row.ssid, Pick, card,
                         const_cast<pai_wifi::Network*>(&row));
        auto* name = lv_obj_get_child(b, 0);
        lv_obj_set_width(name, 208);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 12, 0);
        int strength = row.rssi > -57 ? 3 : row.rssi > -72 ? 2 : 1;
        for (int k = 0; k < 3; ++k)
            Box(b, 238 + 7 * k, 23 - k * 5, 4, 6 + k * 5, k < strength ? mint : muted, 2);
        y += 48;
    }
    ESP_LOGI("ui", "Wi-Fi list ready (%d networks)", y / 48);
}

void MakePassword() {
    Button(root, 4, 3, 52, 34, "返回", Networks);
    title = Text(root, selected, 172);
    lv_obj_set_height(title, 21);
    lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 10);
    Button(root, 239, 3, 53, 34, "连接", Join, mint);
    Manager::Name names[Manager::max_saved];
    auto count = wifi.SavedNames(names, Manager::max_saved);
    saved = false;
    for (size_t i = 0; i < count; ++i) saved |= !strcmp(names[i], selected);
    password = lv_textarea_create(root);
    lv_textarea_set_one_line(password, true);
    lv_textarea_set_max_length(password, 64);
    lv_textarea_set_password_mode(password, true);
    lv_textarea_set_placeholder_text(password, saved ? "留空使用已保存的密码" : "请输入 Wi-Fi 密码");
    lv_obj_set_style_text_font(password, &font_puhui_16_4, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_size(password, 284, 38);
    lv_obj_set_pos(password, 6, 41);
    lv_obj_set_style_pad_all(password, 7, 0);
    auto* keyboard = lv_keyboard_create(root);
    lv_obj_set_size(keyboard, width, 155);
    lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(keyboard, password);
    lv_obj_add_event_cb(password, Join, LV_EVENT_READY, nullptr);
    lv_obj_add_event_cb(password, Networks, LV_EVENT_CANCEL, nullptr);
}

void MakePortal() {
    was_portal = false;
    wifi.StartConfigAp();
    title = Text(root, "正在开启配网热点", 272);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 34);
    caption = Text(root, "请稍候", 272, mint);
    Button(root, 20, 188, 256, 40, "退出手机配网", Networks);
}

void Tick(lv_timer_t*) {
    if (!root || page != next) {
        if (next != Page::Home && !settings.exchange(true)) chat::End();
        if (page == Page::Portal) wifi.StartStation();
        if (page == Page::Password) lv_textarea_set_text(password, "");
        if (root) lv_obj_delete(root);
        scan.reset();
        root = Box(lv_screen_active(), 0, 0, width, height, bg, 0);
        page = next;
        page_started = lv_tick_get();
        switch (page) {
        case Page::Home: settings = false; MakeHome(); break;
        case Page::Networks: MakeNetworks(); break;
        case Page::Password: MakePassword(); break;
        case Page::Joining:
            title = Text(root, "正在连接", 270);
            lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 60);
            Text(root, selected, 262, mint);
            Button(root, 20, 188, 256, 40, "返回网络列表", Networks);
            break;
        case Page::Portal: MakePortal(); break;
        }
    }
    if (page == Page::Home) UpdateHome();
    if (page == Page::Networks) UpdateNetworks();
    if (page == Page::Joining || page == Page::Portal) {
        char target[33]{};
        pai_wifi::JoinFailure failure{};
        bool station = wifi.ReadJoinTarget(target, sizeof(target), &failure);
        if (page == Page::Portal && !station) {
            wifi_config_t ap{};
            if (esp_wifi_get_config(WIFI_IF_AP, &ap) == ESP_OK && ap.ap.ssid_len) {
                was_portal = true;
                Update(title, "手机连接下方热点");
                char hint[125];
                snprintf(hint, sizeof(hint), "%.32s\n\n浏览器打开 192.168.4.1", ap.ap.ssid);
                Update(caption, hint);
            }
        } else if (station && (page == Page::Joining || was_portal)) {
            if (!target[0] && wifi.IsConnected()) next = Page::Home;
            else if (failure.cause != pai_wifi::JoinFailure::Cause::None || !target[0])
                Update(title, "连接失败，请重试");
            else Update(title, "正在连接");
        }
        if (lv_tick_elaps(page_started) > 310000) next = Page::Networks;
    }
}
} // namespace

void ui::Init() {
    lvgl_port_lock(0);
    if (!wifi.SavedNames(nullptr, 0)) next = Page::Networks;
    Tick(nullptr);
    lv_timer_create(Tick, 120, nullptr);
    lvgl_port_unlock();
}

void ui::Show(State state, const char* detail) {
    std::lock_guard guard(model_lock);
    model.state = state;
    strlcpy(model.detail, detail, sizeof(model.detail));
}

bool ui::InSettings() { return settings.load(); }
