#pragma once
#include <stddef.h>
#include <stdint.h>

// On-device wake word: listens for "Cortana" in 16 kHz, 16-bit mono audio.
// The audio frontend and model match microWakeWord, so any microWakeWord v2 model can be swapped in.
// Not thread-safe: use it from one task.

bool CortanaWakeInit();    // allocates about 80 KB of PSRAM the first time; false if it can't run
void CortanaWakeReset();   // forgets recent audio. The next second is only used to warm up.

// Feeds audio of any length. Returns true once when the wake word has just been said.
bool CortanaWakeFeed(const int16_t *samples, size_t count);
float CortanaWakeScore();  // how sure it is right now, 0..1
