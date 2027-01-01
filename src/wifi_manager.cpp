#include "wifi_manager.h"
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>

namespace {
constexpr uint32_t quickRetry = 4000;
constexpr uint32_t slowRetry = 20000;
constexpr uint8_t quickRounds = 6;
constexpr uint32_t attemptTimeout = 20000;
// Waiting long for an address usually means a bad link, but some routers are slow: wait longer each time.
constexpr uint32_t addressTimeout = 10000;
constexpr uint32_t longestAddressTimeout = 40000;
// A busy router can take several seconds to answer; restarting sooner would never let it finish.
constexpr uint32_t joinTimeout = 10000;
constexpr uint8_t ownDisconnect = WIFI_REASON_ASSOC_LEAVE;

// Some boards are only heard by the router at lower power, and some routers only answer a client that
// asks for the older, simpler Wi-Fi features. Which one applies is not known in advance, so each failed
// try moves on to the next way, and the one that worked is used first from then on.
struct RadioWay {
    wifi_power_t power;
    bool simple;
    const char *name;
};
constexpr RadioWay ways[] = {
    {WIFI_POWER_19_5dBm, false, "normal"},
    {WIFI_POWER_8_5dBm, false, "low power"},
    {WIFI_POWER_19_5dBm, true, "simple"},
    {WIFI_POWER_11dBm, true, "simple, low power"},
};
// Below this, lower power only makes the router hear less.
constexpr int lowPowerSignal = -65;
constexpr int weakSignal = -75;
constexpr uint8_t wayCount = sizeof(ways) / sizeof(ways[0]);

struct SavedNetwork {
    char ssid[33];
    char password[65];
};

// Most recently connected first.
SavedNetwork saved[wifiMaxSaved];
size_t savedCount = 0;
bool stored = true;
bool triedSaved[wifiMaxSaved];
const char *preferences = "tdeck";

bool enabled = true;
WifiScanState scanState = WifiScanState::Idle;
bool scanStarted = false;
bool scanWaiting = false;
uint32_t scanRequested = 0;
uint32_t lastScanStart = 0;
WifiNetwork results[wifiMaxResults];
size_t resultCount = 0;
size_t foundCount = 0;

WifiAttempt attempt = WifiAttempt::None;
SavedNetwork target;
uint32_t attemptStarted = 0;
uint32_t lastBegin = 0;
bool manualAttempt = false;
bool restartPending = false;
uint32_t restartAt = 0;
uint8_t drops = 0;
uint8_t notFound = 0;
bool passwordRefused = false;
bool waitingForAddress = false;
uint32_t joinedAt = 0;
uint32_t addressWait = addressTimeout;
uint8_t way = 0;
uint8_t savedWay = 0;

// Written by the Wi-Fi library's task. WiFi.status() is not enough: after a router ends the session
// (reason 2) it keeps reporting "connected" for two minutes.
volatile bool joined = false;
volatile bool online = false;
volatile uint32_t dropCount = 0;
volatile uint8_t dropReason = 0;
volatile int signalStrength = 0;
uint32_t dropsSeen = 0;
bool listening = false;

bool wasOnline = false;
bool directFirst = true;
size_t blindIndex = 0;
uint8_t rounds = 0;
uint32_t nextTry = 0;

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
    bool written = prefs.putBytes("networks", saved, bytes) == bytes;
    prefs.end();
    return written;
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
    savedWay = prefs.isKey("wifi_way") ? prefs.getUChar("wifi_way") : 0;
    if (savedWay >= wayCount) savedWay = 0;
    way = savedWay;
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

void listen()
{
    if (listening) return;
    listening = true;
    WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t) { joined = true; }, ARDUINO_EVENT_WIFI_STA_CONNECTED);
    WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t) { joined = online = true; }, ARDUINO_EVENT_WIFI_STA_GOT_IP);
    WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t) { online = false; }, ARDUINO_EVENT_WIFI_STA_LOST_IP);
    WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) {
        joined = online = false;
        uint8_t reason = info.wifi_sta_disconnected.reason;
        if (reason == ownDisconnect) return;
        dropReason = reason;
        int heard = info.wifi_sta_disconnected.rssi;
        if (heard > -128 && heard < 0) signalStrength = heard;
        dropCount = dropCount + 1;
        Serial.printf("Wi-Fi: disconnected, reason %u, signal %d dBm\n", (unsigned)reason,
                      (int)info.wifi_sta_disconnected.rssi);
    }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
}

void leave()
{
    WiFi.disconnect();
    // Disconnecting is asynchronous; a stale "connected" state would look like success.
    for (int i = 0; i < 100 && online; ++i) delay(5);
    joined = online = false;
}

void beginTarget()
{
    leave();
    // While the library still believes it is connected it ignores a request for the same network,
    // so make it forget that network first.
    if (WiFi.status() == WL_CONNECTED) WiFi.disconnect(false, true);
    const RadioWay &radio = ways[way];
    Serial.printf("Wi-Fi: trying, radio %s\n", radio.name);
    bool ready = WiFi.setTxPower(radio.power);
    ready &= esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G |
                                   (radio.simple ? 0 : WIFI_PROTOCOL_11N)) == ESP_OK;
    ready &= esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20) == ESP_OK;
    if (!ready) Serial.println("Wi-Fi: a radio setting was refused");
    lastBegin = millis();
    restartPending = waitingForAddress = false;
    dropsSeen = dropCount;
    bool started;
    if (radio.simple) {
        // Without protected management frames the router and the T-Deck settle on WPA2 instead of WPA3.
        WiFi.begin(target.ssid, target.password, 0, nullptr, false);
        esp_wifi_disable_pmf_config(WIFI_IF_STA);
        started = esp_wifi_connect() == ESP_OK;
    } else started = WiFi.begin(target.ssid, target.password) != WL_CONNECT_FAILED;
    if (!started) Serial.println("Wi-Fi: connection could not start");
}

bool wayFits()
{
    return ways[way].power == WIFI_POWER_19_5dBm || signalStrength == 0 || signalStrength >= lowPowerSignal;
}

void nextWay()
{
    do way = (way + 1) % wayCount;
    while (!wayFits());
}

void rememberWay()
{
    if (way == savedWay) return;
    Preferences prefs;
    if (prefs.begin(preferences, false) && prefs.putUChar("wifi_way", way) == 1) savedWay = way;
    else Serial.println("Wi-Fi: could not save the radio setting");
    prefs.end();
}

void startAttempt(const SavedNetwork &network, bool manual)
{
    if (strcmp(target.ssid, network.ssid) != 0) signalStrength = 0;
    for (size_t i = 0; i < resultCount; ++i)
        if (strcmp(results[i].ssid, network.ssid) == 0) signalStrength = results[i].rssi;
    target = network;
    if (!wayFits()) nextWay();
    manualAttempt = manual;
    attempt = WifiAttempt::Connecting;
    drops = notFound = 0;
    passwordRefused = false;
    Serial.printf("Wi-Fi: connecting (%s)\n", manual ? "chosen by hand" : "automatic");
    beginTarget();
    attemptStarted = lastBegin;
}

uint32_t retryDelay() { return rounds < quickRounds ? quickRetry : slowRetry; }

void startSearch()
{
    // The radio rejects scans while a connection attempt is pending.
    if (!online) leave();
    scanState = WifiScanState::Scanning;
    scanStarted = scanWaiting = false;
    scanRequested = millis();
}

// For a network that hides its name or was missed by the scan.
void connectBlind()
{
    if (savedCount == 0) return;
    blindIndex %= savedCount;
    startAttempt(saved[blindIndex++], false);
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
        startAttempt(saved[best], false);
    } else connectBlind();
}

void collectResults(int count)
{
    resultCount = 0;
    foundCount = 0;
    for (int i = 0; i < count; ++i) {
        String ssid = WiFi.SSID(i);
        if (ssid.isEmpty()) continue;
        int rssi = WiFi.RSSI(i);
        int known = findSaved(ssid.c_str());
        if (known >= 0)
            Serial.printf("Wi-Fi: saved network %d: signal %d dBm, channel %d, security %d\n", known + 1, rssi,
                          (int)WiFi.channel(i), (int)WiFi.encryptionType(i));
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
    if (rounds < quickRounds) ++rounds;
    nextTry = now + retryDelay();
    if (count < 0) {
        scanState = WifiScanState::Failed;
        Serial.println("Wi-Fi: scan failed");
        if (!online) connectBlind();
        return;
    }
    collectResults(count);
    if (!online) connectToSavedResult();
}

void failAttempt(uint32_t now)
{
    attempt = WifiAttempt::Failed;
    leave();
    int index = findSaved(target.ssid);
    if (index >= 0) triedSaved[index] = true;
    nextTry = now + (directFirst ? 0 : retryDelay());
    directFirst = false;
    Serial.printf("Wi-Fi: connection attempt failed; Bluetooth %s\n", btStarted() ? "on" : "off");
    if (scanWaiting) startSearch();
}

void updateAttempt(uint32_t now)
{
    if (online && WiFi.SSID() == target.ssid) {
        attempt = WifiAttempt::Connected;
        memset(triedSaved, 0, sizeof(triedSaved));
        if (!WifiManagerRemember(target.ssid, target.password))
            Serial.println("Wi-Fi: connected, but could not save the network");
        rememberWay();
        addressWait = addressTimeout;
        Serial.printf("Wi-Fi: connected after %u ms, radio %s, signal %d dBm\n", (unsigned)(now - attemptStarted),
                      ways[way].name, (int)WiFi.RSSI());
        if (scanWaiting) startSearch();
        return;
    }
    if (dropCount != dropsSeen) {
        dropsSeen = dropCount;
        ++drops;
        uint8_t reason = dropReason;
        if (reason == WIFI_REASON_NO_AP_FOUND) ++notFound;
        else nextWay();
        if (reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || reason == WIFI_REASON_AUTH_FAIL ||
            reason == WIFI_REASON_HANDSHAKE_TIMEOUT) passwordRefused = true;
        // A single handshake often fails on a weak signal, so try again within the time limit.
        restartPending = true;
        restartAt = now + 1000;
    }
    uint32_t elapsed = now - attemptStarted;
    if (!joined) waitingForAddress = false;
    else if (!waitingForAddress) {
        waitingForAddress = true;
        joinedAt = now;
    } else if (now - joinedAt >= addressWait) {
        Serial.println("Wi-Fi: joined, but got no address");
        addressWait = min(addressWait * 2, longestAddressTimeout);
        nextWay();
        beginTarget();
        return;
    }
    bool giveUp = !joined && elapsed > attemptTimeout;
    // By itself it moves on to the other saved networks sooner than when one was chosen by hand.
    if (!manualAttempt && (notFound >= 2 || drops >= 4)) giveUp = true;
    if (scanWaiting && !joined && elapsed > 8000) giveUp = true;
    if (giveUp) failAttempt(now);
    else if (!joined && restartPending && (int32_t)(now - restartAt) >= 0) beginTarget();
    else if (!joined && now - lastBegin >= joinTimeout) {
        nextWay();
        beginTarget();
    }
}

void resetState()
{
    scanState = WifiScanState::Idle;
    scanWaiting = false;
    attempt = WifiAttempt::None;
    resultCount = foundCount = 0;
    memset(triedSaved, 0, sizeof(triedSaved));
    joined = online = wasOnline = false;
    directFirst = true;
    blindIndex = 0;
    rounds = 0;
    nextTry = millis() + 200;
}
}

void WifiManagerInit(const char *preferencesNamespace)
{
    preferences = preferencesNamespace;
    enabled = true;
    WiFi.persistent(false);
    // Reconnection is handled here so it keeps working after a network has been out of range.
    WiFi.setAutoReconnect(false);
    // Several access points can share a name; the default takes the first one it hears, not the strongest.
    WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
    WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
    listen();
    load();
    Serial.printf("Wi-Fi: %u saved networks\n", (unsigned)savedCount);
    resetState();
    if (enabled && !WiFi.mode(WIFI_STA)) Serial.println("Wi-Fi: failed to enable station mode");
}

void WifiManagerUpdate()
{
    if (!enabled) return;
    uint32_t now = millis();
    if (scanState == WifiScanState::Scanning && !scanWaiting) {
        updateScan(now);
    } else if (attempt == WifiAttempt::Connecting) {
        updateAttempt(now);
    } else if (online) {
        wasOnline = true;
    } else if (wasOnline) {
        // Dropped: go straight back to the same network, without searching first.
        wasOnline = false;
        attempt = WifiAttempt::None;
        directFirst = true;
        rounds = 0;
        nextTry = now + 200;
    } else if (savedCount > 0 && (int32_t)(now - nextTry) >= 0) {
        if (directFirst) startAttempt(saved[0], false);
        else startSearch();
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
    resetState();
    if (value) {
        if (!WiFi.mode(WIFI_STA)) Serial.println("Wi-Fi: failed to enable station mode");
    } else {
        WiFi.scanDelete();
        WiFi.disconnect(true);
    }
}

void WifiManagerRequestScan()
{
    if (!enabled || scanState == WifiScanState::Scanning) return;
    memset(triedSaved, 0, sizeof(triedSaved));
    if (attempt == WifiAttempt::Connecting && !manualAttempt) {
        // Opening Settings must not interrupt a connection that is already on its way.
        scanState = WifiScanState::Scanning;
        scanWaiting = true;
        return;
    }
    if (attempt == WifiAttempt::Connecting) attempt = WifiAttempt::None;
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
        scanWaiting = false;
    }
    directFirst = false;
    startAttempt(network, true);
}

WifiAttempt WifiManagerAttempt() { return attempt; }
const char *WifiManagerNetwork()
{
    return attempt == WifiAttempt::Connecting || attempt == WifiAttempt::Connected ? target.ssid : "";
}

WifiFailure WifiManagerFailure()
{
    // A weak link also breaks the password exchange, so it comes before blaming the password.
    if (signalStrength != 0 && signalStrength < weakSignal) return WifiFailure::WeakSignal;
    if (passwordRefused) return WifiFailure::Password;
    return drops > 0 && notFound == drops ? WifiFailure::NotFound : WifiFailure::NoAnswer;
}

int WifiManagerSignal() { return online ? WiFi.RSSI() : signalStrength; }

bool WifiManagerStored() { return stored; }
bool WifiManagerIsSaved(const char *ssid) { return findSaved(ssid) >= 0; }

bool WifiManagerRemember(const char *ssid, const char *password)
{
    SavedNetwork network = {};
    strlcpy(network.ssid, ssid, sizeof(network.ssid));
    strlcpy(network.password, password, sizeof(network.password));
    int index = findSaved(network.ssid);
    if (index == 0 && strcmp(saved[0].password, network.password) == 0 && stored) return true;
    if (index < 0) {
        if (savedCount < wifiMaxSaved) ++savedCount;
        index = savedCount - 1;
    }
    memmove(saved + 1, saved, index * sizeof(SavedNetwork));
    saved[0] = network;
    stored = store();
    return stored;
}
