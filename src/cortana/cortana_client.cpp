#include "cortana_client.h"
#include "cortana_audio.h"
#include "cortana_link.h"
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <math.h>
#if __has_include("cortana_secrets.h")
#include "cortana_secrets.h"
#else
#include "cortana_secrets.example.h"
#endif

namespace {
enum class Cmd : uint8_t { Listen, Ask, Reset };
struct Command { Cmd cmd; char text[256]; };

QueueHandle_t queue = nullptr;
SemaphoreHandle_t lock = nullptr;
volatile bool stopListening = false;
volatile bool cancelled = false;
volatile bool busy = false;
CortanaSnapshot shared = {};

int16_t *recordBuf = nullptr;
constexpr size_t recordMaxSamples = (size_t)cortanaSampleRate * CORTANA_MAX_RECORD_SECONDS;

String deviceId;

void setState(CortanaState state, const char *status)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    shared.state = state;
    if (status) strlcpy(shared.status, status, sizeof(shared.status));
    shared.revision++;
    xSemaphoreGive(lock);
}

void setText(const char *heard, const char *reply)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    if (heard) strlcpy(shared.heard, heard, sizeof(shared.heard));
    if (reply) strlcpy(shared.reply, reply, sizeof(shared.reply));
    shared.revision++;
    xSemaphoreGive(lock);
}

void setLevel(float level)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    shared.level = level;
    xSemaphoreGive(lock);
}

String url(const char *path)
{
    return String("http://") + CORTANA_BRIDGE_HOST + ":" + CORTANA_BRIDGE_PORT + path;
}

void addHeaders(HTTPClient &http)
{
    http.addHeader("Authorization", String("Bearer ") + CORTANA_TOKEN);
    http.addHeader("X-Cortana-Device", deviceId);
}

bool connectHome()
{
    setState(CortanaState::Connecting, "Reaching home...");
    if (CortanaLinkEnsure()) return true;
    setState(CortanaState::Error, WiFi.status() == WL_CONNECTED ? "Can't reach home PC" : "No Wi-Fi");
    return false;
}

// Streams raw 16 kHz mono PCM from the bridge straight to the speaker.
void playReply(const String &audioPath)
{
    if (audioPath.isEmpty() || cancelled) return;
    HTTPClient http;
    http.setTimeout(30000);
    if (!http.begin(url(audioPath.c_str()))) return;
    addHeaders(http);
    int code = http.GET();
    if (code != 200) {
        Serial.printf("Cortana: audio GET %d\n", code);
        http.end();
        return;
    }
    if (!CortanaSpeakerStart()) { http.end(); return; }
    setState(CortanaState::Speaking, "Speaking");

    WiFiClient *stream = http.getStreamPtr();
    int remaining = http.getSize();            // bridge sends Content-Length
    static uint8_t buf[2048];
    size_t carry = 0;                          // keeps sample alignment across reads
    uint32_t lastData = millis();
    while (!cancelled && (remaining > 0 || remaining == -1) && http.connected()) {
        size_t avail = stream->available();
        if (avail == 0) {
            if (millis() - lastData > 5000) break;
            delay(2);
            continue;
        }
        size_t want = sizeof(buf) - carry;
        if (avail < want) want = avail;
        if (remaining > 0 && (int)want > remaining) want = remaining;
        int got = stream->readBytes(buf + carry, want);
        if (got <= 0) continue;
        lastData = millis();
        if (remaining > 0) remaining -= got;
        size_t total = carry + got;
        size_t samples = total / 2;
        CortanaSpeakerWrite(reinterpret_cast<int16_t *>(buf), samples);
        carry = total & 1;
        if (carry) buf[0] = buf[total - 1];
    }
    if (cancelled) CortanaSpeakerStop();
    else CortanaSpeakerFinish();
    http.end();
}

void handleAnswer(HTTPClient &http, int code, const char *typedQuestion)
{
    if (code != 200) {
        char msg[64];
        snprintf(msg, sizeof(msg), code == 401 ? "Bridge rejected the token" : "Bridge error %d", code);
        setState(CortanaState::Error, msg);
        http.end();
        return;
    }
    String body = http.getString();
    http.end();

    DynamicJsonDocument doc(8192);
    if (deserializeJson(doc, body)) {
        setState(CortanaState::Error, "Bad reply from bridge");
        return;
    }
    const char *heard = typedQuestion ? typedQuestion : (doc["transcript"] | "");
    const char *reply = doc["reply"] | "";
    String audio = doc["audio"] | "";
    setText(heard, reply);
    if (cancelled) { setState(CortanaState::Idle, "Ready"); return; }
    if (strlen(heard) == 0 && strlen(reply) == 0) {
        setState(CortanaState::Idle, "Didn't catch that");
        return;
    }
    playReply(audio);
    setState(CortanaState::Idle, "Ready");
}

void doListen()
{
    if (recordBuf == nullptr) recordBuf = (int16_t *)ps_malloc(recordMaxSamples * sizeof(int16_t));
    if (recordBuf == nullptr || !CortanaMicActive()) {
        setState(CortanaState::Error, "Mic not ready");
        return;
    }
    setState(CortanaState::Listening, "Listening...");
    CortanaSpeakerBeep(880, 60);

    // Drop ~100 ms of stale samples left in the DMA buffers.
    static int16_t scratch[512];
    for (int i = 0; i < 4; i++) CortanaMicRead(scratch, 512, 50);

    size_t count = 0;
    bool heardSpeech = false;
    uint32_t started = millis();
    uint32_t quietSince = started;
    while (!stopListening && count < recordMaxSamples) {
        size_t n = CortanaMicRead(recordBuf + count, min((size_t)512, recordMaxSamples - count), 100);
        if (n == 0) {
            if (!CortanaMicActive()) break;    // the screen was closed
            continue;
        }
        double sum = 0;
        for (size_t i = 0; i < n; i++) sum += (double)recordBuf[count + i] * recordBuf[count + i];
        float rms = sqrtf(sum / n) / 32768.0f;
        setLevel(min(1.0f, rms * 8));
        count += n;
        // Auto-stop after 1.5 s of quiet once speech was heard (handy for the keyboard toggle).
        if (rms > 0.02f) { heardSpeech = true; quietSince = millis(); }
        else if (heardSpeech && millis() - quietSince > 1500) break;
    }
    setLevel(0);
    // Should be close to 16 samples per ms; about 32 would mean the mic channels are wrong.
    Serial.printf("Cortana: recorded %u samples in %u ms\n", (unsigned)count, (unsigned)(millis() - started));
    if (cancelled) { setState(CortanaState::Idle, "Ready"); return; }
    CortanaSpeakerBeep(660, 60);
    if (count < cortanaSampleRate / 4) {
        setState(CortanaState::Idle, "Too short, hold to talk");
        return;
    }

    if (!connectHome()) return;
    setState(CortanaState::Thinking, "Thinking...");
    HTTPClient http;
    http.setTimeout(65000);                    // max for HTTPClient (uint16_t ms); STT + LLM can take a while
    if (!http.begin(url("/v1/cortana/talk"))) { setState(CortanaState::Error, "HTTP setup failed"); return; }
    addHeaders(http);
    http.addHeader("Content-Type", "audio/l16; rate=16000; channels=1");
    int code = http.POST(reinterpret_cast<uint8_t *>(recordBuf), count * sizeof(int16_t));
    handleAnswer(http, code, nullptr);
}

void doAsk(const char *text)
{
    setText(text, "");
    if (!connectHome()) return;
    setState(CortanaState::Thinking, "Thinking...");
    HTTPClient http;
    http.setTimeout(65000);
    if (!http.begin(url("/v1/cortana/ask"))) { setState(CortanaState::Error, "HTTP setup failed"); return; }
    addHeaders(http);
    http.addHeader("Content-Type", "application/json");
    DynamicJsonDocument req(1024);
    req["text"] = text;
    req["speak"] = true;
    String body;
    serializeJson(req, body);
    int code = http.POST(body);
    handleAnswer(http, code, text);
}

void doReset()
{
    setText("", "");
    if (!connectHome()) return;
    HTTPClient http;
    if (http.begin(url("/v1/cortana/reset"))) {
        addHeaders(http);
        http.POST("");
        http.end();
    }
    setState(CortanaState::Idle, "New conversation");
}

void worker(void *)
{
    Command c;
    while (true) {
        if (xQueueReceive(queue, &c, portMAX_DELAY) != pdTRUE) continue;
        busy = true;
        cancelled = false;
        switch (c.cmd) {
            case Cmd::Listen: doListen(); break;
            case Cmd::Ask: doAsk(c.text); break;
            case Cmd::Reset: doReset(); break;
        }
        busy = false;
    }
}

void post(Cmd cmd, const char *text)
{
    if (queue == nullptr || busy) return;
    Command c = {};
    c.cmd = cmd;
    if (text) strlcpy(c.text, text, sizeof(c.text));
    xQueueSend(queue, &c, 0);
}
}

void CortanaClientInit()
{
    if (queue != nullptr) return;
    lock = xSemaphoreCreateMutex();
    queue = xQueueCreate(2, sizeof(Command));
    uint8_t mac[6];
    WiFi.macAddress(mac);
    char id[24];
    snprintf(id, sizeof(id), "tdeck-%02x%02x%02x", mac[3], mac[4], mac[5]);
    deviceId = id;
    strlcpy(shared.status, "Ready", sizeof(shared.status));
    // Core 0, away from the LVGL loop on core 1. Network + JSON need a roomy stack.
    xTaskCreatePinnedToCore(worker, "cortana", 12288, nullptr, 3, nullptr, 0);
}

bool CortanaClientBusy() { return busy; }

void CortanaClientStartListening()
{
    stopListening = false;
    post(Cmd::Listen, nullptr);
}

void CortanaClientStopListening() { stopListening = true; }

void CortanaClientAsk(const char *text)
{
    if (text && *text) post(Cmd::Ask, text);
}

void CortanaClientCancel()
{
    cancelled = true;
    stopListening = true;
}

void CortanaClientResetConversation() { post(Cmd::Reset, nullptr); }

void CortanaClientSnapshot(CortanaSnapshot &out)
{
    if (lock == nullptr) { out = shared; return; }
    xSemaphoreTake(lock, portMAX_DELAY);
    out = shared;
    xSemaphoreGive(lock);
}
