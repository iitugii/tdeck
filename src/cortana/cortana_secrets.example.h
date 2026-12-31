#pragma once
// Copy this file to cortana_secrets.h (same folder) and fill it in.
// cortana_secrets.h is in .gitignore, so your keys never reach GitHub.

// ---- Home bridge (the cortana_bridge.py service on your PC) ----
// The PC's LAN address. Give the PC a fixed DHCP reservation in UniFi so this never changes.
#define CORTANA_BRIDGE_HOST "192.168.1.50"
#define CORTANA_BRIDGE_PORT 8765
// Same value as CORTANA_TOKEN in the bridge's .env file. Make it long and random.
#define CORTANA_TOKEN "change-me-to-a-long-random-string"

// ---- WireGuard tunnel home (used only when the bridge is not reachable directly) ----
// Values come from the WireGuard client config that your UniFi gateway gives you.
#define CORTANA_WG_ENABLED 1
#define CORTANA_WG_LOCAL_IP "192.168.3.2"          // [Interface] Address, without the /32
#define CORTANA_WG_PRIVATE_KEY "base64-private-key" // [Interface] PrivateKey
#define CORTANA_WG_PEER_PUBLIC_KEY "base64-public"  // [Peer] PublicKey
#define CORTANA_WG_ENDPOINT "home.example.com"      // [Peer] Endpoint host (public IP or DDNS name)
#define CORTANA_WG_PORT 51820                       // [Peer] Endpoint port
// Note: the WireGuard-ESP32 library has no preshared-key support, so create the
// UniFi client without a preshared key.

// ---- Audio ----
#define CORTANA_MAX_RECORD_SECONDS 20
#define CORTANA_SPEAKER_VOLUME 70   // 0-100, software scaling
#define CORTANA_MIC_GAIN_SHIFT 0    // extra digital gain: 0 = none, 1 = x2, 2 = x4
