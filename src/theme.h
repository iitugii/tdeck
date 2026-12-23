#pragma once
#include <lvgl.h>

#define TDECK_ACCENT lv_color_hex(0x66D9EF)
#define TDECK_ACCENT_2 lv_color_hex(0x9BE7F5)
#define TDECK_BG lv_color_hex(0x101418)
#define TDECK_PANEL lv_color_hex(0x181D22)
#define TDECK_MUTED lv_color_hex(0x6F7F86)

lv_obj_t *ThemeCreateStatusBar(lv_obj_t *parent, const char *title);
void ThemeApplyScreen(lv_obj_t *screen);
void ThemeSetBacklight(uint8_t level);
