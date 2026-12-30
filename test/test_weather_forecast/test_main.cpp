#include <Arduino.h>
#include <ArduinoJson.h>
#include <unity.h>
#include <Preferences.h>
#include <WiFi.h>
#include <lvgl.h>
#include "weather_forecast.h"
#include "clock_service.h"
#include "screen_manager.h"
#include "wifi_manager.h"
#include "device_status.h"
#include "weather_service.h"
#include <esp32-hal-bt.h>

static const char *sample = R"json({
  "utc_offset_seconds":3600,
  "current_units":{"temperature_2m":"\u00b0F"},
  "daily_units":{"temperature_2m_max":"\u00b0F","temperature_2m_min":"\u00b0F","wind_speed_10m_max":"mp/h"},
  "current":{"time":"2026-12-29T17:15","temperature_2m":45.9,"weather_code":3},
  "daily":{
    "time":["2026-12-29","2026-12-30","2026-12-31","2027-01-01"],
    "weather_code":[61,61,80,61],
    "temperature_2m_max":[46.5,48.5,45.9,41.2],
    "temperature_2m_min":[43.2,42.6,38.5,34.8],
    "precipitation_probability_max":[48,98,93,56],
    "wind_speed_10m_max":[14.1,13.0,10.3,10.0]
  }
})json";

static void validForecast()
{
    WeatherForecast forecast;
    char error[96];
    TEST_ASSERT_TRUE(WeatherParseForecast(sample, strlen(sample), forecast, error, sizeof(error)));
    TEST_ASSERT_FLOAT_WITHIN(0.01, 45.9, forecast.currentF);
    TEST_ASSERT_EQUAL_STRING("17:15", forecast.asOf);
    TEST_ASSERT_EQUAL_STRING("2027-01-01", forecast.days[3].date);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 34.8, forecast.days[3].lowF);
    TEST_ASSERT_EQUAL(56, forecast.days[3].precipitationPercent);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 14.1, forecast.days[0].windMph);
}

static void assertRejected(JsonDocument &document)
{
    String json;
    serializeJson(document, json);
    WeatherForecast forecast;
    forecast.currentF = 999;
    char error[96] = {};
    TEST_ASSERT_FALSE(WeatherParseForecast(json.c_str(), json.length(), forecast, error, sizeof(error)));
    TEST_ASSERT_EQUAL_FLOAT(999, forecast.currentF);
    TEST_ASSERT_NOT_EQUAL('\0', error[0]);
}

static void missingDay()
{
    DynamicJsonDocument document(4096);
    deserializeJson(document, sample);
    document["daily"]["time"].as<JsonArray>().remove(3);
    assertRejected(document);
}

static void missingCurrentTemperature()
{
    DynamicJsonDocument document(4096);
    deserializeJson(document, sample);
    document["current"]["temperature_2m"] = nullptr;
    assertRejected(document);
}

static void missingPrecipitation()
{
    DynamicJsonDocument document(4096);
    deserializeJson(document, sample);
    document["daily"]["precipitation_probability_max"][1] = nullptr;
    assertRejected(document);
}

static void nonconsecutiveDates()
{
    DynamicJsonDocument document(4096);
    deserializeJson(document, sample);
    document["daily"]["time"][1] = "2026-12-31";
    assertRejected(document);
}

static void wrongUnits()
{
    DynamicJsonDocument document(4096);
    deserializeJson(document, sample);
    document["current_units"]["temperature_2m"] = "\xC2\xB0" "C";
    assertRejected(document);
}

static void invalidWind()
{
    DynamicJsonDocument document(4096);
    deserializeJson(document, sample);
    document["daily"]["wind_speed_10m_max"][0] = nullptr;
    assertRejected(document);
    document["daily"]["wind_speed_10m_max"][0] = -1;
    assertRejected(document);
    document["daily"]["wind_speed_10m_max"][0] = 14.1;
    document["daily_units"]["wind_speed_10m_max"] = "km/h";
    assertRejected(document);
}

static void gpsClockUsesUtc()
{
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
    tzset();
    struct tm utc = {};
    utc.tm_year = 128;
    utc.tm_mon = 1;
    utc.tm_mday = 29;
    utc.tm_hour = 12;
    utc.tm_min = 34;
    utc.tm_sec = 56;
    ClockServiceSetGpsTime(utc);
    struct tm actual;
    time_t now = time(nullptr);
    TEST_ASSERT_NOT_NULL(gmtime_r(&now, &actual));
    TEST_ASSERT_EQUAL(128, actual.tm_year);
    TEST_ASSERT_EQUAL(1, actual.tm_mon);
    TEST_ASSERT_EQUAL(29, actual.tm_mday);
    TEST_ASSERT_EQUAL(12, actual.tm_hour);
    TEST_ASSERT_EQUAL(34, actual.tm_min);
    TEST_ASSERT_INT_WITHIN(1, 56, actual.tm_sec);
    TEST_ASSERT_FALSE(ClockServiceIsApproximate());
}

static void weatherLabelsFormatNumbers()
{
    lv_init();
    lv_display_t *display = lv_display_create(320, 240);
    lv_obj_t *label = lv_label_create(lv_screen_active());
    lv_label_set_text_fmt(label, "%.4f, %.4f", 1.25, 2.5);
    TEST_ASSERT_EQUAL_STRING("1.2500, 2.5000", lv_label_get_text(label));
    lv_label_set_text_fmt(label, "H %.0f F  L %.0f F", 75.0, 59.0);
    TEST_ASSERT_EQUAL_STRING("H 75 F  L 59 F", lv_label_get_text(label));
    lv_display_delete(display);
}

static void pumpWifi(uint32_t duration, bool stopWhenConnected)
{
    uint32_t started = millis();
    while (millis() - started < duration) {
        WifiManagerUpdate();
        if (stopWhenConnected && WifiManagerAttempt() == WifiAttempt::Connected &&
            WiFi.status() == WL_CONNECTED) return;
        delay(10);
    }
}

static bool readUserNetwork(String &ssid, String &password)
{
    Preferences prefs;
    if (!prefs.begin("tdeck", true)) return false;
    char stored[10 * 98] = {};
    if (prefs.isKey("networks") && prefs.getBytes("networks", stored, sizeof(stored)) >= 98) {
        ssid = stored;
        password = stored + 33;
    } else {
        ssid = prefs.getString("wifi_ssid");
        password = prefs.getString("wifi_pass");
    }
    prefs.end();
    return !ssid.isEmpty();
}

static void startWithEmptyStore()
{
    Preferences prefs;
    TEST_ASSERT_TRUE(prefs.begin("tdecktest", false));
    prefs.clear();
    prefs.end();
    WiFi.disconnect(true);
    delay(300);
    WifiManagerInit("tdecktest");
}

static void savedNetworksPersistInRecentOrder()
{
    startWithEmptyStore();
    char name[16];
    for (int i = 0; i < 11; ++i) {
        snprintf(name, sizeof(name), "network-%d", i);
        TEST_ASSERT_TRUE(WifiManagerRemember(name, "password"));
    }
    TEST_ASSERT_TRUE(WifiManagerRemember("network-1", "changed"));
    TEST_ASSERT_TRUE(WifiManagerRemember("network-11", ""));
    WifiManagerInit("tdecktest");
    TEST_ASSERT_FALSE(WifiManagerIsSaved("network-0"));
    TEST_ASSERT_FALSE(WifiManagerIsSaved("network-2"));
    TEST_ASSERT_TRUE(WifiManagerIsSaved("network-1"));
    TEST_ASSERT_TRUE(WifiManagerIsSaved("network-3"));
    TEST_ASSERT_TRUE(WifiManagerIsSaved("network-11"));
}

static void earlierSingleNetworkIsMigrated()
{
    startWithEmptyStore();
    Preferences prefs;
    TEST_ASSERT_TRUE(prefs.begin("tdecktest", false));
    prefs.putString("wifi_ssid", "old-network");
    prefs.putString("wifi_pass", "old-password");
    prefs.end();
    WifiManagerInit("tdecktest");
    TEST_ASSERT_TRUE(WifiManagerIsSaved("old-network"));
    TEST_ASSERT_TRUE(prefs.begin("tdecktest", true));
    TEST_ASSERT_FALSE(prefs.isKey("wifi_ssid"));
    TEST_ASSERT_FALSE(prefs.isKey("wifi_pass"));
    prefs.end();
}

static void reconnectsAndTogglesWifi()
{
    String ssid, password;
    if (!readUserNetwork(ssid, password)) TEST_IGNORE_MESSAGE("No saved Wi-Fi network");
    startWithEmptyStore();
    TEST_ASSERT_TRUE(WifiManagerRemember("tdeck-test-absent-network", "not-a-real-password"));
    pumpWifi(10000, false);
    TEST_ASSERT_NOT_EQUAL(WL_CONNECTED, WiFi.status());

    // A saved network becoming visible must connect without user action.
    TEST_ASSERT_TRUE(WifiManagerRemember(ssid.c_str(), password.c_str()));
    uint32_t started = millis();
    pumpWifi(60000, true);
    Serial.printf("Connected after appearing: %lu ms\n", (unsigned long)(millis() - started));
    TEST_ASSERT_EQUAL(WL_CONNECTED, WiFi.status());

    WiFi.disconnect();
    delay(500);
    pumpWifi(100, false);
    started = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - started < 60000) pumpWifi(100, false);
    Serial.printf("Reconnected after drop: %lu ms\n", (unsigned long)(millis() - started));
    TEST_ASSERT_EQUAL(WL_CONNECTED, WiFi.status());

    WifiManagerSetEnabled(false);
    pumpWifi(5000, false);
    TEST_ASSERT_EQUAL(WIFI_MODE_NULL, WiFi.getMode());
    WifiManagerInit("tdecktest");
    TEST_ASSERT_FALSE(WifiManagerEnabled());
    WifiManagerSetEnabled(true);
    pumpWifi(60000, true);
    TEST_ASSERT_EQUAL(WL_CONNECTED, WiFi.status());
}

static void bluetoothToggles()
{
    TEST_ASSERT_TRUE(DeviceStatusSetBluetooth(true));
    TEST_ASSERT_TRUE(btStarted());
    TEST_ASSERT_TRUE(DeviceStatusSetBluetooth(false));
    TEST_ASSERT_FALSE(btStarted());
    TEST_ASSERT_TRUE(DeviceStatusSetBluetooth(true));
    TEST_ASSERT_TRUE(btStarted());
    TEST_ASSERT_TRUE(DeviceStatusSetBluetooth(false));
}

static void pumpGps(uint32_t duration)
{
    uint32_t started = millis();
    while (millis() - started < duration) {
        WeatherServiceUpdate();
        delay(5);
    }
}

static void savedForecastShowsAfterRestart()
{
    char previous[512];
    Preferences prefs;
    TEST_ASSERT_TRUE(prefs.begin("tdeck", false));
    size_t previousSize = prefs.isKey("last_wx") ? prefs.getBytes("last_wx", previous, sizeof(previous)) : 0;
    prefs.end();

    WeatherForecast forecast;
    char error[96];
    TEST_ASSERT_TRUE(WeatherParseForecast(sample, strlen(sample), forecast, error, sizeof(error)));
    TEST_ASSERT_TRUE(WeatherServiceSaveForecast(forecast, 1.25, 2.5));
    WeatherServiceInit();
    delay(600);
    WeatherServiceUpdate();

    lv_tick_set_cb([]() -> uint32_t { return millis(); });
    lv_display_t *display = lv_display_create(320, 240);
    ScreenManagerShow(AppScreen::Weather);
    lv_obj_t *footer = lv_obj_get_child(lv_obj_get_child(lv_screen_active(), 1), 6);
    String text = lv_label_get_text(footer);
    ScreenManagerShow(AppScreen::Home);
    lv_display_delete(display);

    TEST_ASSERT_TRUE(prefs.begin("tdeck", false));
    if (previousSize > 0) prefs.putBytes("last_wx", previous, previousSize);
    else prefs.remove("last_wx");
    prefs.end();

    TEST_ASSERT_TRUE(WeatherServiceGet().hasForecast);
    TEST_ASSERT_FALSE(WeatherServiceGet().forecastCurrent);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 45.9, WeatherServiceGet().forecast.currentF);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text.c_str(), "Saved Tue Dec 29 17:15"), text.c_str());
}

static void gpsSleepsAndWakes()
{
    WeatherServiceSetGpsEnabled(true);
    uint32_t started = millis();
    while (!WeatherServiceGet().gpsReceiving && millis() - started < 40000) pumpGps(100);
    TEST_ASSERT_TRUE_MESSAGE(WeatherServiceGet().gpsReceiving, "GPS silent before the toggle");

    WeatherServiceSetGpsEnabled(false);
    pumpGps(5000);
    uint32_t bytes = WeatherServiceGpsByteCount();
    pumpGps(5000);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(bytes, WeatherServiceGpsByteCount(), "GPS did not go to sleep");
    TEST_ASSERT_FALSE(WeatherServiceGet().gpsReceiving);

    WeatherServiceSetGpsEnabled(true);
    started = millis();
    while (!WeatherServiceGet().gpsReceiving && millis() - started < 15000) pumpGps(100);
    Serial.printf("GPS woke after %lu ms\n", (unsigned long)(millis() - started));
    TEST_ASSERT_TRUE_MESSAGE(WeatherServiceGet().gpsReceiving, "GPS did not wake");
}

static void deviceTabTogglesRadios()
{
    startWithEmptyStore();
    lv_tick_set_cb([]() -> uint32_t { return millis(); });
    lv_display_t *display = lv_display_create(320, 240);
    ScreenManagerShow(AppScreen::Settings);
    lv_obj_t *content = lv_tabview_get_content(lv_obj_get_child(lv_screen_active(), 1));
    lv_obj_t *device = lv_obj_get_child(content, 1);
    lv_obj_t *toggles[3];
    for (int i = 0; i < 3; ++i) toggles[i] = lv_obj_get_child(device, i);

    lv_obj_send_event(toggles[0], LV_EVENT_CLICKED, nullptr);
    TEST_ASSERT_FALSE(WifiManagerEnabled());
    TEST_ASSERT_NOT_NULL(strstr(lv_label_get_text(lv_obj_get_child(toggles[0], 0)), "Off"));
    lv_obj_send_event(toggles[0], LV_EVENT_CLICKED, nullptr);
    TEST_ASSERT_TRUE(WifiManagerEnabled());
    for (int i = 1; i < 3; ++i) {
        String before = lv_label_get_text(lv_obj_get_child(toggles[i], 0));
        lv_obj_send_event(toggles[i], LV_EVENT_CLICKED, nullptr);
        TEST_ASSERT_TRUE(before != lv_label_get_text(lv_obj_get_child(toggles[i], 0)));
        lv_obj_send_event(toggles[i], LV_EVENT_CLICKED, nullptr);
        TEST_ASSERT_TRUE(before == lv_label_get_text(lv_obj_get_child(toggles[i], 0)));
    }
    lv_obj_update_layout(lv_screen_active());
    lv_area_t contentArea, area;
    lv_obj_get_coords(content, &contentArea);
    for (uint32_t i = 0; i < lv_obj_get_child_count(device); ++i) {
        lv_obj_get_coords(lv_obj_get_child(device, i), &area);
        TEST_ASSERT_LESS_OR_EQUAL(contentArea.y2, area.y2);
    }
    ScreenManagerShow(AppScreen::Home);
    lv_display_delete(display);
}

static void wifiListAndScreenLifecycle()
{
    startWithEmptyStore();
    lv_tick_set_cb([]() -> uint32_t { return millis(); });
    lv_display_t *display = lv_display_create(320, 240);
    uint32_t started = millis();
    ScreenManagerShow(AppScreen::Settings);
    TEST_ASSERT_LESS_THAN_UINT32(1000, millis() - started);
    lv_obj_t *tabs = lv_obj_get_child(lv_screen_active(), 1);
    lv_obj_t *content = lv_tabview_get_content(tabs);
    lv_obj_t *wifi = lv_obj_get_child(content, 0);
    lv_obj_t *status = lv_obj_get_child(wifi, 0);
    lv_obj_t *list = lv_obj_get_child(wifi, 2);
    lv_obj_t *connect = lv_obj_get_child(wifi, 4);
    uint32_t deadline = millis() + 25000;
    while (strcmp(lv_label_get_text(status), "Scanning...") == 0 && millis() < deadline) {
        WifiManagerUpdate();
        lv_timer_handler();
        delay(10);
    }
    TEST_ASSERT_NOT_EQUAL(0, strcmp(lv_label_get_text(status), "Scanning..."));
    TEST_ASSERT_NOT_EQUAL(0, strncmp(lv_label_get_text(status), "Scan failed", 11));
    if (lv_obj_get_child_count(list) > 0) {
        lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, nullptr);
        TEST_ASSERT_FALSE(lv_obj_has_state(connect, LV_STATE_DISABLED));
        uint32_t children = lv_obj_get_child_count(lv_screen_active());
        lv_obj_send_event(connect, LV_EVENT_CLICKED, nullptr);
        TEST_ASSERT_EQUAL(children + 1, lv_obj_get_child_count(lv_screen_active()));
        lv_obj_t *modal = lv_obj_get_child(lv_screen_active(), -1);
        TEST_ASSERT_NOT_NULL(modal);
        lv_obj_t *keyboard = lv_obj_get_child(modal, 4);
        TEST_ASSERT_TRUE(lv_obj_check_type(keyboard, &lv_keyboard_class));
        lv_obj_update_layout(lv_screen_active());
        lv_area_t modalArea, keyboardArea;
        lv_obj_get_coords(modal, &modalArea);
        lv_obj_get_coords(keyboard, &keyboardArea);
        TEST_ASSERT_LESS_OR_EQUAL(modalArea.y2, keyboardArea.y2);
        lv_obj_send_event(lv_obj_get_child(modal, 1), LV_EVENT_CLICKED, nullptr);
        TEST_ASSERT_EQUAL(children, lv_obj_get_child_count(lv_screen_active()));
    }
    ScreenManagerShow(AppScreen::Weather);
    lv_obj_update_layout(lv_screen_active());
    lv_timer_handler();
    ScreenManagerShow(AppScreen::Home);
    lv_timer_handler();
    lv_display_delete(display);
}

static void assertSettingsScanSucceeds()
{
    lv_tick_set_cb([]() -> uint32_t { return millis(); });
    lv_display_t *display = lv_display_create(320, 240);
    ScreenManagerShow(AppScreen::Settings);
    lv_obj_t *content = lv_tabview_get_content(lv_obj_get_child(lv_screen_active(), 1));
    lv_obj_t *status = lv_obj_get_child(lv_obj_get_child(content, 0), 0);
    uint32_t started = millis();
    while (strcmp(lv_label_get_text(status), "Scanning...") == 0 && millis() - started < 25000) {
        WifiManagerUpdate();
        lv_timer_handler();
        delay(10);
    }
    char result[64];
    strlcpy(result, lv_label_get_text(status), sizeof(result));
    Serial.printf("Scan result after %lu ms: %s\n", (unsigned long)(millis() - started), result);
    ScreenManagerShow(AppScreen::Home);
    lv_display_delete(display);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(result, "network"), result);
    TEST_ASSERT_NULL_MESSAGE(strstr(result, "No networks"), result);
}

static void scanWhileSavedNetworkIsAbsent()
{
    startWithEmptyStore();
    WifiManagerConnect("tdeck-test-absent-network", "not-a-real-password");
    delay(500);
    assertSettingsScanSucceeds();
    WiFi.disconnect(true);
    delay(500);
}

static void scanWhileConnected()
{
    String ssid, password;
    if (!readUserNetwork(ssid, password)) TEST_IGNORE_MESSAGE("No saved Wi-Fi network");
    startWithEmptyStore();
    WifiManagerConnect(ssid.c_str(), password.c_str());
    pumpWifi(20000, true);
    if (WiFi.status() != WL_CONNECTED) TEST_IGNORE_MESSAGE("Saved network not in range");
    TEST_ASSERT_TRUE(WifiManagerIsSaved(ssid.c_str()));
    assertSettingsScanSucceeds();
    TEST_ASSERT_EQUAL(WL_CONNECTED, WiFi.status());
    WiFi.disconnect(true);
    delay(500);
}

void setup()
{
    Serial.begin(115200);
    delay(2000);
    UNITY_BEGIN();
    RUN_TEST(validForecast);
    RUN_TEST(missingDay);
    RUN_TEST(missingCurrentTemperature);
    RUN_TEST(missingPrecipitation);
    RUN_TEST(nonconsecutiveDates);
    RUN_TEST(wrongUnits);
    RUN_TEST(invalidWind);
    RUN_TEST(gpsClockUsesUtc);
    RUN_TEST(weatherLabelsFormatNumbers);
    RUN_TEST(wifiListAndScreenLifecycle);
    RUN_TEST(scanWhileConnected);
    RUN_TEST(scanWhileSavedNetworkIsAbsent);
    RUN_TEST(savedNetworksPersistInRecentOrder);
    RUN_TEST(earlierSingleNetworkIsMigrated);
    RUN_TEST(reconnectsAndTogglesWifi);
    RUN_TEST(savedForecastShowsAfterRestart);
    RUN_TEST(gpsSleepsAndWakes);
    RUN_TEST(bluetoothToggles);
    RUN_TEST(deviceTabTogglesRadios);
    // These tests change the saved radio switches; leave the defaults behind.
    DeviceStatusSetBluetooth(false);
    WeatherServiceSetGpsEnabled(true);
    UNITY_END();
}

void loop() {}
