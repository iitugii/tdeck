#include "clock_service.h"
#include <Arduino.h>
#include <Preferences.h>
#include <atomic>
#include <esp_attr.h>
#include <esp_sntp.h>
#include <esp_system.h>
#include <soc/esp32s3/rtc.h>
#include <sys/time.h>

namespace {
constexpr uint32_t clockMagic = 0x54434C4B;
constexpr int64_t earliestTime = 1704067200;
constexpr int64_t latestTime = 4102444800LL;
struct RetainedClock {
    uint32_t magic;
    uint32_t accurate;
    int64_t epochUs;
    uint64_t rtcUs;
};
RTC_NOINIT_ATTR volatile RetainedClock retained;
bool approximate = true;
bool saveRequested = false;
bool gpsSynced = false;
uint32_t lastUpdate = 0;
uint32_t lastSave = 0;
uint32_t lastGps = 0;
std::atomic<bool> networkSynced{false};

bool validTime(int64_t value) { return value >= earliestTime && value < latestTime; }

int64_t gpsEpoch(const struct tm &utc)
{
    int year = utc.tm_year + 1900;
    if (year < 2024 || year >= 2100 || utc.tm_mon < 0 || utc.tm_mon > 11 ||
        utc.tm_hour < 0 || utc.tm_hour > 23 || utc.tm_min < 0 || utc.tm_min > 59 ||
        utc.tm_sec < 0 || utc.tm_sec > 60) return 0;
    static const int monthDays[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    bool leap = year % 4 == 0;
    int length = monthDays[utc.tm_mon] + (utc.tm_mon == 1 && leap ? 1 : 0);
    if (utc.tm_mday < 1 || utc.tm_mday > length) return 0;
    int days = 0;
    for (int y = 1970; y < year; ++y) days += 365 + (y % 4 == 0);
    for (int m = 0; m < utc.tm_mon; ++m) days += monthDays[m] + (m == 1 && leap ? 1 : 0);
    days += utc.tm_mday - 1;
    return (int64_t)days * 86400 + utc.tm_hour * 3600 + utc.tm_min * 60 + utc.tm_sec;
}

bool setClock(int64_t epochUs)
{
    struct timeval value;
    value.tv_sec = epochUs / 1000000;
    value.tv_usec = epochUs % 1000000;
    if (settimeofday(&value, nullptr) != 0) {
        Serial.println("Clock: could not set system time");
        return false;
    }
    return true;
}
}

void ClockServiceInit()
{
    uint64_t rtcNow = esp_rtc_get_time_us();
    if (retained.magic == clockMagic && validTime(retained.epochUs / 1000000)) {
        esp_reset_reason_t reason = esp_reset_reason();
        bool continued = reason != ESP_RST_POWERON && reason != ESP_RST_BROWNOUT && reason != ESP_RST_UNKNOWN &&
                         rtcNow >= retained.rtcUs && rtcNow - retained.rtcUs < 7ULL * 86400 * 1000000;
        int64_t elapsed = continued ? rtcNow - retained.rtcUs : 0;
        if (setClock(retained.epochUs + elapsed)) {
            approximate = !continued || retained.accurate != 1;
            Serial.println(approximate ? "Clock: restored approximate retained time" : "Clock: restored running RTC time");
        }
    } else {
        Preferences prefs;
        if (prefs.begin("tdeck", false)) {
            if (prefs.isKey("last_time")) {
                uint64_t saved = prefs.getULong64("last_time");
                if (validTime(saved) && setClock(saved * 1000000))
                    Serial.println("Clock: restored last saved time (approximate until GPS/NTP sync)");
            }
            prefs.end();
        } else Serial.println("Clock: cannot open saved time preferences");
    }
    sntp_set_sync_interval(24UL * 60 * 60 * 1000);
    sntp_set_time_sync_notification_cb([](struct timeval *) { networkSynced.store(true); });
    lastUpdate = millis() - 1000;
    ClockServiceUpdate();
}

void ClockServiceUpdate()
{
    uint32_t now = millis();
    if (networkSynced.exchange(false)) {
        approximate = false;
        saveRequested = true;
        Serial.println("Clock: synchronized over NTP; next regular sync in 24 hours");
    }
    if (now - lastUpdate < 1000) return;
    lastUpdate = now;
    struct timeval value;
    gettimeofday(&value, nullptr);
    if (!validTime(value.tv_sec)) return;
    retained.magic = 0;
    retained.epochUs = (int64_t)value.tv_sec * 1000000 + value.tv_usec;
    retained.rtcUs = esp_rtc_get_time_us();
    retained.accurate = approximate ? 0 : 1;
    retained.magic = clockMagic;
    if (!approximate && (saveRequested || now - lastSave >= 60UL * 60 * 1000)) {
        Preferences prefs;
        bool saved = false;
        if (prefs.begin("tdeck", false)) {
            saved = prefs.putULong64("last_time", value.tv_sec) != 0;
            prefs.end();
        }
        if (!saved) Serial.println("Clock: could not save the time checkpoint");
        saveRequested = false;
        lastSave = now;
    }
}

void ClockServiceSetGpsTime(struct tm utc)
{
    uint32_t now = millis();
    if (!approximate && gpsSynced && now - lastGps < 60UL * 60 * 1000) return;
    // This toolchain has no timegm; GPS UTC must not pass through the local timezone.
    int64_t epoch = gpsEpoch(utc);
    if (!validTime(epoch)) {
        Serial.println("Clock: rejected invalid GPS date/time");
        return;
    }
    if (setClock((int64_t)epoch * 1000000)) {
        approximate = false;
        saveRequested = true;
        gpsSynced = true;
        lastGps = now;
        Serial.println("Clock: synchronized from GPS");
    }
}

bool ClockServiceIsApproximate() { return approximate; }
