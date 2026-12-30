#include "weather_screen.h"
#include "../screen_manager.h"
#include "../theme.h"
#include "../weather_service.h"
#include <Arduino.h>
#include <time.h>

namespace {
struct DayView {
    lv_obj_t *tile;
    lv_obj_t *icon;
    int iconCode;
    lv_obj_t *condition;
    lv_obj_t *temperature;
    lv_obj_t *details;
    lv_obj_t *rain;
    lv_obj_t *wind;
};

struct WeatherView {
    lv_obj_t *tileview = nullptr;
    lv_obj_t *heading;
    lv_obj_t *coordinates;
    lv_obj_t *footer;
    lv_obj_t *page;
    lv_obj_t *refresh;
    lv_timer_t *timer;
    DayView days[weatherDayCount];
} view;

void iconLine(lv_obj_t *parent, const lv_point_precise_t *points, size_t count, lv_color_t color)
{
    lv_obj_t *line = lv_line_create(parent);
    lv_line_set_points(line, points, count);
    lv_obj_set_style_line_color(line, color, 0);
    lv_obj_set_style_line_width(line, 2, 0);
    lv_obj_set_style_line_rounded(line, true, 0);
}

void updateIcon(DayView &day, int code)
{
    if (day.iconCode == code) return;
    day.iconCode = code;
    lv_obj_clean(day.icon);
    bool sun = code == 0 || code == 1 || code == 2;
    bool fog = code == 45 || code == 48;
    bool rain = code == 51 || code == 53 || code == 55 || code == 56 || code == 57 ||
                code == 61 || code == 63 || code == 65 || code == 66 || code == 67 ||
                code == 80 || code == 81 || code == 82;
    bool snow = code == 71 || code == 73 || code == 75 || code == 77 || code == 85 || code == 86;
    bool storm = code == 95 || code == 96 || code == 99;
    bool cloud = code == 1 || code == 2 || code == 3 || fog || rain || snow || storm;
    if (sun) {
        lv_obj_t *orb = lv_obj_create(day.icon);
        lv_obj_remove_style_all(orb);
        lv_obj_set_pos(orb, 22, 17);
        lv_obj_set_size(orb, 23, 23);
        lv_obj_set_style_radius(orb, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(orb, 2, 0);
        lv_obj_set_style_border_color(orb, lv_color_hex(0xE5B567), 0);
        static const lv_point_precise_t rays[][2] = {
            {{33,5},{33,12}},{{33,45},{33,52}},{{10,28},{17,28}},{{49,28},{56,28}},
            {{17,11},{22,16}},{{45,40},{50,45}},{{17,45},{22,40}},{{45,16},{50,11}}
        };
        for (const auto &ray : rays) iconLine(day.icon, ray, 2, lv_color_hex(0xE5B567));
    }
    if (cloud) {
        static const lv_point_precise_t outline[] = {
            {4,40},{4,34},{10,28},{18,27},{22,18},{32,15},{42,20},{45,27},
            {54,28},{60,34},{59,41},{53,46},{12,46},{4,40}
        };
        iconLine(day.icon, outline, sizeof(outline) / sizeof(*outline), TDECK_ACCENT_2);
    }
    if (rain || storm) {
        static const lv_point_precise_t drops[][2] = {
            {{17,50},{12,60}},{{33,50},{28,60}},{{49,50},{44,60}}
        };
        for (const auto &drop : drops) iconLine(day.icon, drop, 2, TDECK_ACCENT);
    }
    if (snow || fog) {
        static const lv_point_precise_t flakes[][4] = {
            {{10,54},{22,54},{16,49},{16,60}},{{27,54},{39,54},{33,49},{33,60}},
            {{44,54},{56,54},{50,49},{50,60}}
        };
        static const lv_point_precise_t mist[][2] = {
            {{8,50},{56,50}},{{14,56},{61,56}},{{6,62},{51,62}}
        };
        if (snow) for (const auto &flake : flakes) iconLine(day.icon, flake, 4, TDECK_ACCENT_2);
        else for (const auto &line : mist) iconLine(day.icon, line, 2, TDECK_MUTED);
    }
    if (storm) {
        static const lv_point_precise_t bolt[] = {{35,35},{26,50},{35,50},{28,64}};
        iconLine(day.icon, bolt, 4, lv_color_hex(0xE5B567));
    }
    if (!sun && !cloud) {
        lv_obj_t *unknown = lv_label_create(day.icon);
        lv_label_set_text(unknown, "--");
        lv_obj_set_style_text_font(unknown, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(unknown, TDECK_MUTED, 0);
        lv_obj_center(unknown);
    }
}

lv_obj_t *label(lv_obj_t *parent, int x, int y, int width, const lv_font_t *font)
{
    lv_obj_t *object = lv_label_create(parent);
    lv_obj_set_pos(object, x, y);
    lv_obj_set_width(object, width);
    lv_obj_set_style_text_font(object, font, 0);
    lv_obj_set_style_text_color(object, lv_color_white(), 0);
    lv_label_set_long_mode(object, LV_LABEL_LONG_DOT);
    return object;
}

int selectedDay()
{
    lv_obj_t *active = lv_tileview_get_tile_active(view.tileview);
    for (size_t i = 0; i < weatherDayCount; ++i)
        if (view.days[i].tile == active) return i;
    return 0;
}

void updatePage(lv_event_t *)
{
    lv_label_set_text_fmt(view.page, "%d / 4  |  Swipe left / right", selectedDay() + 1);
}

void back(lv_event_t *) { ScreenManagerShow(AppScreen::Home); }
void refresh(lv_event_t *) { WeatherServiceRefresh(); }

void destroy(lv_event_t *)
{
    lv_timer_delete(view.timer);
    view.tileview = nullptr;
    WeatherServiceSetActive(false);
}

void update(lv_timer_t *)
{
    const WeatherStatus &status = WeatherServiceGet();
    if (status.gpsFixed) {
        lv_label_set_text_fmt(view.coordinates, "%.4f, %.4f", status.latitude, status.longitude);
    } else {
        lv_label_set_text(view.coordinates, status.gpsEnabled ? "Location pending - try a clear sky view" : "GPS is off");
    }
    bool cached = status.hasForecast &&
        (!status.forecastCurrent || status.offline || !status.gpsFixed || status.forecastAgeMinutes >= 15);
    for (size_t i = 0; i < weatherDayCount; ++i) {
        DayView &day = view.days[i];
        if (!status.hasForecast) {
            if ((int)i == selectedDay())
                lv_label_set_text_fmt(view.heading, i == 0 ? "Today" : "Today + %u", (unsigned)i);
            updateIcon(day, -1);
            lv_label_set_text(day.condition, "Waiting");
            lv_label_set_text(day.temperature, "-- F");
            lv_label_set_text(day.details, "H --   L --");
            lv_label_set_text(day.rain, "Precip: --");
            lv_label_set_text(day.wind, "Wind: --");
            continue;
        }
        const WeatherDay &forecast = status.forecast.days[i];
        struct tm date = {};
        strptime(forecast.date, "%Y-%m-%d", &date);
        date.tm_isdst = -1;
        mktime(&date);
        char dateText[24];
        strftime(dateText, sizeof(dateText), "%a %b %d", &date);
        // A saved forecast can be from an earlier day, so only claim "today" when it is.
        bool today = i == 0 && status.forecastToday;
        if ((int)i == selectedDay())
            lv_label_set_text_fmt(view.heading, today ? "Today | %s" : "%s", dateText);
        int code = today ? status.forecast.currentCode : forecast.code;
        updateIcon(day, code);
        lv_label_set_text(day.condition, WeatherCondition(code));
        if (!today)
            lv_label_set_text_fmt(day.temperature, "%.0f F high", forecast.highF);
        else if (cached)
            lv_label_set_text_fmt(day.temperature, "%.0f F at %s", status.forecast.currentF, status.forecast.asOf);
        else
            lv_label_set_text_fmt(day.temperature, "%.0f F now", status.forecast.currentF);
        lv_label_set_text_fmt(day.details, "H %.0f F   L %.0f F", forecast.highF, forecast.lowF);
        lv_label_set_text_fmt(day.rain, "Precip: %d%%", forecast.precipitationPercent);
        lv_label_set_text_fmt(day.wind, "Wind up to %.0f mph", forecast.windMph);
    }
    if (cached) {
        struct tm saved = {};
        strptime(status.forecast.days[0].date, "%Y-%m-%d", &saved);
        saved.tm_isdst = -1;
        mktime(&saved);
        char savedText[16];
        strftime(savedText, sizeof(savedText), "%a %b %d", &saved);
        lv_label_set_text_fmt(view.footer, "Saved %s %s | Open-Meteo\n%s", savedText,
                              status.forecast.asOf, status.message);
    } else {
        lv_label_set_text_fmt(view.footer, "Open-Meteo\n%s", status.message);
    }
    lv_obj_set_style_text_color(view.footer, cached || !status.hasForecast ? TDECK_MUTED : TDECK_ACCENT_2, 0);
    if (status.loading) lv_obj_add_state(view.refresh, LV_STATE_DISABLED);
    else lv_obj_remove_state(view.refresh, LV_STATE_DISABLED);
}
}

void WeatherScreenMoveDay(int direction)
{
    if (view.tileview == nullptr) return;
    int day = selectedDay() + direction;
    if (day >= 0 && day < (int)weatherDayCount)
        lv_tileview_set_tile_by_index(view.tileview, day, 0, LV_ANIM_ON);
}

void WeatherScreenCreate(lv_obj_t *parent)
{
    ThemeApplyScreen(parent);
    ThemeCreateStatusBar(parent);
    view = {};

    lv_obj_t *body = lv_obj_create(parent);
    lv_obj_remove_style_all(body);
    lv_obj_set_pos(body, 0, 28);
    lv_obj_set_size(body, 320, 212);
    lv_obj_remove_flag(body, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *backButton = lv_button_create(body);
    lv_obj_set_pos(backButton, 6, 4);
    lv_obj_set_size(backButton, 50, 22);
    lv_label_set_text(lv_label_create(backButton), "Back");
    lv_obj_center(lv_obj_get_child(backButton, 0));
    lv_obj_add_event_cb(backButton, back, LV_EVENT_CLICKED, nullptr);

    view.heading = label(body, 64, 7, 208, &lv_font_montserrat_14);
    lv_obj_set_style_text_align(view.heading, LV_TEXT_ALIGN_CENTER, 0);
    view.coordinates = label(body, 6, 31, 308, &lv_font_montserrat_14);
    lv_obj_set_style_text_color(view.coordinates, TDECK_ACCENT_2, 0);
    lv_obj_set_style_text_align(view.coordinates, LV_TEXT_ALIGN_CENTER, 0);

    view.refresh = lv_button_create(body);
    lv_obj_set_pos(view.refresh, 280, 4);
    lv_obj_set_size(view.refresh, 34, 22);
    lv_label_set_text(lv_label_create(view.refresh), LV_SYMBOL_REFRESH);
    lv_obj_center(lv_obj_get_child(view.refresh, 0));
    lv_obj_add_event_cb(view.refresh, refresh, LV_EVENT_CLICKED, nullptr);

    view.tileview = lv_tileview_create(body);
    lv_obj_set_pos(view.tileview, 6, 52);
    lv_obj_set_size(view.tileview, 308, 105);
    lv_obj_set_style_bg_color(view.tileview, TDECK_PANEL, 0);
    lv_obj_set_style_bg_opa(view.tileview, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(view.tileview, 7, 0);
    lv_obj_set_scrollbar_mode(view.tileview, LV_SCROLLBAR_MODE_OFF);
    for (size_t i = 0; i < weatherDayCount; ++i) {
        lv_dir_t directions = i == 0 ? LV_DIR_RIGHT : i == weatherDayCount - 1 ? LV_DIR_LEFT : LV_DIR_HOR;
        DayView &day = view.days[i];
        day.tile = lv_tileview_add_tile(view.tileview, i, 0, directions);
        lv_obj_set_style_pad_all(day.tile, 0, 0);
        lv_obj_remove_flag(day.tile, LV_OBJ_FLAG_SCROLLABLE);
        day.icon = lv_obj_create(day.tile);
        lv_obj_remove_style_all(day.icon);
        lv_obj_remove_flag(day.icon, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(day.icon, 12, 0);
        lv_obj_set_size(day.icon, 66, 66);
        day.iconCode = -999;
        day.condition = label(day.tile, 4, 66, 84, &lv_font_montserrat_14);
        lv_obj_set_height(day.condition, 34);
        lv_obj_set_style_text_align(day.condition, LV_TEXT_ALIGN_CENTER, 0);
        day.temperature = label(day.tile, 94, 2, 208, &lv_font_montserrat_28);
        day.details = label(day.tile, 94, 40, 208, &lv_font_montserrat_14);
        day.rain = label(day.tile, 94, 62, 208, &lv_font_montserrat_14);
        day.wind = label(day.tile, 94, 83, 208, &lv_font_montserrat_14);
    }
    view.page = label(body, 6, 159, 308, &lv_font_montserrat_14);
    lv_obj_set_style_text_align(view.page, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(view.page, TDECK_ACCENT_2, 0);
    lv_obj_add_event_cb(view.tileview, updatePage, LV_EVENT_VALUE_CHANGED, nullptr);
    updatePage(nullptr);

    view.footer = label(body, 6, 178, 308, &lv_font_montserrat_14);
    lv_obj_set_height(view.footer, 34);
    view.timer = lv_timer_create(update, 500, nullptr);
    if (view.timer == nullptr) {
        Serial.println("FATAL: could not create weather screen timer");
        while (true) delay(1000);
    }
    lv_obj_add_event_cb(body, destroy, LV_EVENT_DELETE, nullptr);
    WeatherServiceSetActive(true);
    update(nullptr);
}
