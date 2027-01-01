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
constexpr int wifiWeakSignal = -75;     // dBm; below this connections often fail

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
// The network being joined or in use; empty when there is none.
const char *WifiManagerNetwork();
enum class WifiFailure { NoAnswer, NotFound, Password, WeakSignal };
// Why the last attempt failed.
WifiFailure WifiManagerFailure();
// The last known strength of that network in dBm, or 0 when it has not been heard.
int WifiManagerSignal();
// False when the current network could not be written to flash and would be forgotten on restart.
bool WifiManagerStored();
bool WifiManagerIsSaved(const char *ssid);
bool WifiManagerRemember(const char *ssid, const char *password);
