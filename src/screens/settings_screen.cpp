#include "settings_screen.h"
#include "../theme.h"
#include "../screen_manager.h"
#include "../device_status.h"
#include "../weather_service.h"
#include "../wifi_manager.h"
#include <Arduino.h>
#include <Preferences.h>

namespace {
enum Radio { RadioWifi, RadioGps, RadioBluetooth, RadioCount };

struct SettingsView {
    lv_obj_t *list = nullptr;
    lv_obj_t *status;
    lv_obj_t *selected;
    lv_obj_t *scan;
    lv_obj_t *connect;
    lv_obj_t *selectedButton = nullptr;
    lv_obj_t *modal = nullptr;
    lv_obj_t *deviceStatus;
    lv_obj_t *toggles[RadioCount];
    lv_timer_t *timer;
    String ssid;
    String failedSsid;
    String connectingSsid;
    bool scanning = false;
    bool connecting = false;
    int failures = 0;
    bool wifiOff = false;
    WifiAttempt shownAttempt = WifiAttempt::None;
} view;

lv_obj_t *button(lv_obj_t *parent, int x, int y, int width, const char *text, lv_event_cb_t event)
{
    lv_obj_t *object = lv_button_create(parent);
    lv_obj_set_pos(object, x, y);
    lv_obj_set_size(object, width, 26);
    lv_label_set_text(lv_label_create(object), text);
    lv_obj_center(lv_obj_get_child(object, 0));
    lv_obj_add_event_cb(object, event, LV_EVENT_CLICKED, nullptr);
    return object;
}

lv_obj_t *label(lv_obj_t *parent, int x, int y, int width, const char *text)
{
    lv_obj_t *object = lv_label_create(parent);
    lv_obj_set_pos(object, x, y);
    lv_obj_set_size(object, width, 18);
    lv_obj_set_style_text_color(object, TDECK_ACCENT_2, 0);
    lv_label_set_long_mode(object, LV_LABEL_LONG_DOT);
    lv_label_set_text(object, text);
    return object;
}

void reportError(const char *message)
{
    Serial.printf("Settings: %s\n", message);
    lv_label_set_text(view.status, message);
}

void back(lv_event_t *) { ScreenManagerShow(AppScreen::Home); }

void closeDialog(lv_event_t *)
{
    lv_obj_delete(view.modal);
    view.modal = nullptr;
}

void connectTo(const char *password)
{
    view.connecting = true;
    view.scanning = false;
    view.connectingSsid = view.ssid;
    view.failedSsid = "";
    lv_obj_remove_state(view.scan, LV_STATE_DISABLED);
    lv_label_set_text(view.status, "Connecting...");
    WifiManagerConnect(view.ssid.c_str(), password);
}

void submitPassword(lv_event_t *event)
{
    lv_obj_t *password = static_cast<lv_obj_t *>(lv_event_get_user_data(event));
    connectTo(lv_textarea_get_text(password));
    closeDialog(nullptr);
}

void openPassword(lv_event_t *)
{
    if (view.ssid.isEmpty() || view.modal != nullptr) return;
    if (WifiManagerIsSaved(view.ssid.c_str()) && view.failedSsid != view.ssid) {
        connectTo(nullptr);
        return;
    }
    view.modal = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(view.modal);
    lv_obj_set_pos(view.modal, 0, 28);
    lv_obj_set_size(view.modal, 320, 212);
    lv_obj_set_style_bg_color(view.modal, TDECK_BG, 0);
    lv_obj_set_style_bg_opa(view.modal, LV_OPA_COVER, 0);
    lv_obj_remove_flag(view.modal, LV_OBJ_FLAG_SCROLLABLE);
    label(view.modal, 8, 7, 264, view.ssid.c_str());
    button(view.modal, 280, 3, 32, LV_SYMBOL_CLOSE, closeDialog);
    lv_obj_t *password = lv_textarea_create(view.modal);
    lv_obj_set_pos(password, 8, 34);
    lv_obj_set_size(password, 218, 28);
    lv_textarea_set_one_line(password, true);
    lv_textarea_set_password_mode(password, true);
    lv_textarea_set_max_length(password, 64);
    lv_textarea_set_placeholder_text(password, "Password (blank if open)");
    lv_obj_t *save = button(view.modal, 234, 34, 78, "Connect", submitPassword);
    lv_obj_remove_event_cb(save, submitPassword);
    lv_obj_add_event_cb(save, submitPassword, LV_EVENT_CLICKED, password);
    lv_obj_t *keyboard = lv_keyboard_create(view.modal);
    lv_obj_align(keyboard, LV_ALIGN_TOP_LEFT, 8, 86);
    lv_obj_set_size(keyboard, 304, 120);
    lv_keyboard_set_textarea(keyboard, password);
    lv_group_focus_obj(password);
}

void selectNetwork(lv_event_t *event)
{
    lv_obj_t *selected = static_cast<lv_obj_t *>(lv_event_get_target(event));
    if (view.selectedButton != nullptr) lv_obj_remove_state(view.selectedButton, LV_STATE_CHECKED);
    view.selectedButton = selected;
    lv_obj_add_state(selected, LV_STATE_CHECKED);
    view.ssid = lv_list_get_button_text(view.list, selected);
    lv_label_set_text(view.selected, view.ssid.c_str());
    lv_obj_remove_state(view.connect, LV_STATE_DISABLED);
}

void showToggles()
{
    const bool on[RadioCount] = {WifiManagerEnabled(), WeatherServiceGet().gpsEnabled,
                                 DeviceStatusGet().bluetoothEnabled};
    static const char *const names[RadioCount] = {LV_SYMBOL_WIFI " Wi-Fi", LV_SYMBOL_GPS " GPS",
                                                   LV_SYMBOL_BLUETOOTH " Bluetooth"};
    for (int i = 0; i < RadioCount; ++i) {
        lv_obj_t *text = lv_obj_get_child(view.toggles[i], 0);
        char value[32];
        snprintf(value, sizeof(value), "%s\n%s", names[i], on[i] ? "On" : "Off");
        if (strcmp(lv_label_get_text(text), value) == 0) continue;
        lv_label_set_text(text, value);
        lv_obj_set_style_bg_color(view.toggles[i], on[i] ? TDECK_ACCENT : TDECK_PANEL, 0);
        lv_obj_set_style_text_color(view.toggles[i], on[i] ? lv_color_white() : TDECK_MUTED, 0);
    }
}

void clearNetworks()
{
    view.selectedButton = nullptr;
    view.ssid = "";
    lv_obj_clean(view.list);
    lv_label_set_text(view.selected, "Tap a network, then Connect");
    lv_obj_add_state(view.connect, LV_STATE_DISABLED);
}

void showWifiOff()
{
    view.wifiOff = true;
    view.scanning = view.connecting = false;
    clearNetworks();
    lv_obj_add_state(view.scan, LV_STATE_DISABLED);
    lv_label_set_text(view.status, "Wi-Fi is off - see Device tab");
}

void scan(lv_event_t *)
{
    if (view.scanning) return;
    if (!WifiManagerEnabled()) {
        showWifiOff();
        return;
    }
    view.wifiOff = false;
    clearNetworks();
    lv_label_set_text(view.status, "Scanning...");
    lv_obj_add_state(view.scan, LV_STATE_DISABLED);
    view.scanning = true;
    view.connecting = false;
    WifiManagerRequestScan();
}

// What the T-Deck is doing by itself, so a saved network does not look like it needs a tap.
void showConnection()
{
    WifiAttempt attempt = WifiManagerAttempt();
    if (attempt == view.shownAttempt) return;
    view.shownAttempt = attempt;
    if (attempt == WifiAttempt::Connected)
        lv_label_set_text_fmt(view.status, WifiManagerStored() ? "%s: connected, %d dBm" : "%s: not saved, %d dBm",
                              WifiManagerNetwork(), WifiManagerSignal());
    else if (attempt == WifiAttempt::Connecting && view.failedSsid.isEmpty())
        lv_label_set_text_fmt(view.status, "Connecting to %s...", WifiManagerNetwork());
    else if (attempt == WifiAttempt::Failed && view.failedSsid.isEmpty())
        lv_label_set_text(view.status, "Looking for saved networks...");
}

void populateNetworks()
{
    view.scanning = false;
    lv_obj_remove_state(view.scan, LV_STATE_DISABLED);
    // The result limit leaves room for the password keyboard in LVGL's fixed 64 KB heap.
    int visible = WifiManagerResultCount();
    for (int i = 0; i < visible; ++i) {
        const WifiNetwork &found = WifiManagerResult(i);
        bool saved = WifiManagerIsSaved(found.ssid);
        lv_obj_t *network = lv_list_add_button(view.list, saved ? LV_SYMBOL_OK : LV_SYMBOL_WIFI, found.ssid);
        lv_obj_set_style_pad_ver(network, 5, 0);
        lv_obj_set_style_bg_color(network, TDECK_PANEL, 0);
        lv_obj_set_style_text_color(network, TDECK_ACCENT_2, 0);
        lv_obj_set_style_bg_color(network, lv_color_hex(0x29414A), LV_STATE_CHECKED);
        lv_obj_add_event_cb(network, selectNetwork, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *signal = lv_label_create(network);
        lv_label_set_text_fmt(signal, saved ? "saved %d dBm" : "%d dBm", found.rssi);
        lv_obj_set_style_text_color(signal, TDECK_MUTED, 0);
    }
    int count = WifiManagerFoundCount();
    if (visible < count)
        lv_label_set_text_fmt(view.status, "Showing %d of %d networks", visible, count);
    else
        lv_label_set_text_fmt(view.status, visible == 0 ? "No networks found - scan again" : "%d networks found", visible);
    view.shownAttempt = WifiAttempt::None;
}

void poll(lv_timer_t *)
{
    showToggles();
    if (!WifiManagerEnabled()) {
        if (!view.wifiOff) showWifiOff();
        return;
    }
    if (view.wifiOff) scan(nullptr);
    if (view.scanning) {
        if (WifiManagerScanState() == WifiScanState::Done) populateNetworks();
        else if (WifiManagerScanState() == WifiScanState::Failed) {
            view.scanning = false;
            lv_obj_remove_state(view.scan, LV_STATE_DISABLED);
            reportError("Scan failed - tap Scan to retry");
        }
    }
    if (view.connecting) {
        if (WifiManagerAttempt() == WifiAttempt::Connected) {
            view.connecting = false;
            view.failures = 0;
            view.shownAttempt = WifiAttempt::Connected;
            lv_label_set_text(view.status, WifiManagerStored() ? "Connected and saved" : "Connected, but could not save");
        } else if (WifiManagerAttempt() == WifiAttempt::Failed) {
            view.connecting = false;
            view.shownAttempt = WifiAttempt::Failed;
            WifiFailure why = WifiManagerFailure();
            // Ask for the password again only when it was refused, or when a second try fails too.
            if (why == WifiFailure::Password || ++view.failures >= 2) view.failedSsid = view.connectingSsid;
            char message[40];
            if (why == WifiFailure::WeakSignal) snprintf(message, sizeof(message), "Signal too weak (%d dBm)", WifiManagerSignal());
            else strlcpy(message, why == WifiFailure::Password ? "Failed - check password" :
                         why == WifiFailure::NotFound ? "Network not found" : "Router did not answer", sizeof(message));
            reportError(message);
        }
    }
    if (!view.scanning && !view.connecting) showConnection();
}

void toggleRadio(lv_event_t *event)
{
    switch ((intptr_t)lv_event_get_user_data(event)) {
        case RadioWifi:
            WifiManagerSetEnabled(!WifiManagerEnabled());
            lv_label_set_text(view.deviceStatus, WifiManagerEnabled() ? "Wi-Fi on - finding saved networks" : "Wi-Fi off");
            break;
        case RadioGps: {
            bool enable = !WeatherServiceGet().gpsEnabled;
            WeatherServiceSetGpsEnabled(enable);
            lv_label_set_text(view.deviceStatus, enable ? "GPS on - waiting for satellites" : "GPS off");
            break;
        }
        case RadioBluetooth: {
            bool enable = !DeviceStatusGet().bluetoothEnabled;
            if (!DeviceStatusSetBluetooth(enable))
                lv_label_set_text(view.deviceStatus, "Bluetooth could not be changed");
            else lv_label_set_text(view.deviceStatus, enable ? "Bluetooth radio on (no pairing yet)" : "Bluetooth off");
            break;
        }
    }
    showToggles();
}

void destroy(lv_event_t *)
{
    lv_timer_delete(view.timer);
    view.list = nullptr;
    view.modal = nullptr;
}

void brightness(lv_event_t *event)
{
    ThemeSetBacklight(lv_slider_get_value(static_cast<lv_obj_t *>(lv_event_get_target(event))));
}

void syncTime(lv_event_t *event)
{
    char zone[40];
    lv_dropdown_get_selected_str(static_cast<lv_obj_t *>(lv_event_get_user_data(event)), zone, sizeof(zone));
    Preferences prefs;
    if (!prefs.begin("tdeck", false)) {
        Serial.println("Time: cannot open preferences");
        lv_label_set_text(view.deviceStatus, "Cannot open time settings");
        return;
    }
    bool saved = prefs.putString("timezone", zone) != 0;
    prefs.end();
    if (!saved) {
        Serial.println("Time: could not save timezone");
        lv_label_set_text(view.deviceStatus, "Could not save timezone");
        return;
    }
    bool configured = DeviceStatusSyncTime(zone);
    const char *message = !configured ? "Invalid timezone" :
        WifiManagerEnabled() ? "Time sync requested (daily on Wi-Fi)" : "Timezone saved (Wi-Fi is off)";
    lv_label_set_text(view.deviceStatus, message);
}
}

void SettingsScreenCreate(lv_obj_t *parent)
{
    ThemeApplyScreen(parent);
    ThemeCreateStatusBar(parent);
    view = {};
    lv_obj_t *tabs = lv_tabview_create(parent);
    lv_obj_set_pos(tabs, 0, 28);
    lv_obj_set_size(tabs, 320, 212);
    lv_tabview_set_tab_bar_size(tabs, 28);
    lv_obj_set_style_pad_left(lv_tabview_get_tab_bar(tabs), 62, 0);
    lv_obj_set_style_bg_color(lv_tabview_get_tab_bar(tabs), TDECK_PANEL, 0);
    lv_obj_set_style_text_color(lv_tabview_get_tab_bar(tabs), TDECK_ACCENT_2, 0);
    lv_obj_set_style_bg_color(tabs, TDECK_BG, 0);
    lv_obj_t *wifi = lv_tabview_add_tab(tabs, "Wi-Fi");
    lv_obj_t *device = lv_tabview_add_tab(tabs, "Device");
    lv_obj_set_style_pad_all(wifi, 0, 0);
    lv_obj_set_style_pad_all(device, 0, 0);
    lv_obj_remove_flag(wifi, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(device, LV_OBJ_FLAG_SCROLLABLE);
    button(parent, 6, 29, 50, "Back", back);

    view.status = label(wifi, 8, 8, 208, "Scanning...");
    view.scan = button(wifi, 224, 4, 84, "Scan", scan);
    view.list = lv_list_create(wifi);
    lv_obj_set_pos(view.list, 8, 36);
    lv_obj_set_size(view.list, 300, 100);
    lv_obj_set_style_bg_color(view.list, TDECK_PANEL, 0);
    lv_obj_set_style_pad_all(view.list, 0, 0);
    view.selected = label(wifi, 8, 146, 208, "Tap a network, then Connect");
    view.connect = button(wifi, 224, 140, 84, "Connect", openPassword);
    lv_obj_add_state(view.connect, LV_STATE_DISABLED);

    for (int i = 0; i < RadioCount; ++i) {
        view.toggles[i] = button(device, 8 + i * 104, 4, 96, "", toggleRadio);
        lv_obj_set_height(view.toggles[i], 54);
        lv_obj_remove_event_cb(view.toggles[i], toggleRadio);
        lv_obj_add_event_cb(view.toggles[i], toggleRadio, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_set_style_text_align(view.toggles[i], LV_TEXT_ALIGN_CENTER, 0);
    }
    showToggles();
    label(device, 8, 68, 106, "Brightness");
    lv_obj_t *slider = lv_slider_create(device);
    lv_obj_set_pos(slider, 126, 70);
    lv_obj_set_size(slider, 174, 14);
    lv_slider_set_range(slider, 1, 16);
    lv_slider_set_value(slider, 12, LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, brightness, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_t *timezone = lv_dropdown_create(device);
    lv_obj_set_pos(timezone, 8, 96);
    lv_obj_set_size(timezone, 300, 30);
    lv_dropdown_set_options(timezone, "America/New_York\nAmerica/Chicago\nAmerica/Denver\nAmerica/Los_Angeles");
    Preferences prefs;
    if (prefs.begin("tdeck", true)) {
        String zone = prefs.isKey("timezone") ? prefs.getString("timezone") : "America/New_York";
        prefs.end();
        if (zone == "America/Chicago") lv_dropdown_set_selected(timezone, 1);
        else if (zone == "America/Denver") lv_dropdown_set_selected(timezone, 2);
        else if (zone == "America/Los_Angeles") lv_dropdown_set_selected(timezone, 3);
    } else Serial.println("Time: cannot read saved timezone");
    lv_obj_t *sync = button(device, 8, 132, 136, "Sync time", syncTime);
    lv_obj_remove_event_cb(sync, syncTime);
    lv_obj_add_event_cb(sync, syncTime, LV_EVENT_CLICKED, timezone);
    view.deviceStatus = label(device, 8, 164, 300, "GPS clock + daily Wi-Fi time sync");
    view.timer = lv_timer_create(poll, 250, nullptr);
    if (view.timer == nullptr) {
        Serial.println("FATAL: could not create Wi-Fi scan timer");
        while (true) delay(1000);
    }
    lv_obj_add_event_cb(tabs, destroy, LV_EVENT_DELETE, nullptr);
    scan(nullptr);
}
