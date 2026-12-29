#pragma once
#include <stddef.h>
#include <stdint.h>

struct WifiNetwork {
    char ssid[33];
    int rssi;
};

enum class WifiScanState { Idle, Scanning, Done, Failed };
enum class WifiAttempt { None, Connecting, Connected, Failed };

constexpr size_t wifiMaxSaved = 10;
constexpr size_t wifiMaxResults = 24;

void WifiManagerInit(const char *preferencesNamespace = "tdeck");
void WifiManagerUpdate();
bool WifiManagerEnabled();
void WifiManagerSetEnabled(bool enabled);

void WifiManagerRequestScan();
WifiScanState WifiManagerScanState();
size_t WifiManagerResultCount();
size_t WifiManagerFoundCount();
const WifiNetwork &WifiManagerResult(size_t index);

// A null password uses the saved one.
void WifiManagerConnect(const char *ssid, const char *password);
WifiAttempt WifiManagerAttempt();
bool WifiManagerIsSaved(const char *ssid);
bool WifiManagerRemember(const char *ssid, const char *password);
