#include "weather_service.h"
#include "clock_service.h"
#include <Arduino.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <TinyGPSPlus.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <time.h>

extern const uint8_t trustedCaBundle[] asm("_binary_x509_crt_bundle_start");

namespace {
constexpr uint32_t refreshInterval = 15 * 60 * 1000;
constexpr uint32_t retryInterval = 60 * 1000;
constexpr uint32_t backgroundInterval = 30 * 60 * 1000;
constexpr uint32_t backgroundRetryInterval = 5 * 60 * 1000;
constexpr double locationThresholdMeters = 2000;
TinyGPSPlus gps;
WeatherStatus status;
QueueHandle_t requests = nullptr;
QueueHandle_t results = nullptr;
bool active = false;
bool keepFresh = false;
bool refreshRequested = false;
bool tried = false;
bool fresh = false;
uint32_t lastAttempt = 0;
uint32_t lastSuccess = 0;
uint32_t lastSentence = 0;
uint32_t lastPoll = 0;
constexpr uint32_t gpsBaudRates[] = {9600, 38400, 115200, 57600, 19200};
size_t gpsBaudIndex = 0;
uint32_t baudStarted = 0;
uint32_t baudBytes = 0;
uint32_t gpsBytes = 0;
uint32_t gpsEnabledAt = 0;
uint32_t lastSleepCommand = 0;
uint32_t savedBaud = 0;
bool sentenceSinceEnable = false;
double forecastLatitude = 0;
double forecastLongitude = 0;
char lastError[96] = {};
char json[weatherJsonSize] = {};        // guarded by jsonLock, because Cortana reads it from her own task
portMUX_TYPE jsonLock = portMUX_INITIALIZER_UNLOCKED;

struct Request {
    double latitude;
    double longitude;
};

struct SavedForecast {
    WeatherForecast forecast;
    Request location;
};

struct Result {
    Request location;
    WeatherForecast forecast;
    bool success = false;
    char error[96] = {};
};

void publishJson()
{
    static char next[weatherJsonSize];
    if (!WeatherToJson(status.forecast, next, sizeof(next))) next[0] = '\0';
    portENTER_CRITICAL(&jsonLock);
    memcpy(json, next, sizeof(json));
    portEXIT_CRITICAL(&jsonLock);
}

void fetchForecast(const Request &request, Result &result)
{
    WiFiClientSecure client;
    client.setCACertBundle(trustedCaBundle);
    client.setHandshakeTimeout(12);
    HTTPClient http;
    http.useHTTP10(true);
    http.setConnectTimeout(8000);
    http.setTimeout(8000);
    char url[384];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.3f&longitude=%.3f"
             "&current=temperature_2m,weather_code"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,wind_speed_10m_max"
             "&temperature_unit=fahrenheit&wind_speed_unit=mph&timezone=auto&forecast_days=4",
             request.latitude, request.longitude);
    if (!http.begin(client, url)) {
        strlcpy(result.error, "Could not start weather HTTPS request", sizeof(result.error));
        return;
    }
    int code = http.GET();
    if (code != HTTP_CODE_OK) {
        if (code < 0)
            snprintf(result.error, sizeof(result.error), "Weather connection: %s", HTTPClient::errorToString(code).c_str());
        else
            snprintf(result.error, sizeof(result.error), "Weather service returned HTTP %d", code);
    } else if (http.getSize() > 8192) {
        strlcpy(result.error, "Weather response exceeds size limit", sizeof(result.error));
    } else {
        String body = http.getString();
        if (body.length() > 8192)
            strlcpy(result.error, "Weather response exceeds size limit", sizeof(result.error));
        else
            result.success = WeatherParseForecast(body.c_str(), body.length(), result.forecast,
                                                  result.error, sizeof(result.error));
    }
    http.end();
}

void worker(void *)
{
    Request request;
    while (true) {
        if (xQueueReceive(requests, &request, portMAX_DELAY) != pdTRUE) continue;
        Result result;
        result.location = request;
        fetchForecast(request, result);
        if (!result.success) Serial.printf("Weather: %s\n", result.error);
        else Serial.println("Weather: four-day forecast received over verified HTTPS");
        xQueueOverwrite(results, &result);
    }
}

void sleepGps()
{
    // u-blox UBX-RXM-PMREQ: stay in backup until activity on the module's UART RX.
    uint8_t message[24] = {0xB5, 0x62, 0x02, 0x41, 16, 0};
    message[14] = 0x06;
    message[18] = 0x08;
    for (size_t i = 2; i < 22; ++i) {
        message[22] += message[i];
        message[23] += message[22];
    }
    Serial1.write(message, sizeof(message));
    lastSleepCommand = millis();
}

void wakeGps()
{
    const uint8_t wake[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    Serial1.write(wake, sizeof(wake));
}

bool forecastIsToday()
{
    time_t local = time(nullptr) + status.forecast.utcOffsetSeconds;
    struct tm day;
    char date[11];
    if (gmtime_r(&local, &day) == nullptr) return false;
    strftime(date, sizeof(date), "%Y-%m-%d", &day);
    return strcmp(date, status.forecast.days[0].date) == 0;
}
}

void WeatherServiceInit()
{
    Preferences prefs;
    if (prefs.begin("tdeck", false)) {
        status.gpsEnabled = !prefs.isKey("gps_on") || prefs.getBool("gps_on");
        savedBaud = prefs.isKey("gps_baud") ? prefs.getUInt("gps_baud") : 0;
        SavedForecast saved;
        if (prefs.isKey("last_wx") && prefs.getBytesLength("last_wx") == sizeof(saved) &&
            prefs.getBytes("last_wx", &saved, sizeof(saved)) == sizeof(saved)) {
            status.forecast = saved.forecast;
            status.hasForecast = true;
            forecastLatitude = saved.location.latitude;
            forecastLongitude = saved.location.longitude;
            publishJson();
        }
        prefs.end();
    } else {
        Serial.println("Weather: cannot read GPS settings");
    }
    for (size_t i = 0; i < sizeof(gpsBaudRates) / sizeof(*gpsBaudRates); ++i)
        if (gpsBaudRates[i] == savedBaud) gpsBaudIndex = i;
    Serial1.setRxBufferSize(2048);
    Serial1.begin(gpsBaudRates[gpsBaudIndex], SERIAL_8N1, 44, 43);
    // The module stays powered across a reset and may still be asleep.
    if (status.gpsEnabled) wakeGps();
    baudStarted = millis();
    requests = xQueueCreate(1, sizeof(Request));
    results = xQueueCreate(1, sizeof(Result));
    if (requests == nullptr || results == nullptr ||
        xTaskCreate(worker, "weather", 12288, nullptr, 1, nullptr) != pdPASS) {
        Serial.println("FATAL: could not initialize weather worker");
        while (true) delay(1000);
    }
    Serial.println("Weather: GPS UART ready; waiting for NMEA on GPIO44");
}

void WeatherServiceUpdate()
{
    uint32_t now = millis();
    bool received = false;
    for (int i = 0; i < 256 && Serial1.available(); ++i) {
        ++gpsBytes;
        ++baudBytes;
        received = true;
        int value = Serial1.read();
        if (status.gpsEnabled && gps.encode(value)) {
            lastSentence = now;
            sentenceSinceEnable = true;
        }
    }
    // Still talking means it missed the command or was woken up again.
    if (!status.gpsEnabled && received && now - lastSleepCommand >= 2000) sleepGps();
    if (sentenceSinceEnable && savedBaud != gpsBaudRates[gpsBaudIndex]) {
        savedBaud = gpsBaudRates[gpsBaudIndex];
        Preferences prefs;
        if (!prefs.begin("tdeck", false) || prefs.putUInt("gps_baud", savedBaud) == 0)
            Serial.println("Weather: could not save GPS baud rate");
        prefs.end();
    }
    if (status.gpsEnabled && now - baudStarted >= 4000 &&
        (gps.passedChecksum() == 0 ||
         (now - lastSentence >= 30000 && now - gpsEnabledAt >= 30000))) {
        Serial.printf("Weather: GPS probe at %lu baud received %lu bytes\n",
                      (unsigned long)gpsBaudRates[gpsBaudIndex], (unsigned long)baudBytes);
        gpsBaudIndex = (gpsBaudIndex + 1) % (sizeof(gpsBaudRates) / sizeof(*gpsBaudRates));
        Serial1.updateBaudRate(gpsBaudRates[gpsBaudIndex]);
        baudStarted = now;
        baudBytes = 0;
    }
    Result result;
    if (xQueueReceive(results, &result, 0) == pdTRUE) {
        status.loading = false;
        if (result.success) {
            status.forecast = result.forecast;
            status.hasForecast = true;
            forecastLatitude = result.location.latitude;
            forecastLongitude = result.location.longitude;
            lastSuccess = now;
            fresh = true;
            lastError[0] = '\0';
            publishJson();
            if (!WeatherServiceSaveForecast(result.forecast, result.location.latitude, result.location.longitude))
                Serial.println("Weather: could not save the forecast");
        } else {
            strlcpy(lastError, result.error, sizeof(lastError));
        }
    }
    if (now - lastPoll < 500) return;
    lastPoll = now;
    bool hadFix = status.gpsFixed;
    bool wasReceiving = status.gpsReceiving;
    status.gpsReceiving = sentenceSinceEnable && now - lastSentence < 5000;
    if (status.gpsReceiving != wasReceiving)
        Serial.println(status.gpsReceiving ? "Weather: valid GPS NMEA data received" : "Weather: GPS data timed out");
    status.gpsFixed = status.gpsReceiving && gps.location.isValid() && gps.location.age() < 15000;
    status.satellites = status.gpsReceiving && gps.satellites.isValid() && gps.satellites.age() < 15000 ?
        gps.satellites.value() : 0;
    if (status.gpsFixed) {
        status.latitude = gps.location.lat();
        status.longitude = gps.location.lng();
    }
    if (status.gpsEnabled && gps.date.isValid() && gps.time.isValid() && gps.date.age() < 2000 &&
        gps.time.age() < 2000 && gps.date.year() >= 2024) {
        struct tm utc = {};
        utc.tm_year = gps.date.year() - 1900;
        utc.tm_mon = gps.date.month() - 1;
        utc.tm_mday = gps.date.day();
        utc.tm_hour = gps.time.hour();
        utc.tm_min = gps.time.minute();
        utc.tm_sec = gps.time.second();
        ClockServiceSetGpsTime(utc);
    }
    if (status.gpsFixed != hadFix)
        Serial.println(status.gpsFixed ? "Weather: GPS fix acquired" : "Weather: GPS fix lost");
    bool moved = status.hasForecast && status.gpsFixed &&
        TinyGPSPlus::distanceBetween(status.latitude, status.longitude, forecastLatitude, forecastLongitude) >
        locationThresholdMeters;
    status.forecastToday = status.hasForecast && forecastIsToday();
    if (moved || !status.forecastToday) fresh = false;
    status.forecastCurrent = status.hasForecast && fresh;
    status.forecastAgeMinutes = (now - lastSuccess) / 60000;
    status.offline = WiFi.status() != WL_CONNECTED;

    if (status.loading) strlcpy(status.message, "Updating forecast...", sizeof(status.message));
    else if (!status.gpsEnabled)
        strlcpy(status.message, "GPS is off - enable in Settings > Device", sizeof(status.message));
    else if (status.offline) strlcpy(status.message, "Offline: Wi-Fi or hotspot required", sizeof(status.message));
    else if (!status.gpsFixed)
        strlcpy(status.message, "Waiting for GPS fix; try outdoors", sizeof(status.message));
    else if (time(nullptr) < 1704067200)
        strlcpy(status.message, "Waiting for internet time sync", sizeof(status.message));
    else if (lastError[0] != '\0')
        strlcpy(status.message, lastError, sizeof(status.message));
    else if (!fresh)
        strlcpy(status.message, "Open Weather or tap refresh to update", sizeof(status.message));
    else
        snprintf(status.message, sizeof(status.message), "As of %s | fetched %lu min ago",
                 status.forecast.asOf, (unsigned long)status.forecastAgeMinutes);

    bool ready = !status.loading && !status.offline && time(nullptr) >= 1704067200;
    bool needed = refreshRequested || !fresh || now - lastSuccess >= refreshInterval;
    bool due = !tried || now - lastAttempt >= retryInterval || (refreshRequested && lastError[0] == '\0');
    bool forScreen = active && needed && due && status.gpsFixed;
    // With GPS off, nothing is sent out: she uses the saved forecast.
    bool inBackground = keepFresh && status.gpsEnabled && (status.gpsFixed || status.hasForecast) &&
        (!fresh || now - lastSuccess >= backgroundInterval) &&
        (!tried || now - lastAttempt >= backgroundRetryInterval);
    if (ready && (forScreen || inBackground)) {
        Request request{status.latitude, status.longitude};
        if (!status.gpsFixed) request = {forecastLatitude, forecastLongitude};
        if (xQueueSend(requests, &request, 0) == pdTRUE) {
            status.loading = true;
            refreshRequested = false;
            tried = true;
            lastAttempt = now;
            strlcpy(status.message, "Updating forecast...", sizeof(status.message));
        } else {
            Serial.println("Weather: request queue is busy");
            strlcpy(status.message, "Weather request queue is busy", sizeof(status.message));
        }
    }
}

void WeatherServiceSetActive(bool enabled)
{
    active = enabled;
    if (enabled && !fresh) refreshRequested = true;
}

bool WeatherServiceSaveForecast(const WeatherForecast &forecast, double latitude, double longitude)
{
    SavedForecast saved{forecast, {latitude, longitude}};
    Preferences prefs;
    if (!prefs.begin("tdeck", false)) return false;
    bool stored = prefs.putBytes("last_wx", &saved, sizeof(saved)) == sizeof(saved);
    prefs.end();
    return stored;
}

void WeatherServiceRefresh() { refreshRequested = true; }
void WeatherServiceKeepFresh(bool enabled) { keepFresh = enabled; }

void WeatherServiceJson(char *out, size_t size)
{
    if (size == 0) return;
    portENTER_CRITICAL(&jsonLock);
    strlcpy(out, json, size);
    portEXIT_CRITICAL(&jsonLock);
}

uint32_t WeatherServiceGpsByteCount() { return gpsBytes; }

void WeatherServiceSetGpsEnabled(bool enabled)
{
    Preferences prefs;
    if (!prefs.begin("tdeck", false) || prefs.putBool("gps_on", enabled) == 0)
        Serial.println("Weather: could not save the GPS setting");
    prefs.end();
    status.gpsEnabled = enabled;
    status.gpsReceiving = status.gpsFixed = false;
    status.satellites = 0;
    sentenceSinceEnable = false;
    lastPoll = 0;
    if (enabled) {
        wakeGps();
        gpsEnabledAt = baudStarted = millis();
        baudBytes = 0;
    } else {
        sleepGps();
    }
}
const WeatherStatus &WeatherServiceGet() { return status; }
