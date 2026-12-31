#pragma once
#include <stddef.h>

// The worker task that records, talks to the home bridge and plays the reply.
// All calls here are safe from the LVGL/UI thread; nothing in them blocks.

enum class CortanaState { Idle, Listening, Connecting, Thinking, Speaking, Error };

void CortanaClientInit();             // starts the worker task once
bool CortanaClientBusy();

void CortanaClientStartListening();   // UI thread: mic must already be on
void CortanaClientStopListening();    // ends the recording and sends it
void CortanaClientAsk(const char *text);
void CortanaClientCancel();           // stops playback / drops the pending answer
void CortanaClientResetConversation();

struct CortanaSnapshot {
    CortanaState state;
    unsigned revision;      // changes whenever text below changes
    float level;            // mic level 0..1 while listening
    char status[64];
    char heard[256];        // what the bridge transcribed (or what was typed)
    char reply[1024];
};
void CortanaClientSnapshot(CortanaSnapshot &out);
