#include "cortana_client.h"
#include "cortana_audio.h"
#include "cortana_link.h"
#include "../todo_service.h"
#include "../weather_service.h"
#include "../wifi_manager.h"
#include <cortana_wake.h>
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
enum class Cmd : uint8_t { Listen, Ask, Reset, HandsFreeChanged, Announce };
enum class Answer { Done, NotCortana, OnlyCortana };   // the last two only after the wake word
struct Command { Cmd cmd; char text[256]; };

QueueHandle_t queue = nullptr;
SemaphoreHandle_t lock = nullptr;
volatile bool stopListening = false;
volatile bool cancelled = false;
volatile bool busy = false;
volatile bool announcing = false;
volatile bool handsFree = false;
CortanaSnapshot shared = {};

int16_t *recordBuf = nullptr;
constexpr size_t recordMaxSamples = (size_t)cortanaSampleRate * CORTANA_MAX_RECORD_SECONDS;

// Hands-free listening. The last 1.5 s of audio is kept, so "Cortana, lights off" can be said in one go.
constexpr size_t chunkSamples = cortanaSampleRate / 50;              // 20 ms
constexpr size_t preRollSamples = cortanaSampleRate * 3 / 2;
constexpr size_t wakeMaxSamples = cortanaSampleRate * 12;
int16_t *preRoll = nullptr;
size_t preRollPos = 0;
size_t preRollFilled = 0;
float roomLevel = 0.01f;                                             // background noise, 0..1

String deviceId;

void setState(CortanaState state, const char *status)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    shared.state = state;
    if (status) strlcpy(shared.status, status, sizeof(shared.status));
    shared.revision++;
    xSemaphoreGive(lock);
}

const char *idleStatus() { return handsFree ? "Say \"Cortana\"" : "Ready"; }

void startConversation(bool wake)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    shared.conversation++;
    shared.wake = wake;
    xSemaphoreGive(lock);
}

void setText(const char *heard, const char *reply)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    shared.textConversation = shared.conversation;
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

// The dashboard's forecast, so she can answer "Do I need an umbrella?"
void addWeather(HTTPClient &http)
{
    char weather[weatherJsonSize];
    WeatherServiceJson(weather, sizeof(weather));
    if (weather[0]) http.addHeader("X-Cortana-Weather", weather);
}

// What the dashboard knows that helps her answer. With the to-do list she can also change it.
void addContext(HTTPClient &http)
{
    addWeather(http);
    http.addHeader("X-Cortana-Todo", TodoJson());
}

// Carries out what she understood, such as {"do":"add","text":"Call the shop","at":"2026-12-31T17:00"}.
void applyTodo(JsonArrayConst actions)
{
    for (JsonObjectConst action : actions) {
        const char *what = action["do"] | "";
        uint16_t id = action["id"] | 0;
        time_t at = TodoParseTime(action["at"] | "");
        bool ok = true;
        if (strcmp(what, "add") == 0) ok = TodoAdd(action["text"] | "", at);
        else if (strcmp(what, "done") == 0) ok = TodoSetDone(id, true);
        else if (strcmp(what, "remove") == 0) ok = TodoRemove(id);
        else if (strcmp(what, "snooze") == 0) ok = TodoSnooze(id, at);
        else if (strcmp(what, "clear_done") == 0) TodoClearDone();
        else if (strcmp(what, "clear") == 0) TodoClear();
        else ok = false;
        if (!ok) Serial.printf("Cortana: to-do action \"%s\" failed\n", what);
    }
}

bool connectHome()
{
    setState(CortanaState::Connecting, "Reaching home...");
    if (CortanaLinkEnsure()) return true;
    setState(CortanaState::Error, WiFi.status() == WL_CONNECTED ? "No answer from " CORTANA_BRIDGE_HOST : "No Wi-Fi");
    return false;
}

// The signal in dBm if it is weak enough to explain a failure, otherwise 0. `before` is from before the failure,
// because there is nothing to measure once the Wi-Fi has dropped.
int weakSignal(int before)
{
    int now = WifiManagerSignal();
    int signal = now != 0 ? now : before;
    return signal < wifiWeakSignal ? signal : 0;
}

void setLinkError(int signal, const char *otherwise)
{
    char msg[64];
    if (signal) snprintf(msg, sizeof(msg), "Weak Wi-Fi (%d dBm)", signal);
    setState(CortanaState::Error, signal ? msg : otherwise);
}

// The Wi-Fi manager reconnects by itself; this only waits for it.
bool waitForWifi()
{
    constexpr uint32_t longestWait = 15000;
    uint32_t started = millis();
    while (WiFi.status() != WL_CONNECTED) {
        if (cancelled || !WifiManagerEnabled() || millis() - started > longestWait) return false;
        delay(100);
    }
    return true;
}

// The request didn't get to the PC in full, so sending it again can't make her answer twice.
bool notSent(int code)
{
    return code == HTTPC_ERROR_CONNECTION_REFUSED || code == HTTPC_ERROR_SEND_HEADER_FAILED ||
           code == HTTPC_ERROR_SEND_PAYLOAD_FAILED;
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

Answer handleAnswer(HTTPClient &http, int code, const char *typedQuestion, int signal)
{
    if (code < 0) {                            // no answer at all; the codes are HTTPC_ERROR_... in HTTPClient.h
        http.end();
        setLinkError(signal, code == HTTPC_ERROR_READ_TIMEOUT ? "Home PC took too long" : "Lost connection to home PC");
        return Answer::Done;
    }
    if (code != 200) {
        char msg[64];
        snprintf(msg, sizeof(msg), code == 401 ? "Bridge rejected the token" : "Bridge error %d", code);
        setState(CortanaState::Error, msg);
        http.end();
        return Answer::Done;
    }
    String body = http.getString();
    http.end();

    DynamicJsonDocument doc(8192);
    if (deserializeJson(doc, body)) {
        setState(CortanaState::Error, "Bad reply from bridge");
        return Answer::Done;
    }
    if (!(doc["wake"] | true)) return Answer::NotCortana;
    if (doc["only_wake"] | false) return Answer::OnlyCortana;
    const char *heard = typedQuestion ? typedQuestion : (doc["transcript"] | "");
    const char *reply = doc["reply"] | "";
    String audio = doc["audio"] | "";
    setText(heard, reply);
    if (cancelled) { setState(CortanaState::Idle, idleStatus()); return Answer::Done; }
    applyTodo(doc["todo"].as<JsonArrayConst>());
    if (strlen(heard) == 0 && strlen(reply) == 0) {
        setState(CortanaState::Idle, "Didn't catch that");
        return Answer::Done;
    }
    playReply(audio);
    setState(CortanaState::Idle, idleStatus());
    return Answer::Done;
}

// Sends a question and handles the answer. If the connection breaks before all of it was sent, it waits for the
// Wi-Fi and sends the same data again.
Answer sendQuestion(const char *path, const char *contentType, uint8_t *data, size_t size, bool checkWakeWord,
                    const char *typedQuestion)
{
    constexpr int tries = 3;
    int signal = 0;
    for (int attempt = 1; !cancelled; attempt++) {
        bool last = attempt == tries;
        if (attempt == 1) setState(CortanaState::Connecting, "Reaching home...");
        else setState(CortanaState::Connecting, weakSignal(signal) ? "Weak Wi-Fi, trying again..." : "Trying again...");
        if (!waitForWifi()) {
            if (!cancelled) setLinkError(weakSignal(signal), "No Wi-Fi");
            break;
        }
        signal = WiFi.RSSI();
        if (CortanaLinkEnsure()) {
            if (cancelled) break;
            setState(CortanaState::Thinking, "Thinking...");
            HTTPClient http;
            http.setTimeout(65000);            // max for HTTPClient (uint16_t ms); STT + LLM can take a while
            if (!http.begin(url(path))) {
                setState(CortanaState::Error, "HTTP setup failed");
                return Answer::Done;
            }
            addHeaders(http);
            http.addHeader("Content-Type", contentType);
            addContext(http);
            if (checkWakeWord) http.addHeader("X-Cortana-Wake", "1");
            int code = http.POST(data, size);
            if (code < 0) Serial.printf("Cortana: try %d of %d failed (%d), signal %d dBm\n", attempt, tries, code,
                                        WifiManagerSignal());
            if (last || !notSent(code)) return handleAnswer(http, code, typedQuestion, weakSignal(signal));
            http.end();
        } else if (last || (WiFi.status() == WL_CONNECTED && !weakSignal(signal))) {
            // With a good signal the PC is off or Cortana isn't running, so trying again won't help.
            setLinkError(weakSignal(signal), "No answer from " CORTANA_BRIDGE_HOST);
            return Answer::Done;
        }
    }
    if (cancelled) setState(CortanaState::Idle, idleStatus());
    return Answer::Done;
}

float loudness(const int16_t *samples, size_t count)
{
    double sum = 0;
    for (size_t i = 0; i < count; i++) sum += (double)samples[i] * samples[i];
    return count ? sqrtf(sum / count) / 32768.0f : 0;
}

struct RecordRules {
    size_t maxSamples;
    float speechLevel;        // louder than this counts as speech
    uint32_t quietMs;         // stop after this much quiet once speech was heard
    uint32_t waitMs;          // give up if nobody speaks for this long; 0 = keep waiting
    bool alreadySpeaking;
};

bool haveRecordBuffer()
{
    if (recordBuf == nullptr) recordBuf = (int16_t *)ps_malloc(recordMaxSamples * sizeof(int16_t));
    if (recordBuf != nullptr && CortanaMicActive()) return true;
    setState(CortanaState::Error, "Mic not ready");
    return false;
}

// Drops ~100 ms of stale samples left in the DMA buffers.
void dropStaleAudio()
{
    static int16_t scratch[512];
    for (int i = 0; i < 4; i++) CortanaMicRead(scratch, 512, 50);
}

// Adds to the `count` samples already in recordBuf. Returns the new count, or 0 if nobody spoke in time.
size_t record(size_t count, const RecordRules &rules)
{
    size_t before = count;
    bool heardSpeech = rules.alreadySpeaking;
    uint32_t started = millis();
    uint32_t quietSince = started;
    while (!stopListening && count < rules.maxSamples) {
        size_t n = CortanaMicRead(recordBuf + count, min((size_t)512, rules.maxSamples - count), 100);
        if (n == 0) {
            if (!CortanaMicActive()) break;    // the mic was switched off
            continue;
        }
        float rms = loudness(recordBuf + count, n);
        setLevel(min(1.0f, rms * 8));
        count += n;
        if (rms > rules.speechLevel) { heardSpeech = true; quietSince = millis(); }
        else if (heardSpeech && millis() - quietSince > rules.quietMs) break;
        else if (!heardSpeech && rules.waitMs && millis() - started > rules.waitMs) { setLevel(0); return 0; }
    }
    setLevel(0);
    // Should be close to 16 samples per ms; about 32 would mean the mic channels are wrong.
    Serial.printf("Cortana: recorded %u samples in %u ms\n", (unsigned)(count - before), (unsigned)(millis() - started));
    return count;
}

Answer sendRecording(size_t count, bool checkWakeWord)
{
    return sendQuestion("/v1/cortana/talk", "audio/l16; rate=16000; channels=1",
                        reinterpret_cast<uint8_t *>(recordBuf), count * sizeof(int16_t), checkWakeWord, nullptr);
}

void doListen()
{
    if (!haveRecordBuffer()) return;
    startConversation(false);
    setState(CortanaState::Listening, "Listening...");
    CortanaSpeakerBeep(880, 60);
    dropStaleAudio();
    // The quiet rule is handy for the keyboard toggle.
    size_t count = record(0, {recordMaxSamples, 0.02f, 1500, 0, false});
    if (cancelled) { setState(CortanaState::Idle, idleStatus()); return; }
    CortanaSpeakerBeep(660, 60);
    if (count < cortanaSampleRate / 4) {
        setState(CortanaState::Idle, "Too short, hold to talk");
        return;
    }
    sendRecording(count, false);
}

// "Cortana" was just heard and is at the end of the pre-roll. Record the rest of the sentence and let
// the bridge check, with real speech recognition, that it was her name and not something similar.
void doWake()
{
    if (!haveRecordBuffer()) return;
    startConversation(true);
    setState(CortanaState::Listening, "Listening...");

    size_t oldest = preRollFilled < preRollSamples ? 0 : preRollPos;
    size_t tail = preRollFilled - oldest;
    memcpy(recordBuf, preRoll + oldest, tail * sizeof(int16_t));
    memcpy(recordBuf + tail, preRoll, oldest * sizeof(int16_t));
    float voice = 0;
    for (size_t i = 0; i + chunkSamples <= preRollFilled; i += chunkSamples)
        voice = max(voice, loudness(recordBuf + i, chunkSamples));
    // A quarter of the way from the room's noise to this voice, so it works near or far, quiet or loud.
    float speechLevel = roomLevel + 0.25f * max(0.0f, voice - roomLevel);

    size_t count = record(preRollFilled, {wakeMaxSamples, speechLevel, 1000, 0, true});
    if (cancelled) { setState(CortanaState::Idle, idleStatus()); return; }
    Answer answer = sendRecording(count, true);
    if (answer == Answer::OnlyCortana && !cancelled) {
        // Just her name: beep, then listen for the question.
        setState(CortanaState::Listening, "Yes?");
        CortanaSpeakerBeep(880, 60);
        dropStaleAudio();
        count = record(0, {wakeMaxSamples, speechLevel, 1000, 5000, false});
        if (count > 0 && !cancelled) answer = sendRecording(count, false);
    }
    if (answer != Answer::Done || cancelled) setState(CortanaState::Idle, idleStatus());
}

void forgetRecentAudio()
{
    preRollPos = preRollFilled = 0;
    CortanaWakeReset();
}

bool startWakeWord()
{
    if (preRoll == nullptr) preRoll = (int16_t *)ps_malloc(preRollSamples * sizeof(int16_t));
    if (preRoll != nullptr && CortanaWakeInit()) {
        forgetRecentAudio();
        return true;
    }
    handsFree = false;
    setState(CortanaState::Error, "Hands-free couldn't start");
    return false;
}

// Checks 20 ms of audio for "Cortana". Returns true when it was heard.
bool heardWakeWord()
{
    int16_t *chunk = preRoll + preRollPos;       // preRollSamples is a whole number of chunks
    size_t n = CortanaMicRead(chunk, chunkSamples, 100);
    if (n < chunkSamples) {
        if (n == 0 && !CortanaMicActive()) delay(20);
        return false;
    }
    preRollPos = (preRollPos + chunkSamples) % preRollSamples;
    preRollFilled = min(preRollFilled + chunkSamples, preRollSamples);

    // Falls quickly and rises slowly, so it settles on the room and not on speech.
    float rms = loudness(chunk, chunkSamples);
    if (rms < roomLevel) roomLevel += (rms - roomLevel) * 0.2f;
    else roomLevel = min(roomLevel * 1.003f + 0.000001f, rms);

    uint32_t started = micros();
    bool heard = CortanaWakeFeed(chunk, chunkSamples);
    static uint32_t spent = 0, chunks = 0, reports = 0;
    spent += micros() - started;
    if (++chunks < 50) return heard;
    uint32_t percent = spent / (chunks * 200);   // of the 20 ms each chunk lasts
    spent = chunks = 0;
    if (reports < 5 || percent >= 90) {
        reports++;
        Serial.printf("Cortana: wake word uses %u%% of one core\n", (unsigned)percent);
    }
    if (percent >= 90) {
        // Falling behind would starve the rest of the system and end in a watchdog reset.
        handsFree = false;
        setState(CortanaState::Error, "Too slow for hands-free");
        return false;
    }
    return heard;
}

void doAsk(const char *text)
{
    startConversation(false);
    setText(text, "");
    DynamicJsonDocument req(1024);
    req["text"] = text;
    req["speak"] = true;
    String body;
    serializeJson(req, body);
    sendQuestion("/v1/cortana/ask", "application/json", reinterpret_cast<uint8_t *>(&body[0]), body.length(), false, text);
}

void doReset()
{
    startConversation(false);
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

void doAnnounce(const char *text)
{
    static const uint16_t notes[] = {784, 988, 1175, 784, 988, 1175};
    announcing = true;
    for (size_t i = 0; i < 6 && !cancelled; i++) {
        if (i == 3) delay(200);
        CortanaSpeakerBeep(notes[i], 140);
    }
    // The chime is what matters. If home can't be reached, that's all.
    if (text[0] && !cancelled && CortanaLinkEnsure()) {
        HTTPClient http;
        http.setTimeout(15000);
        if (http.begin(url("/v1/cortana/say"))) {
            addHeaders(http);
            http.addHeader("Content-Type", "application/json");
            StaticJsonDocument<256> doc;
            doc["text"] = text;
            String body;
            serializeJson(doc, body);
            int code = http.POST(body);
            String audio;
            if (code == 200 && !deserializeJson(doc, http.getString())) audio = doc["audio"] | "";
            else Serial.printf("Cortana: couldn't say a reminder (%d)\n", code);
            http.end();
            playReply(audio);
        }
    }
    announcing = false;
    setState(CortanaState::Idle, idleStatus());
}

void worker(void *)
{
    Command c;
    bool wakeRunning = false;
    while (true) {
        bool listen = handsFree && CortanaMicActive();
        if (listen && !wakeRunning) listen = wakeRunning = startWakeWord();
        if (!listen) wakeRunning = false;
        bool woken = false;
        if (xQueueReceive(queue, &c, listen ? 0 : portMAX_DELAY) == pdTRUE) {
            if (c.cmd == Cmd::HandsFreeChanged) {
                setState(CortanaState::Idle, idleStatus());
                continue;                        // the next round starts or stops listening
            }
        } else {
            woken = listen && heardWakeWord();
            if (!woken) continue;
            stopListening = false;
        }
        busy = true;
        cancelled = false;
        if (woken) doWake();
        else if (c.cmd == Cmd::Listen) doListen();
        else if (c.cmd == Cmd::Ask) doAsk(c.text);
        else if (c.cmd == Cmd::Reset) doReset();
        else if (c.cmd == Cmd::Announce) doAnnounce(c.text);
        busy = false;
        if (wakeRunning) {
            dropStaleAudio();
            forgetRecentAudio();
        }
    }
}

bool post(Cmd cmd, const char *text)
{
    if (queue == nullptr || busy) return false;
    Command c = {};
    c.cmd = cmd;
    if (text) strlcpy(c.text, text, sizeof(c.text));
    return xQueueSend(queue, &c, 0) == pdTRUE;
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

bool CortanaClientAnnounce(const char *text)
{
    CortanaClientInit();
    return post(Cmd::Announce, text);
}

void CortanaClientStopAnnouncing()
{
    if (announcing) cancelled = true;
}

void CortanaClientSetHandsFree(bool on)
{
    if (handsFree == on || queue == nullptr) return;
    handsFree = on;
    Command c = {};
    c.cmd = Cmd::HandsFreeChanged;               // wakes the worker, even in the middle of something
    xQueueSend(queue, &c, 0);
}

bool CortanaClientHandsFree() { return handsFree; }

void CortanaClientSnapshot(CortanaSnapshot &out)
{
    if (lock == nullptr) { out = shared; return; }
    xSemaphoreTake(lock, portMAX_DELAY);
    out = shared;
    xSemaphoreGive(lock);
}
