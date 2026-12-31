#pragma once

// How the T-Deck reaches the bridge on the home PC.
//  - Direct: on home Wi-Fi, the PC answers on its LAN address.
//  - Tunnel: anywhere else (phone hotspot, hotel Wi-Fi), a WireGuard tunnel to the
//    UniFi gateway at home, then the same LAN address through the tunnel.
enum class CortanaLinkMode { Offline, Direct, Tunnel };

// Blocking; call from the Cortana worker task, never from the UI thread.
// Returns true when the bridge's TCP port answers.
bool CortanaLinkEnsure();
CortanaLinkMode CortanaLinkCurrent();
const char *CortanaLinkLabel();
