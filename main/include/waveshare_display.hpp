#pragma once
#include "esp_err.h"
#include "lvgl.h"
esp_err_t waveshare_display_init(lv_disp_t **disp);
int waveshare_display_width(void);
int waveshare_display_height(void);
bool waveshare_display_brightness_supported(void);
int waveshare_display_get_brightness(void);
esp_err_t waveshare_display_set_brightness(int percent);

// Put the display panel into (sleep=true) or out of (sleep=false) its low-power
// sleep state, used by the idle power manager when the screen turns off/on. On
// the CrowPanel EK79007 MIPI-DSI panel this issues the panel's SLPIN/DISPOFF
// (sleep) and SLPOUT/DISPON (wake) commands to stop the panel's internal source
// drivers; it does NOT tear down the DSI PHY or LDO rails (a heavier future
// step). Backends without a meaningful sleep state implement this as a no-op
// returning ESP_OK. Safe to call repeatedly; toggling to the current state is a
// no-op.
esp_err_t waveshare_display_panel_sleep(bool sleep);
