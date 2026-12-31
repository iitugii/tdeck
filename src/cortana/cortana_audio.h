#pragma once
#include <stddef.h>
#include <stdint.h>

// T-Deck Plus audio, per LilyGO's utilities.h:
//   Mic: ES7210 ADC on I2C 0x40 (SDA 18 / SCL 8), I2S1: MCLK 48, SCK 47, LRCK 21, DIN 14
//   Speaker: I2S amp on I2S0: BCK 7, WS 5, DOUT 6 (powered by GPIO10, which main.cpp sets HIGH)
// LilyGO: while the microphone is enabled, the trackball's centre button (GPIO0) can't be used.
// So the mic is only switched on while the Cortana screen is open.

constexpr uint32_t cortanaSampleRate = 16000;  // 16 kHz, 16-bit, mono, both directions

// Call from the UI thread (it uses Wire, which the keyboard also uses from the UI thread).
bool CortanaMicStart();
void CortanaMicStop();   // waits for a read in progress (normally under 50 ms) before removing the driver
bool CortanaMicActive();

// Reads up to maxSamples mono samples; returns how many were read. Safe from any task.
size_t CortanaMicRead(int16_t *dest, size_t maxSamples, uint32_t timeoutMs);

bool CortanaSpeakerStart();
void CortanaSpeakerWrite(const int16_t *samples, size_t count);
void CortanaSpeakerFinish();   // waits until everything written has been heard
void CortanaSpeakerStop();     // cuts the sound off now
void CortanaSpeakerBeep(uint16_t freqHz, uint16_t ms);
