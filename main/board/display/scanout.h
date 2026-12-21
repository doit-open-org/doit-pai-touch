#pragma once
#include "esp_lcd_panel_io.h"
#include "lvgl.h"

namespace pai {
lv_display_t* InitScanout(esp_lcd_panel_io_handle_t io);
}
