#include "cortana_audio.h"
#include <Arduino.h>
#include <Wire.h>
#include <driver/i2s.h>
#include "es7210.h"
#if __has_include("cortana_secrets.h")
#include "cortana_secrets.h"
#else
#include "cortana_secrets.example.h"
#endif

namespace {
constexpr i2s_port_t micPort = I2S_NUM_1;
constexpr i2s_port_t speakerPort = I2S_NUM_0;
constexpr int pinMicMclk = 48, pinMicSck = 47, pinMicLrck = 21, pinMicDin = 14;
constexpr int pinSpkBck = 7, pinSpkWs = 5, pinSpkDout = 6;
constexpr int pinTrackballClick = 0;
constexpr int dmaBufCount = 8, dmaBufFrames = 256;

volatile bool micActive = false;
SemaphoreHandle_t micLock = nullptr;      // held during a read, so the driver can't be removed under it
bool speakerInstalled = false;
size_t speakerPos = 0;                    // samples written into the current DMA buffer
SemaphoreHandle_t speakerLock = nullptr;
}

bool CortanaMicStart()
{
    if (micActive) return true;
    if (micLock == nullptr) micLock = xSemaphoreCreateMutex();
    if (micLock == nullptr) return false;

    // Same codec setup as LilyGO's Microphone example.
    audio_hal_codec_config_t cfg = {};
    cfg.adc_input = AUDIO_HAL_ADC_INPUT_ALL;
    cfg.codec_mode = AUDIO_HAL_CODEC_MODE_ENCODE;
    cfg.i2s_iface.mode = AUDIO_HAL_MODE_SLAVE;
    cfg.i2s_iface.fmt = AUDIO_HAL_I2S_NORMAL;
    cfg.i2s_iface.samples = AUDIO_HAL_16K_SAMPLES;
    cfg.i2s_iface.bits = AUDIO_HAL_BIT_LENGTH_16BITS;

    esp_err_t err = es7210_adc_init(&Wire, &cfg);
    err |= es7210_adc_config_i2s(cfg.codec_mode, &cfg.i2s_iface);
    err |= es7210_adc_set_gain((es7210_input_mics_t)(ES7210_INPUT_MIC1 | ES7210_INPUT_MIC2), (es7210_gain_value_t)GAIN_0DB);
    err |= es7210_adc_set_gain((es7210_input_mics_t)(ES7210_INPUT_MIC3 | ES7210_INPUT_MIC4), (es7210_gain_value_t)GAIN_37_5DB);
    err |= es7210_adc_ctrl_state(cfg.codec_mode, AUDIO_HAL_CTRL_START);
    if (err != ESP_OK) {
        Serial.println("Cortana: ES7210 init failed");
        return false;
    }

    i2s_config_t i2s = {};
    i2s.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX);
    i2s.sample_rate = cortanaSampleRate;
    i2s.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    // Two slots per frame. LilyGO's example says ALL_LEFT, which this driver also reads as two
    // interleaved channels, not one. CortanaMicRead mixes them down to mono.
    i2s.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
    i2s.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    i2s.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    i2s.dma_buf_count = dmaBufCount;
    i2s.dma_buf_len = dmaBufFrames;
    i2s.use_apll = false;
    i2s.tx_desc_auto_clear = true;
    i2s.fixed_mclk = 0;
    i2s.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    i2s.bits_per_chan = I2S_BITS_PER_CHAN_16BIT;
    i2s.chan_mask = (i2s_channel_t)(I2S_TDM_ACTIVE_CH0 | I2S_TDM_ACTIVE_CH1);
    if (i2s_driver_install(micPort, &i2s, 0, nullptr) != ESP_OK) {
        Serial.println("Cortana: mic I2S install failed");
        return false;
    }
    i2s_pin_config_t pins = {};
    pins.mck_io_num = pinMicMclk;
    pins.bck_io_num = pinMicSck;
    pins.ws_io_num = pinMicLrck;
    pins.data_out_num = I2S_PIN_NO_CHANGE;
    pins.data_in_num = pinMicDin;
    i2s_set_pin(micPort, &pins);
    i2s_zero_dma_buffer(micPort);
    micActive = true;
    Serial.println("Cortana: mic on");
    return true;
}

void CortanaMicStop()
{
    if (!micActive) return;
    micActive = false;                         // no new reads start
    xSemaphoreTake(micLock, portMAX_DELAY);    // and the one in progress finishes
    i2s_driver_uninstall(micPort);
    xSemaphoreGive(micLock);
    es7210_adc_ctrl_state(AUDIO_HAL_CODEC_MODE_ENCODE, AUDIO_HAL_CTRL_STOP);
    // Give the trackball's centre button back to the dashboard.
    pinMode(pinTrackballClick, INPUT_PULLUP);
    Serial.println("Cortana: mic off");
}

bool CortanaMicActive() { return micActive; }

size_t CortanaMicRead(int16_t *dest, size_t maxSamples, uint32_t timeoutMs)
{
    if (!micActive) return 0;
    xSemaphoreTake(micLock, portMAX_DELAY);
    static int16_t frames[2 * dmaBufFrames];   // left, right, left, right...
    size_t count = 0;
    while (micActive && count < maxSamples) {
        size_t want = maxSamples - count;
        if (want > dmaBufFrames) want = dmaBufFrames;
        size_t bytes = 0;
        i2s_read(micPort, frames, want * 2 * sizeof(int16_t), &bytes, pdMS_TO_TICKS(timeoutMs));
        size_t got = bytes / (2 * sizeof(int16_t));
        for (size_t i = 0; i < got; i++) dest[count + i] = (int16_t)(((int32_t)frames[2 * i] + frames[2 * i + 1]) / 2);
        count += got;
        if (got < want) break;                 // timed out
    }
    xSemaphoreGive(micLock);
#if CORTANA_MIC_GAIN_SHIFT > 0
    for (size_t i = 0; i < count; i++) {
        int32_t v = (int32_t)dest[i] << CORTANA_MIC_GAIN_SHIFT;
        dest[i] = (int16_t)constrain(v, -32768, 32767);
    }
#endif
    return count;
}

bool CortanaSpeakerStart()
{
    if (speakerLock == nullptr) speakerLock = xSemaphoreCreateMutex();
    if (speakerInstalled) return true;
    i2s_config_t i2s = {};
    i2s.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
    i2s.sample_rate = cortanaSampleRate;
    i2s.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    i2s.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;   // as in LilyGO's SimpleTone example
    i2s.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    i2s.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    i2s.dma_buf_count = dmaBufCount;
    i2s.dma_buf_len = dmaBufFrames;
    i2s.tx_desc_auto_clear = true;
    if (i2s_driver_install(speakerPort, &i2s, 0, nullptr) != ESP_OK) {
        Serial.println("Cortana: speaker I2S install failed");
        return false;
    }
    i2s_pin_config_t pins = {};
    pins.mck_io_num = I2S_PIN_NO_CHANGE;
    pins.bck_io_num = pinSpkBck;
    pins.ws_io_num = pinSpkWs;
    pins.data_out_num = pinSpkDout;
    pins.data_in_num = I2S_PIN_NO_CHANGE;
    i2s_set_pin(speakerPort, &pins);
    i2s_zero_dma_buffer(speakerPort);
    speakerInstalled = true;
    return true;
}

void CortanaSpeakerWrite(const int16_t *samples, size_t count)
{
    if (!speakerInstalled) return;
    static int16_t scaled[256];
    xSemaphoreTake(speakerLock, portMAX_DELAY);
    while (count > 0) {
        size_t n = count > 256 ? 256 : count;
        for (size_t i = 0; i < n; i++) scaled[i] = (int16_t)((int32_t)samples[i] * CORTANA_SPEAKER_VOLUME / 100);
        size_t written = 0;
        i2s_write(speakerPort, scaled, n * sizeof(int16_t), &written, portMAX_DELAY);
        speakerPos = (speakerPos + written / sizeof(int16_t)) % dmaBufFrames;
        samples += n;
        count -= n;
    }
    xSemaphoreGive(speakerLock);
}

// Fills up the current DMA buffer. The driver would otherwise put the start of the next sound
// in this old buffer, out of order.
static const int16_t silence[dmaBufFrames] = {};
static void padSpeakerBuffer()
{
    if (speakerPos > 0) CortanaSpeakerWrite(silence, dmaBufFrames - speakerPos);
}

void CortanaSpeakerFinish()
{
    // The DMA ring holds up to 128 ms that hasn't been heard yet. One full ring of silence only
    // fits once all of it has played, so this returns right after the last real sample.
    padSpeakerBuffer();
    for (int i = 0; i < dmaBufCount; i++) CortanaSpeakerWrite(silence, dmaBufFrames);
}

void CortanaSpeakerStop()
{
    if (!speakerInstalled) return;
    padSpeakerBuffer();
    i2s_zero_dma_buffer(speakerPort);
}

void CortanaSpeakerBeep(uint16_t freqHz, uint16_t ms)
{
    if (!CortanaSpeakerStart()) return;
    static int16_t buf[160];
    uint32_t total = (uint32_t)cortanaSampleRate * ms / 1000;
    uint32_t period = cortanaSampleRate / freqHz;
    uint32_t t = 0;
    while (t < total) {
        size_t n = 0;
        for (; n < 160 && t < total; n++, t++) buf[n] = ((t % period) < period / 2) ? 6000 : -6000;
        CortanaSpeakerWrite(buf, n);
    }
    CortanaSpeakerFinish();
}
