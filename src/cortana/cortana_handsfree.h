#pragma once

// Hands-free mode: say "Cortana" on any screen. Off by default; the switch is on the Cortana screen
// and is remembered. All calls are for the UI thread.

void CortanaHandsFreeInit();   // call once, after LVGL and Wire are ready
bool CortanaHandsFreeOn();
bool CortanaHandsFreeSet(bool on);   // false if the mic wouldn't start
