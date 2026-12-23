#include "placeholder_screen.h"
#include "../theme.h"

static void backEvent(lv_event_t *e)
{
    extern void ScreenManagerShow(AppScreen);
    ScreenManagerShow(AppScreen::Home);
}

void PlaceholderScreenCreate(lv_obj_t *parent, AppScreen screen)
{
    ThemeApplyScreen(parent);
    const char *title = "Detail";
    const char *placeholder = "Placeholder content";
    switch (screen) {
        case AppScreen::Brief: title = "Brief"; placeholder = "TODO: news, calendar, reminders"; break;
        case AppScreen::Salons: title = "Salons"; placeholder = "TODO: salon sales and appointments"; break;
        case AppScreen::Reef: title = "Reef"; placeholder = "TODO: Hydros reef readings"; break;
        case AppScreen::HomeAssistant: title = "Home"; placeholder = "TODO: Home Assistant devices"; break;
        case AppScreen::Mesh: title = "Mesh"; placeholder = "TODO: Meshtastic messages and nodes"; break;
        case AppScreen::Weather: title = "Weather"; placeholder = "TODO: forecast and alerts"; break;
        case AppScreen::Map: title = "Map"; placeholder = "TODO: map and GPS position"; break;
        default: break;
    }
    ThemeCreateStatusBar(parent, title);

    lv_obj_t *back = lv_button_create(parent);
    lv_obj_set_size(back, 54, 24);
    lv_obj_set_pos(back, 6, 34);
    lv_obj_t *backLabel = lv_label_create(back);
    lv_label_set_text(backLabel, "Back");
    lv_obj_center(backLabel);
    lv_obj_add_event_cb(back, backEvent, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 300, 145);
    lv_obj_set_pos(card, 10, 68);
    lv_obj_set_style_bg_color(card, TDECK_PANEL, 0);
    lv_obj_set_style_border_color(card, TDECK_ACCENT, 0);
    lv_obj_t *label = lv_label_create(card);
    lv_label_set_text(label, placeholder);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_center(label);
}
