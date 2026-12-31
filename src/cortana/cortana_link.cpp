#include "cortana_link.h"
#include <Arduino.h>
#include <WiFi.h>
#include <time.h>
#if __has_include("cortana_secrets.h")
#include "cortana_secrets.h"
#else
#include "cortana_secrets.example.h"
#endif
#if CORTANA_WG_ENABLED
#include <WireGuard-ESP32.h>
#endif

namespace {
CortanaLinkMode mode = CortanaLinkMode::Offline;
#if CORTANA_WG_ENABLED
WireGuard wg;
#endif

bool bridgeAnswers(uint32_t timeoutMs)
{
    WiFiClient probe;
    bool ok = probe.connect(CORTANA_BRIDGE_HOST, CORTANA_BRIDGE_PORT, timeoutMs);
    probe.stop();
    return ok;
}

#if CORTANA_WG_ENABLED
bool clockIsSet()
{
    // WireGuard handshakes carry a timestamp, so the clock must be right first.
    // clock_service.cpp already runs SNTP; just wait for it.
    for (int i = 0; i < 50; i++) {
        if (time(nullptr) > 1700000000) return true;
        delay(100);
    }
    return false;
}

void tunnelDown()
{
    if (wg.is_initialized()) {
        wg.end();
        Serial.println("Cortana: tunnel down");
    }
}
#endif
}

bool CortanaLinkEnsure()
{
    if (WiFi.status() != WL_CONNECTED) {
#if CORTANA_WG_ENABLED
        tunnelDown();
#endif
        mode = CortanaLinkMode::Offline;
        return false;
    }

#if CORTANA_WG_ENABLED
    if (wg.is_initialized()) {
        if (bridgeAnswers(3000)) { mode = CortanaLinkMode::Tunnel; return true; }
        // Network changed under us (e.g. back on home Wi-Fi): drop the tunnel and retry.
        tunnelDown();
    }
#endif

    if (bridgeAnswers(600)) { mode = CortanaLinkMode::Direct; return true; }

#if CORTANA_WG_ENABLED
    if (!clockIsSet()) {
        Serial.println("Cortana: clock not set yet, can't start tunnel");
        mode = CortanaLinkMode::Offline;
        return false;
    }
    IPAddress local;
    local.fromString(CORTANA_WG_LOCAL_IP);
    Serial.println("Cortana: starting WireGuard tunnel");
    if (wg.begin(local, CORTANA_WG_PRIVATE_KEY, CORTANA_WG_ENDPOINT, CORTANA_WG_PEER_PUBLIC_KEY, CORTANA_WG_PORT)) {
        // First handshake usually completes within a second or two.
        for (int i = 0; i < 6; i++) {
            if (bridgeAnswers(1500)) { mode = CortanaLinkMode::Tunnel; return true; }
        }
        tunnelDown();
    }
#endif
    mode = CortanaLinkMode::Offline;
    return false;
}

CortanaLinkMode CortanaLinkCurrent() { return mode; }

const char *CortanaLinkLabel()
{
    switch (mode) {
        case CortanaLinkMode::Direct: return "Home Wi-Fi";
        case CortanaLinkMode::Tunnel: return "Tunnel";
        default: return "Offline";
    }
}
