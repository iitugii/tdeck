#include "wifi_manager.h"
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>

namespace {
constexpr uint32_t searchInterval = 20000;
constexpr uint32_t attemptTimeout = 20000;

struct SavedNetwork {
    char ssid[33];
    char password[65];
};

// Most recently connected first.
SavedNetwork saved[wifiMaxSaved];
size_t savedCount = 0;
bool triedSaved[wifiMaxSaved];
const char *preferences = "tdeck";

bool enabled = true;
WifiScanState scanState = WifiScanState::Idle;
bool scanStarted = false;
uint32_t scanRequested = 0;
uint32_t lastScanStart = 0;
WifiNetwork results[wifiMaxResults];
size_t resultCount = 0;
size_t foundCount = 0;

WifiAttempt attempt = WifiAttempt::None;
SavedNetwork target;
uint32_t attemptStarted = 0;
uint32_t lastBegin = 0;
bool loggingDisconnects = false;
uint32_t nextSearch = 0;

int findSaved(const char *ssid)
{
    for (size_t i = 0; i < savedCount; ++i)
        if (strcmp(saved[i].ssid, ssid) == 0) return i;
    return -1;
}

bool store()
{
    Preferences prefs;
    if (!prefs.begin(preferences, false)) return false;
    size_t bytes = savedCount * sizeof(SavedNetwork);
    bool stored = prefs.putBytes("networks", saved, bytes) == bytes;
    prefs.end();
    return stored;
}

void load()
{
    savedCount = 0;
    Preferences prefs;
    if (!prefs.begin(preferences, false)) {
        Serial.println("Wi-Fi: cannot open preferences; saved networks unavailable");
        return;
    }
    enabled = prefs.isKey("wifi_on") ? prefs.getBool("wifi_on") : true;
    size_t bytes = prefs.isKey("networks") ? prefs.getBytesLength("networks") : 0;
    if (bytes > 0 && bytes <= sizeof(saved) && bytes % sizeof(SavedNetwork) == 0 &&
        prefs.getBytes("networks", saved, bytes) == bytes)
        savedCount = bytes / sizeof(SavedNetwork);
    String oldSsid = prefs.isKey("wifi_ssid") ? prefs.getString("wifi_ssid") : String();
    String oldPassword = prefs.isKey("wifi_pass") ? prefs.getString("wifi_pass") : String();
    prefs.end();
    // Carry over the single network saved by earlier firmware.
    if (!oldSsid.isEmpty() && WifiManagerRemember(oldSsid.c_str(), oldPassword.c_str()) &&
        prefs.begin(preferences, false)) {
        prefs.remove("wifi_ssid");
        prefs.remove("wifi_pass");
        prefs.end();
    }
}

void startAttempt(const SavedNetwork &network)
{
    target = network;
    WiFi.disconnect();
    // Disconnecting is asynchronous; a stale "connected" state would look like success.
    for (int i = 0; i < 100 && WiFi.status() == WL_CONNECTED; ++i) delay(5);
    attemptStarted = millis();
    lastBegin = attemptStarted;
    attempt = WifiAttempt::Connecting;
    if (WiFi.begin(target.ssid, target.password) == WL_CONNECT_FAILED)
        Serial.println("Wi-Fi: connection could not start");
}

void startSearch()
{
    // The radio rejects scans while a connection attempt is pending.
    if (WiFi.status() != WL_CONNECTED) WiFi.disconnect();
    scanState = WifiScanState::Scanning;
    scanStarted = false;
    scanRequested = millis();
}

void connectToSavedResult()
{
    int best = -1;
    bool anyVisible = false;
    for (size_t i = 0; i < resultCount; ++i) {
        int index = findSaved(results[i].ssid);
        if (index < 0) continue;
        anyVisible = true;
        if (!triedSaved[index] && (best < 0 || index < best)) best = index;
    }
    if (best < 0 && anyVisible) {
        // Every visible saved network has failed once; start over instead of skipping a cycle.
        memset(triedSaved, 0, sizeof(triedSaved));
        for (size_t i = 0; i < resultCount; ++i) {
            int index = findSaved(results[i].ssid);
            if (index >= 0 && (best < 0 || index < best)) best = index;
        }
    }
    if (best >= 0) {
        triedSaved[best] = true;
        startAttempt(saved[best]);
    }
}

void collectResults(int count)
{
    resultCount = 0;
    foundCount = 0;
    for (int i = 0; i < count; ++i) {
        String ssid = WiFi.SSID(i);
        if (ssid.isEmpty()) continue;
        int rssi = WiFi.RSSI(i);
        size_t slot = 0;
        while (slot < resultCount && strcmp(results[slot].ssid, ssid.c_str()) != 0) ++slot;
        if (slot < resultCount) {
            if (rssi > results[slot].rssi) results[slot].rssi = rssi;
            continue;
        }
        ++foundCount;
        if (resultCount == wifiMaxResults) {
            // Never drop a saved network just because the list is full.
            if (findSaved(ssid.c_str()) < 0) continue;
            slot = wifiMaxResults - 1;
        } else ++resultCount;
        strlcpy(results[slot].ssid, ssid.c_str(), sizeof(results[slot].ssid));
        results[slot].rssi = rssi;
    }
    WiFi.scanDelete();
    scanState = WifiScanState::Done;
    Serial.printf("Wi-Fi: scan completed; %u networks\n", (unsigned)foundCount);
}

void updateScan(uint32_t now)
{
    int count;
    if (!scanStarted) {
        if (now - lastScanStart < 250) return;
        lastScanStart = now;
        // The library allows 20x the per-channel maximum; its 6 s default is too short while connected.
        count = WiFi.scanNetworks(true, false, false, 600);
        scanStarted = count == WIFI_SCAN_RUNNING;
        // The radio can reject a scan briefly after a disconnect, so retry.
        if (scanStarted || (count < 0 && now - scanRequested <= 5000)) return;
    } else {
        count = WiFi.scanComplete();
        if (count == WIFI_SCAN_RUNNING) return;
    }
    nextSearch = now + searchInterval;
    if (count < 0) {
        scanState = WifiScanState::Failed;
        Serial.println("Wi-Fi: scan failed");
        return;
    }
    collectResults(count);
    if (WiFi.status() != WL_CONNECTED) connectToSavedResult();
}
}

void WifiManagerInit(const char *preferencesNamespace)
{
    preferences = preferencesNamespace;
    enabled = true;
    scanState = WifiScanState::Idle;
    attempt = WifiAttempt::None;
    resultCount = foundCount = 0;
    memset(triedSaved, 0, sizeof(triedSaved));
    WiFi.persistent(false);
    // Reconnection is handled here so it keeps working after a network has been out of range.
    WiFi.setAutoReconnect(false);
    if (!loggingDisconnects) {
        loggingDisconnects = true;
        WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) {
            Serial.printf("Wi-Fi: disconnected, reason %u\n", (unsigned)info.wifi_sta_disconnected.reason);
        }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    }
    load();
    nextSearch = millis() + 500;
    if (enabled && !WiFi.mode(WIFI_STA)) Serial.println("Wi-Fi: failed to enable station mode");
}

void WifiManagerUpdate()
{
    if (!enabled) return;
    uint32_t now = millis();
    if (scanState == WifiScanState::Scanning) {
        updateScan(now);
        return;
    }
    wl_status_t status = WiFi.status();
    if (attempt == WifiAttempt::Connecting) {
        if (status == WL_CONNECTED && WiFi.SSID() == target.ssid) {
            attempt = WifiAttempt::Connected;
            memset(triedSaved, 0, sizeof(triedSaved));
            if (!WifiManagerRemember(target.ssid, target.password))
                Serial.println("Wi-Fi: connected, but could not save the network");
        } else if (now - attemptStarted > attemptTimeout) {
            attempt = WifiAttempt::Failed;
            WiFi.disconnect();
            nextSearch = now + 2000;
            Serial.println("Wi-Fi: connection attempt failed");
        } else if (status != WL_CONNECTED && status != WL_IDLE_STATUS && now - lastBegin >= 4000) {
            // A single handshake often fails on a weak signal, so retry within the time limit.
            lastBegin = now;
            WiFi.disconnect();
            WiFi.begin(target.ssid, target.password);
        }
    } else if (status == WL_CONNECTED) {
        nextSearch = now + 3000;
    } else if (savedCount > 0 && (int32_t)(now - nextSearch) >= 0) {
        startSearch();
    }
}

bool WifiManagerEnabled() { return enabled; }

void WifiManagerSetEnabled(bool value)
{
    enabled = value;
    Preferences prefs;
    if (!prefs.begin(preferences, false) || prefs.putBool("wifi_on", value) == 0)
        Serial.println("Wi-Fi: could not save the on/off setting");
    prefs.end();
    scanState = WifiScanState::Idle;
    attempt = WifiAttempt::None;
    resultCount = foundCount = 0;
    memset(triedSaved, 0, sizeof(triedSaved));
    if (value) {
        if (!WiFi.mode(WIFI_STA)) Serial.println("Wi-Fi: failed to enable station mode");
        nextSearch = millis() + 500;
    } else {
        WiFi.scanDelete();
        WiFi.disconnect(true);
    }
}

void WifiManagerRequestScan()
{
    if (!enabled || scanState == WifiScanState::Scanning) return;
    if (attempt == WifiAttempt::Connecting) attempt = WifiAttempt::None;
    memset(triedSaved, 0, sizeof(triedSaved));
    startSearch();
}

WifiScanState WifiManagerScanState() { return scanState; }
size_t WifiManagerResultCount() { return resultCount; }
size_t WifiManagerFoundCount() { return foundCount; }
const WifiNetwork &WifiManagerResult(size_t index) { return results[index]; }

void WifiManagerConnect(const char *ssid, const char *password)
{
    if (!enabled) return;
    SavedNetwork network = {};
    strlcpy(network.ssid, ssid, sizeof(network.ssid));
    int index = findSaved(network.ssid);
    if (password != nullptr) strlcpy(network.password, password, sizeof(network.password));
    else if (index >= 0) network = saved[index];
    if (scanState == WifiScanState::Scanning) {
        esp_wifi_scan_stop();
        WiFi.scanDelete();
        scanState = WifiScanState::Idle;
    }
    startAttempt(network);
}

WifiAttempt WifiManagerAttempt() { return attempt; }
bool WifiManagerIsSaved(const char *ssid) { return findSaved(ssid) >= 0; }

bool WifiManagerRemember(const char *ssid, const char *password)
{
    SavedNetwork network = {};
    strlcpy(network.ssid, ssid, sizeof(network.ssid));
    strlcpy(network.password, password, sizeof(network.password));
    int index = findSaved(network.ssid);
    if (index == 0 && strcmp(saved[0].password, network.password) == 0) return true;
    if (index < 0) {
        if (savedCount < wifiMaxSaved) ++savedCount;
        index = savedCount - 1;
    }
    memmove(saved + 1, saved, index * sizeof(SavedNetwork));
    saved[0] = network;
    return store();
}
