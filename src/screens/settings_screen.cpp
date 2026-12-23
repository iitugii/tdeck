#include "settings_screen.h"
#include "../theme.h"
#include "../screen_manager.h"
#include <Preferences.h>
#include <WiFi.h>
#include <time.h>

static Preferences prefs;
static lv_obj_t *wifiDropdown = nullptr;

static void backEvent(lv_event_t *e) { ScreenManagerShow(AppScreen::Home); }

static void saveWiFi(lv_event_t *e)
{
    lv_obj_t *password = (lv_obj_t *)lv_event_get_user_data(e);
    const char *passText = lv_textarea_get_text(password);

    char ssid[64] = {0};
    if (wifiDropdown != nullptr)
        lv_dropdown_get_selected_str(wifiDropdown, ssid, sizeof(ssid));

    prefs.begin("tdeck", false);
    prefs.putString("wifi_ssid", ssid);
    prefs.putString("wifi_pass", passText);
    prefs.end();
    if (ssid[0] != '\0') WiFi.begin(ssid, passText);
}

static void scanWiFi(lv_event_t *e)
{
    lv_obj_t *list = (lv_obj_t *)lv_event_get_user_data(e);
    lv_dropdown_clear_options(list);
    int count = WiFi.scanNetworks();
    for (int i = 0; i < count && i < 12; i++) {
        const char *name = WiFi.SSID(i).c_str();
        if (i == 0) lv_dropdown_set_options(list, name);
        else lv_dropdown_add_option(list, name, LV_DROPDOWN_POS_LAST);
    }
}

static void brightnessEvent(lv_event_t *e)
{
    lv_obj_t *slider = (lv_obj_t *)lv_event_get_target(e);
    ThemeSetBacklight((uint8_t)lv_slider_get_value(slider));
}

static void syncTime(lv_event_t *e)
{
    prefs.begin("tdeck", true);
    String zone = prefs.getString("timezone", "America/New_York");
    prefs.end();
    configTzTime(zone.c_str(), "pool.ntp.org", "time.nist.gov");
}

void SettingsScreenCreate(lv_obj_t *parent)
{
    ThemeApplyScreen(parent);
    ThemeCreateStatusBar(parent, "Settings");

    lv_obj_t *back = lv_button_create(parent);
    lv_obj_set_size(back, 54, 22);
    lv_obj_set_pos(back, 6, 32);
    lv_obj_t *bl = lv_label_create(back);
    lv_label_set_text(bl, "Back");
    lv_obj_center(bl);
    lv_obj_add_event_cb(back, backEvent, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *wifi = lv_label_create(parent);
    lv_label_set_text(wifi, "Wi-Fi");
    lv_obj_set_style_text_color(wifi, TDECK_ACCENT, 0);
    lv_obj_set_pos(wifi, 12, 62);

    lv_obj_t *drop = lv_dropdown_create(parent);
    wifiDropdown = drop;
    lv_dropdown_set_options(drop, "Scan for networks");
    lv_obj_set_size(drop, 130, 28);
    lv_obj_set_pos(drop, 12, 84);

    lv_obj_t *scan = lv_button_create(parent);
    lv_obj_set_size(scan, 52, 28);
    lv_obj_set_pos(scan, 148, 84);
    lv_obj_t *sl = lv_label_create(scan);
    lv_label_set_text(sl, "Scan");
    lv_obj_center(sl);
    lv_obj_add_event_cb(scan, scanWiFi, LV_EVENT_CLICKED, drop);

    lv_obj_t *pass = lv_textarea_create(parent);
    lv_textarea_set_password_mode(pass, true);
    lv_textarea_set_one_line(pass, true);
    lv_textarea_set_placeholder_text(pass, "Wi-Fi password");
    lv_obj_set_size(pass, 130, 30);
    lv_obj_set_pos(pass, 12, 118);

    lv_obj_t *save = lv_button_create(parent);
    lv_obj_set_size(save, 52, 30);
    lv_obj_set_pos(save, 148, 118);
    lv_obj_t *sv = lv_label_create(save);
    lv_label_set_text(sv, "Save");
    lv_obj_center(sv);
    lv_obj_add_event_cb(save, saveWiFi, LV_EVENT_CLICKED, pass);

    lv_obj_t *kbd = lv_keyboard_create(parent);
    lv_keyboard_set_textarea(kbd, pass);
    lv_obj_set_size(kbd, 210, 82);
    lv_obj_set_pos(kbd, 106, 158);

    lv_obj_t *brightLabel = lv_label_create(parent);
    lv_label_set_text(brightLabel, "Brightness");
    lv_obj_set_pos(brightLabel, 12, 154);
    lv_obj_t *bright = lv_slider_create(parent);
    lv_obj_set_size(bright, 88, 18);
    lv_obj_set_pos(bright, 12, 176);
    lv_slider_set_range(bright, 1, 16);
    lv_slider_set_value(bright, 12, LV_ANIM_OFF);
    lv_obj_add_event_cb(bright, brightnessEvent, LV_EVENT_VALUE_CHANGED, nullptr);

    lv_obj_t *sleepLabel = lv_label_create(parent);
    lv_label_set_text(sleepLabel, "Sleep: 5 min");
    lv_obj_set_pos(sleepLabel, 12, 198);

    lv_obj_t *tz = lv_dropdown_create(parent);
    lv_dropdown_set_options(tz, "America/New_York\nAmerica/Chicago\nAmerica/Denver\nAmerica/Los_Angeles");
    lv_obj_set_size(tz, 150, 28);
    lv_obj_set_pos(tz, 12, 222);

    lv_obj_t *ntp = lv_button_create(parent);
    lv_obj_set_size(ntp, 96, 28);
    lv_obj_set_pos(ntp, 210, 222);
    lv_obj_t *nl = lv_label_create(ntp);
    lv_label_set_text(nl, "Sync NTP");
    lv_obj_center(nl);
    lv_obj_add_event_cb(ntp, syncTime, LV_EVENT_CLICKED, nullptr);
}
