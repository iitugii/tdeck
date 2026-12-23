#include "theme.h"
#include <Arduino.h>

lv_obj_t *ThemeCreateStatusBar(lv_obj_t *parent, const char *title)
{
    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, 320, 28);
    lv_obj_set_pos(bar, 0, 0);

    lv_obj_t *left = lv_label_create(bar);
    lv_label_set_text(left, title);
    lv_obj_set_style_text_font(left, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(left, TDECK_ACCENT_2, 0);
    lv_obj_set_pos(left, 6, 6);

    lv_obj_t *time = lv_label_create(bar);
    lv_label_set_text(time, "09:42");
    lv_obj_set_style_text_font(time, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(time, lv_color_white(), 0);
    lv_obj_align(time, LV_ALIGN_TOP_MID, 0, 6);

    lv_obj_t *icons = lv_label_create(bar);
    lv_label_set_text(icons, "SD BT WiFi 87%");
    lv_obj_set_style_text_font(icons, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(icons, TDECK_ACCENT_2, 0);
    lv_obj_align(icons, LV_ALIGN_TOP_RIGHT, -6, 6);

    lv_obj_t *line = lv_obj_create(bar);
    lv_obj_remove_style_all(line);
    lv_obj_set_size(line, 320, 1);
    lv_obj_set_pos(line, 0, 27);
    lv_obj_set_style_bg_color(line, TDECK_ACCENT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_80, 0);
    return bar;
}

void ThemeApplyScreen(lv_obj_t *screen)
{
    lv_obj_set_style_bg_color(screen, TDECK_BG, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
}

void ThemeSetBacklight(uint8_t level)
{
    static uint8_t levelNow = 0;
    const uint8_t steps = 16;
    if (level == 0) {
        digitalWrite(42, LOW);
        delay(3);
        levelNow = 0;
        return;
    }
    if (levelNow == 0) {
        digitalWrite(42, HIGH);
        levelNow = steps;
        delayMicroseconds(30);
    }
    int from = steps - levelNow;
    int to = steps - level;
    int num = (steps + to - from) % steps;
    for (int i = 0; i < num; i++) {
        digitalWrite(42, LOW);
        digitalWrite(42, HIGH);
    }
    levelNow = level;
}
