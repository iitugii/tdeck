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

// True when the PC's address belongs to the network the T-Deck is on. The tunnel is no use then: traffic for that
// address never enters it.
bool onPcNetwork()
{
    IPAddress pc;
    if (!pc.fromString(CORTANA_BRIDGE_HOST)) return false;
    uint32_t mask = WiFi.subnetMask();
    return ((uint32_t)pc & mask) == ((uint32_t)WiFi.localIP() & mask);
}

// On the same network. A lost first packet is only sent again after 3 seconds, so several short tries find the PC
// sooner than one long one. Away from home this delays the tunnel, so it gets fewer tries then.
bool answersDirectly()
{
    const int tries = CORTANA_WG_ENABLED && !onPcNetwork() ? 2 : 5;
    for (int i = 0; i < tries; i++) {
        if (bridgeAnswers(900)) {
            if (i > 0) Serial.printf("Cortana: the PC answered on try %d\n", i + 1);
            return true;
        }
    }
    Serial.printf("Cortana: no answer from %s:%d. The T-Deck is %s, signal %d dBm\n", CORTANA_BRIDGE_HOST,
                  CORTANA_BRIDGE_PORT, WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
    return false;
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
    if (onPcNetwork()) tunnelDown();           // back home
    if (wg.is_initialized()) {
        if (bridgeAnswers(3000)) { mode = CortanaLinkMode::Tunnel; return true; }
        // Network changed under us (e.g. back on home Wi-Fi): drop the tunnel and retry.
        tunnelDown();
    }
#endif

    if (answersDirectly()) { mode = CortanaLinkMode::Direct; return true; }

#if CORTANA_WG_ENABLED
    if (onPcNetwork()) {
        mode = CortanaLinkMode::Offline;
        return false;
    }
    if (!clockIsSet()) {
        Serial.println("Cortana: clock not set yet, can't start tunnel");
        mode = CortanaLinkMode::Offline;
        return false;
    }
    IPAddress local;
    local.fromString(CORTANA_WG_LOCAL_IP);
    Serial.println("Cortana: starting WireGuard tunnel");
    if (wg.begin(local, CORTANA_WG_PRIVATE_KEY, CORTANA_WG_ENDPOINT, CORTANA_WG_PEER_PUBLIC_KEY, CORTANA_WG_PORT)) {
        // First handshake usually completes within a second or two. Until then every try fails at once
        // ("Host is unreachable"), so this goes by time and not by the number of tries.
        uint32_t started = millis();
        while (millis() - started < 15000) {
            if (bridgeAnswers(1500)) {
                Serial.printf("Cortana: tunnel up after %u ms\n", (unsigned)(millis() - started));
                mode = CortanaLinkMode::Tunnel;
                return true;
            }
            delay(250);
        }
        Serial.println("Cortana: no answer through the tunnel");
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
