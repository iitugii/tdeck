#pragma once
#include <stddef.h>
#include <stdint.h>

// "Cortana" wake-word model by TaterTotterson (MIT license, see LICENSES.md).
// https://github.com/TaterTotterson/Tater-Wake-Words, microWakeWordsV1/cortana.tflite
extern const uint8_t cortanaModel[];
extern const size_t cortanaModelBytes;

// From the model's cortana.json. A higher cutoff means fewer false triggers and more misses.
constexpr float cortanaModelCutoff = 0.97f;
constexpr int cortanaModelWindow = 5;
