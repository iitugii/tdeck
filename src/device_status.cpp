#include "device_status.h"
#include <Arduino.h>
#include <Preferences.h>
#include <SD.h>
#include <WiFi.h>
#include <esp_bt.h>
#include <time.h>

namespace {
constexpr uint8_t batteryPin = 4;
constexpr uint8_t sdChipSelect = 39;
DeviceStatus status;
SPIClass *sharedSpi = nullptr;
uint32_t lastUpdate = 0;
uint32_t lastSensors = 0;
uint32_t filteredMillivolts = 0;
String timezoneName = "America/New_York";
bool sdChecked = false;
bool batteryChecked = false;

const char *timezoneRule(const char *name)
{
    if (strcmp(name, "America/New_York") == 0) return "EST5EDT,M3.2.0,M11.1.0";
    if (strcmp(name, "America/Chicago") == 0) return "CST6CDT,M3.2.0,M11.1.0";
    if (strcmp(name, "America/Denver") == 0) return "MST7MDT,M3.2.0,M11.1.0";
    if (strcmp(name, "America/Los_Angeles") == 0) return "PST8PDT,M3.2.0,M11.1.0";
    return nullptr;
}

int batteryPercent(uint32_t millivolts)
{
    // Approximate single-cell Li-ion discharge curve, not a fuel-gauge reading.
    constexpr uint16_t voltages[] = {3300, 3500, 3600, 3700, 3750, 3800, 3850, 3900, 4000, 4100, 4200};
    constexpr uint8_t percentages[] = {0, 5, 10, 20, 35, 50, 60, 70, 80, 90, 100};
    if (millivolts <= voltages[0]) return 0;
    for (size_t i = 1; i < sizeof(voltages) / sizeof(*voltages); ++i) {
        if (millivolts <= voltages[i]) {
            return percentages[i - 1] + (millivolts - voltages[i - 1]) *
                (percentages[i] - percentages[i - 1]) / (voltages[i] - voltages[i - 1]);
        }
    }
    return 100;
}

void updateBattery()
{
    uint32_t sum = 0;
    for (int i = 0; i < 16; ++i) sum += analogReadMilliVolts(batteryPin);
    // GPIO4 sees the supply rail through a 1:2 divider, including USB when attached.
    uint32_t millivolts = sum * 2 / 16;
    if (millivolts < 2500 || millivolts > 6000) {
        if (!batteryChecked || status.batteryPercent != -1 || status.externalPower)
            Serial.printf("Status: invalid battery reading: %u mV\n", (unsigned)millivolts);
        filteredMillivolts = 0;
        status.batteryPercent = -1;
        status.externalPower = false;
        batteryChecked = true;
        return;
    }
    // Allow ADC tolerance above a full 4.2 V cell; this is not a charging-status pin.
    if (millivolts > 4300) {
        if (!batteryChecked || !status.externalPower)
            Serial.printf("Status: external power=%u mV; battery estimate unavailable on USB\n", (unsigned)millivolts);
        status.externalPower = true;
        status.batteryPercent = -1;
        filteredMillivolts = 0;
        batteryChecked = true;
        return;
    }
    bool wasExternal = status.externalPower;
    status.externalPower = false;
    filteredMillivolts = filteredMillivolts == 0 ? millivolts : (filteredMillivolts * 3 + millivolts) / 4;
    int previous = status.batteryPercent;
    status.batteryPercent = batteryPercent(filteredMillivolts);
    if (!batteryChecked || wasExternal || previous != status.batteryPercent)
        Serial.printf("Status: battery=%u mV (~%d%%)\n", (unsigned)filteredMillivolts, status.batteryPercent);
    batteryChecked = true;
}

void updateSD()
{
    bool wasReady = status.sdReady;
    if (status.sdReady) {
        uint8_t sector[512];
        // cardType() is cached; a real read detects removal or an I/O failure.
        status.sdReady = SD.readRAW(sector, 0);
        if (!status.sdReady) SD.end();
    } else {
        // Reuse TFT_eSPI's bus, on the LVGL thread, never a second SPI owner.
        status.sdReady = SD.begin(sdChipSelect, *sharedSpi, 800000);
        if (status.sdReady && SD.cardType() == CARD_NONE) {
            SD.end();
            status.sdReady = false;
        }
    }
    if (!sdChecked || wasReady != status.sdReady)
        Serial.println(status.sdReady ? "Status: SD mounted" : "Status: SD absent or unreadable");
    sdChecked = true;
}
}

bool DeviceStatusSyncTime(const char *timezone)
{
    const char *rule = timezoneRule(timezone);
    if (rule == nullptr) {
        Serial.println("Status: unsupported timezone; time configuration unchanged");
        return false;
    }
    timezoneName = timezone;
    // SNTP needs the network stack, which does not exist until Wi-Fi has been started.
    if (!(WiFi.getMode() & WIFI_MODE_STA)) {
        setenv("TZ", rule, 1);
        tzset();
        return true;
    }
    configTzTime(rule, "pool.ntp.org", "time.nist.gov");
    Serial.println("Status: NTP configured; synchronization requires Wi-Fi");
    return true;
}

bool DeviceStatusSetBluetooth(bool enabled)
{
    Preferences prefs;
    if (!prefs.begin("tdeck", false) || prefs.putBool("bt_on", enabled) == 0)
        Serial.println("Status: could not save the Bluetooth setting");
    prefs.end();
    bool changed = enabled ? btStart() : btStop();
    if (!changed) Serial.println("Status: Bluetooth controller change failed");
    status.bluetoothEnabled = btStarted();
    return changed;
}

void DeviceStatusInit(SPIClass &spi)
{
    sharedSpi = &spi;
    pinMode(batteryPin, INPUT);
    analogReadResolution(12);
    analogSetPinAttenuation(batteryPin, ADC_11db);
    updateBattery();
    updateSD();

    Preferences prefs;
    bool bluetooth = false;
    if (prefs.begin("tdeck", false)) {
        if (prefs.isKey("timezone")) timezoneName = prefs.getString("timezone");
        bluetooth = prefs.isKey("bt_on") && prefs.getBool("bt_on");
        prefs.end();
    } else {
        Serial.println("Status: cannot open preferences; saved timezone unavailable");
    }
    if (timezoneRule(timezoneName.c_str()) == nullptr) {
        Serial.println("Status: invalid saved timezone; using America/New_York");
        timezoneName = "America/New_York";
    }
    const char *rule = timezoneRule(timezoneName.c_str());
    setenv("TZ", rule, 1);
    tzset();
    if (bluetooth && !btStart()) Serial.println("Status: could not start Bluetooth");
    lastSensors = millis();
    lastUpdate = lastSensors - 1000;
    DeviceStatusUpdate();
    Serial.println(status.bluetoothEnabled ? "Status: Bluetooth controller on" : "Status: Bluetooth controller off");
}

void DeviceStatusUpdate()
{
    uint32_t now = millis();
    if (now - lastUpdate < 1000) return;
    lastUpdate = now;
    WiFiState previousWiFi = status.wifi;
    wl_status_t wifi = WiFi.status();
    if (!(WiFi.getMode() & WIFI_MODE_STA)) status.wifi = WiFiState::Off;
    else if (wifi == WL_CONNECTED) status.wifi = WiFiState::Connected;
    else if (wifi == WL_CONNECT_FAILED || wifi == WL_NO_SSID_AVAIL) status.wifi = WiFiState::Error;
    else status.wifi = WiFiState::Disconnected;
    if (status.wifi != previousWiFi) {
        Serial.printf("Status: Wi-Fi state=%d\n", (int)status.wifi);
        if (status.wifi == WiFiState::Connected) DeviceStatusSyncTime(timezoneName.c_str());
    }
    status.bluetoothEnabled = esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED;
    if (now - lastSensors >= 5000) {
        updateBattery();
        updateSD();
        lastSensors = millis();
    }
}

const DeviceStatus &DeviceStatusGet() { return status; }
