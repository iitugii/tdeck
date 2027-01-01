#include "lock_screen.h"
#include <string.h>
#include "../theme.h"
#include "../screen_manager.h"
#include "../todo_service.h"

static void unlock(lv_event_t *e)
{
    if (ScreenManagerCurrent() == AppScreen::Lock)
        ScreenManagerShow(AppScreen::Home);
}

static void sliderEvent(lv_event_t *e)
{
    lv_obj_t *slider = (lv_obj_t *)lv_event_get_target(e);
    if (lv_slider_get_value(slider) >= 92) unlock(e);
}

static void favoritesEvent(lv_event_t *e)
{
    lv_obj_t *panel = (lv_obj_t *)lv_event_get_user_data(e);
    bool hidden = lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN);
    if (hidden) lv_obj_remove_flag(panel, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
}

static void updateTodo(lv_timer_t *timer)
{
    lv_obj_t *label = static_cast<lv_obj_t *>(lv_timer_get_user_data(timer));
    char line[96];
    TodoSummary(line, sizeof(line));
    if (strcmp(lv_label_get_text(label), line) != 0) lv_label_set_text(label, line);
}

static void deleteTimer(lv_event_t *e) { lv_timer_delete(static_cast<lv_timer_t *>(lv_event_get_user_data(e))); }

void LockScreenCreate(lv_obj_t *parent)
{
    ThemeApplyScreen(parent);
    ThemeCreateStatusBar(parent);

    lv_obj_t *fish = lv_obj_create(parent);
    lv_obj_remove_style_all(fish);
    lv_obj_set_size(fish, 96, 50);
    lv_obj_set_pos(fish, 112, 54);

    static const lv_point_precise_t body[] = {{20,25},{20,15},{32,8},{52,8},{68,17},{68,33},{52,42},{32,42},{20,35},{20,25},{68,25},{82,12},{82,38},{68,25}};
    lv_obj_t *line = lv_line_create(fish);
    lv_line_set_points(line, body, 14);
    lv_obj_set_style_line_color(line, TDECK_ACCENT, 0);
    lv_obj_set_style_line_width(line, 2, 0);

    lv_obj_t *glance1 = lv_label_create(parent);
    lv_label_set_text(glance1, "REEF 78 F  |  pH 8.2");
    lv_obj_set_style_text_color(glance1, lv_color_white(), 0);
    lv_obj_set_style_text_font(glance1, &lv_font_montserrat_14, 0);
    lv_obj_set_pos(glance1, 6, 118);

    lv_obj_t *glance2 = lv_label_create(parent);
    lv_label_set_text(glance2, "");
    lv_obj_set_size(glance2, 308, 17);
    lv_label_set_long_mode(glance2, LV_LABEL_LONG_DOT);
    lv_timer_t *timer = lv_timer_create(updateTodo, 1000, glance2);
    lv_obj_add_event_cb(glance2, deleteTimer, LV_EVENT_DELETE, timer);
    updateTodo(timer);
    lv_obj_set_style_text_color(glance2, TDECK_ACCENT_2, 0);
    lv_obj_set_style_text_font(glance2, &lv_font_montserrat_14, 0);
    lv_obj_set_pos(glance2, 6, 138);

    lv_obj_t *slider = lv_slider_create(parent);
    lv_obj_set_size(slider, 220, 24);
    lv_obj_set_pos(slider, 50, 164);
    lv_slider_set_range(slider, 0, 100);
    lv_obj_set_style_bg_color(slider, TDECK_PANEL, LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, TDECK_ACCENT, LV_PART_INDICATOR);
    lv_obj_add_event_cb(slider, sliderEvent, LV_EVENT_VALUE_CHANGED, nullptr);

    lv_obj_t *slideLabel = lv_label_create(parent);
    lv_label_set_text(slideLabel, "slide to unlock  >");
    lv_obj_set_style_text_color(slideLabel, TDECK_ACCENT_2, 0);
    lv_obj_set_pos(slideLabel, 106, 196);

    lv_obj_t *favBtn = lv_button_create(parent);
    lv_obj_set_size(favBtn, 78, 22);
    lv_obj_set_pos(favBtn, 121, 218);
    lv_obj_t *favLabel = lv_label_create(favBtn);
    lv_label_set_text(favLabel, "Favorites");
    lv_obj_center(favLabel);

    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_set_size(panel, 160, 64);
    lv_obj_set_pos(panel, 80, 154);
    lv_obj_set_style_bg_color(panel, TDECK_PANEL, 0);
    lv_obj_set_style_border_color(panel, TDECK_ACCENT, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *p = lv_label_create(panel);
    lv_label_set_text(p, "Reef  /  Weather  /  Mesh");
    lv_obj_center(p);
    lv_obj_add_event_cb(favBtn, favoritesEvent, LV_EVENT_CLICKED, panel);
}

void LockScreenUnlockFromTrackball() { unlock(nullptr); }
