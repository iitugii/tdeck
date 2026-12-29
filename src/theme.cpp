#include "theme.h"
#include <Arduino.h>
#include "device_status.h"
#include "weather_service.h"
#include "clock_service.h"
#include <time.h>

static void updateStatusBar(lv_timer_t *timer)
{
    lv_obj_t *bar = static_cast<lv_obj_t *>(lv_timer_get_user_data(timer));
    lv_obj_t *clock = lv_obj_get_child(bar, 1);
    lv_obj_t *icons = lv_obj_get_child(bar, 2);
    const DeviceStatus &status = DeviceStatusGet();
    const WeatherStatus &gps = WeatherServiceGet();
    lv_obj_t *satellites = lv_obj_get_child(bar, 0);
    if (gps.gpsEnabled)
        lv_label_set_text_fmt(lv_obj_get_child(satellites, 1), "%lu sats", (unsigned long)gps.satellites);
    else lv_label_set_text(lv_obj_get_child(satellites, 1), "GPS off");
    lv_color_t satelliteColor = gps.gpsFixed ? TDECK_ACCENT_2 : TDECK_MUTED;
    lv_obj_set_style_line_color(lv_obj_get_child(satellites, 0), satelliteColor, 0);
    lv_obj_set_style_text_color(satellites, satelliteColor, 0);
    time_t now = time(nullptr);
    struct tm local;
    char clockText[7] = "--:--";
    if (localtime_r(&now, &local) != nullptr && local.tm_year >= 124)
        strftime(clockText, sizeof(clockText), ClockServiceIsApproximate() ? "~%H:%M" : "%H:%M", &local);
    lv_label_set_text(clock, clockText);

    lv_obj_t *sd = lv_obj_get_child(icons, 0);
    lv_obj_t *bt = lv_obj_get_child(icons, 1);
    lv_obj_t *wifi = lv_obj_get_child(icons, 2);
    lv_obj_t *battery = lv_obj_get_child(icons, 3);
    lv_obj_set_style_text_color(sd, status.sdReady ? TDECK_ACCENT_2 : TDECK_MUTED, 0);
    lv_obj_set_style_text_color(bt, status.bluetoothEnabled ? TDECK_ACCENT_2 : TDECK_MUTED, 0);
    lv_color_t wifiColor = TDECK_MUTED;
    if (status.wifi == WiFiState::Connected) wifiColor = TDECK_ACCENT_2;
    else if (status.wifi == WiFiState::Disconnected) wifiColor = lv_color_hex(0xE5B567);
    else if (status.wifi == WiFiState::Error) wifiColor = lv_color_hex(0xEF6B73);
    lv_obj_set_style_text_color(wifi, wifiColor, 0);

    if (status.externalPower) {
        lv_label_set_text(battery, LV_SYMBOL_USB " USB");
        lv_obj_set_style_text_color(battery, TDECK_ACCENT_2, 0);
    } else if (status.batteryPercent < 0) {
        lv_label_set_text(battery, LV_SYMBOL_BATTERY_EMPTY " ?");
        lv_obj_set_style_text_color(battery, TDECK_MUTED, 0);
    } else {
        const char *symbol = LV_SYMBOL_BATTERY_EMPTY;
        if (status.batteryPercent >= 90) symbol = LV_SYMBOL_BATTERY_FULL;
        else if (status.batteryPercent >= 60) symbol = LV_SYMBOL_BATTERY_3;
        else if (status.batteryPercent >= 35) symbol = LV_SYMBOL_BATTERY_2;
        else if (status.batteryPercent >= 10) symbol = LV_SYMBOL_BATTERY_1;
        lv_label_set_text_fmt(battery, "%s ~%d%%", symbol, status.batteryPercent);
        lv_obj_set_style_text_color(battery, status.batteryPercent <= 15 ?
                                   lv_color_hex(0xEF6B73) : TDECK_ACCENT_2, 0);
    }
}

static void deleteStatusTimer(lv_event_t *event)
{
    lv_timer_delete(static_cast<lv_timer_t *>(lv_event_get_user_data(event)));
}

lv_obj_t *ThemeCreateStatusBar(lv_obj_t *parent)
{
    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, 320, 28);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *left = lv_obj_create(bar);
    lv_obj_remove_style_all(left);
    lv_obj_remove_flag(left, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_text_font(left, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(left, TDECK_ACCENT_2, 0);
    lv_obj_set_pos(left, 6, 0);
    lv_obj_set_size(left, 94, 26);
    static const lv_point_precise_t satellite[] = {
        {7,5},{12,10},{8,14},{3,9},{7,5},{12,10},{16,7},{21,12},{17,16},{12,11},
        {8,14},{4,18},{0,14},{3,10},{7,5},{11,1},{14,4},{12,6}
    };
    lv_obj_t *dish = lv_line_create(left);
    lv_line_set_points(dish, satellite, sizeof(satellite) / sizeof(*satellite));
    lv_obj_set_pos(dish, 0, 3);
    lv_obj_set_style_line_width(dish, 1, 0);
    lv_obj_t *count = lv_label_create(left);
    lv_label_set_text(count, "0 sats");
    lv_obj_set_pos(count, 27, 6);

    lv_obj_t *time = lv_label_create(bar);
    lv_label_set_text(time, "--:--");
    lv_obj_set_style_text_font(time, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(time, lv_color_white(), 0);
    lv_obj_set_pos(time, 106, 6);

    lv_obj_t *icons = lv_obj_create(bar);
    lv_obj_remove_style_all(icons);
    lv_obj_set_size(icons, 154, 26);
    lv_obj_set_pos(icons, 160, 0);
    lv_obj_remove_flag(icons, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(icons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(icons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(icons, 6, 0);
    lv_obj_set_style_text_font(icons, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(icons, TDECK_ACCENT_2, 0);
    lv_label_set_text(lv_label_create(icons), "SD");
    lv_label_set_text(lv_label_create(icons), LV_SYMBOL_BLUETOOTH);
    lv_label_set_text(lv_label_create(icons), LV_SYMBOL_WIFI);
    lv_label_set_text(lv_label_create(icons), LV_SYMBOL_BATTERY_EMPTY " ?");

    lv_obj_t *line = lv_obj_create(bar);
    lv_obj_remove_style_all(line);
    lv_obj_set_size(line, 320, 1);
    lv_obj_set_pos(line, 0, 27);
    lv_obj_set_style_bg_color(line, TDECK_ACCENT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_80, 0);
    lv_timer_t *timer = lv_timer_create(updateStatusBar, 1000, bar);
    if (timer == nullptr) {
        Serial.println("FATAL: could not create status bar timer");
        while (true) delay(1000);
    }
    lv_obj_add_event_cb(bar, deleteStatusTimer, LV_EVENT_DELETE, timer);
    updateStatusBar(timer);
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
