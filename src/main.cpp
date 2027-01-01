#include <Arduino.h>
#include <TFT_eSPI.h>
#include <lvgl.h>
#include <Wire.h>
#include <TouchDrvGT911.hpp>
#include "screen_manager.h"
#include "theme.h"
#include "device_status.h"
#include "weather_service.h"
#include "todo_service.h"
#include "todo_alert.h"
#include "clock_service.h"
#include "wifi_manager.h"
#include "screens/lock_screen.h"
#include "screens/home_screen.h"
#include "screens/weather_screen.h"
#include "cortana/cortana_audio.h"
#include "cortana/cortana_client.h"
#include "cortana/cortana_handsfree.h"

static TFT_eSPI tft;
static TouchDrvGT911 touch;
static lv_indev_t *touchIndev = nullptr;
static lv_indev_t *trackballIndev = nullptr;
static lv_indev_t *keyboardIndev = nullptr;

static void displayFlush(lv_display_t *display, const lv_area_t *area, uint8_t *px)
{
    uint32_t width = lv_area_get_width(area);
    uint32_t height = lv_area_get_height(area);
    tft.startWrite();
    tft.setAddrWindow(area->x1, area->y1, width, height);
    // LVGL renders native little-endian RGB565; the panel receives MSB first.
    tft.pushColors(reinterpret_cast<uint16_t *>(px), width * height, true);
    tft.endWrite();
    lv_display_flush_ready(display);
}

static void touchRead(lv_indev_t *indev, lv_indev_data_t *data)
{
    data->state = LV_INDEV_STATE_RELEASED;
    if (touch.isPressed()) {
        int16_t x[5];
        int16_t y[5];
        uint8_t count = touch.getPoint(x, y, touch.getSupportTouchPoint());
        if (count > 0) {
            data->state = LV_INDEV_STATE_PRESSED;
            data->point.x = x[0];
            data->point.y = y[0];
        }
    }
}

static void trackballRead(lv_indev_t *indev, lv_indev_data_t *data)
{
    static bool last[5] = {true, true, true, true, true};
    static uint32_t lastKey = 0;
    const uint8_t pins[5] = {2, 3, 1, 15, 0};
    uint32_t key = 0;
    for (int i = 0; i < 5; i++) {
        // LilyGO: GPIO0 (trackball click) is unusable while the mic is on.
        if (i == 4 && CortanaMicActive()) continue;
        bool now = digitalRead(pins[i]);
        if (now != last[i]) {
            last[i] = now;
            if (!now) {
                if (i == 0) key = LV_KEY_RIGHT;
                if (i == 1) key = LV_KEY_DOWN;
                if (i == 2) key = LV_KEY_LEFT;
                if (i == 3) key = LV_KEY_UP;
                if (i == 4) key = LV_KEY_ENTER;
            }
        }
    }

    if (key != 0) {
        if (ScreenManagerCurrent() == AppScreen::Weather && (key == LV_KEY_LEFT || key == LV_KEY_RIGHT)) {
            WeatherScreenMoveDay(key == LV_KEY_RIGHT ? 1 : -1);
            data->state = LV_INDEV_STATE_RELEASED;
            data->key = lastKey;
            return;
        }
        if (ScreenManagerCurrent() == AppScreen::Home && (key == LV_KEY_LEFT || key == LV_KEY_RIGHT)) {
            HomeScreenMovePage(key == LV_KEY_RIGHT ? 1 : -1);
            data->state = LV_INDEV_STATE_RELEASED;
            data->key = lastKey;
            return;
        }
        lastKey = key;
        data->state = LV_INDEV_STATE_PRESSED;
        if (ScreenManagerCurrent() == AppScreen::Lock && (key == LV_KEY_RIGHT || key == LV_KEY_ENTER))
            LockScreenUnlockFromTrackball();
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
    data->key = lastKey;
}

static void keyboardRead(lv_indev_t *indev, lv_indev_data_t *data)
{
    static uint32_t lastKey = 0;
    Wire.beginTransmission(0x55);
    if (Wire.endTransmission() == 0) {
        Wire.requestFrom(0x55, 1);
        if (Wire.available()) {
            uint8_t raw = Wire.read();
            if (raw != 0) {
                // The keyboard sends CR for Enter; LVGL only treats LF (LV_KEY_ENTER) as Enter.
                lastKey = raw == '\r' ? (uint32_t)LV_KEY_ENTER : raw;
                data->state = LV_INDEV_STATE_PRESSED;
            } else data->state = LV_INDEV_STATE_RELEASED;
        } else data->state = LV_INDEV_STATE_RELEASED;
    } else data->state = LV_INDEV_STATE_RELEASED;
    data->key = lastKey;
}

static void setupLvgl()
{
    lv_init();
    // A second heap in PSRAM. The built-in 64 KB isn't enough for a full to-do list with a pop-up over it,
    // and LVGL crashes when it runs out.
    constexpr size_t extraHeapBytes = 64 * 1024;
    void *extraHeap = heap_caps_malloc(extraHeapBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (extraHeap == nullptr || lv_mem_add_pool(extraHeap, extraHeapBytes) == nullptr)
        Serial.println("Dashboard: no extra LVGL memory");
    lv_tick_set_cb([]() -> uint32_t { return millis(); });
    lv_group_t *group = lv_group_create();
    lv_group_set_default(group);

    constexpr size_t drawBufferBytes = 320 * 20 * sizeof(uint16_t);
    static void *drawBuf = heap_caps_malloc(drawBufferBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (drawBuf == nullptr) {
        Serial.println("PSRAM draw buffer unavailable; using internal RAM");
        drawBuf = heap_caps_malloc(drawBufferBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (drawBuf == nullptr) {
        Serial.println("FATAL: could not allocate LVGL draw buffer");
        while (true) delay(1000);
    }

    lv_display_t *display = lv_display_create(320, 240);
    if (display == nullptr) {
        Serial.println("FATAL: LVGL display creation failed");
        while (true) delay(1000);
    }
    lv_display_set_flush_cb(display, displayFlush);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, drawBuf, nullptr, drawBufferBytes, LV_DISPLAY_RENDER_MODE_PARTIAL);

    touchIndev = lv_indev_create();
    lv_indev_set_type(touchIndev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touchIndev, touchRead);
    lv_indev_set_group(touchIndev, group);

    trackballIndev = lv_indev_create();
    lv_indev_set_type(trackballIndev, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(trackballIndev, trackballRead);
    lv_indev_set_group(trackballIndev, group);

    keyboardIndev = lv_indev_create();
    lv_indev_set_type(keyboardIndev, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(keyboardIndev, keyboardRead);
    lv_indev_set_group(keyboardIndev, group);
}

void setup()
{
    Serial.begin(115200);
    delay(500);
    Serial.printf("T-Deck dashboard starting; reset reason=%d; PSRAM=%s; free heap=%u; free PSRAM=%u\n",
                  (int)esp_reset_reason(), psramFound() ? "yes" : "no",
                  (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram());

    pinMode(10, OUTPUT);
    digitalWrite(10, HIGH);

    pinMode(39, OUTPUT); pinMode(9, OUTPUT); pinMode(12, OUTPUT);
    digitalWrite(39, HIGH); digitalWrite(9, HIGH); digitalWrite(12, HIGH);

    const uint8_t trackPins[5] = {2, 3, 1, 15, 0};
    for (uint8_t pin : trackPins) pinMode(pin, INPUT_PULLUP);

    pinMode(42, OUTPUT);
    ThemeSetBacklight(12);

    Serial.println("Dashboard: initializing display");
    // TFT_eSPI owns FSPI; do not initialize it through a second SPIClass.
    tft.begin();
    Serial.println("Dashboard: display initialized");
    tft.setRotation(1);
    tft.fillScreen(TFT_BLACK);

    Serial.println("Dashboard: initializing live status");
    ClockServiceInit();
    DeviceStatusInit(tft.getSPIinstance());
    WifiManagerInit();

    Serial.println("Dashboard: initializing touch");
    Wire.begin(18, 8);
    pinMode(16, INPUT);
    touch.setPins(-1, 16);
    bool touchReady = touch.begin(Wire, GT911_SLAVE_ADDRESS_L);
    Serial.printf("Dashboard: GT911 %s\n", touchReady ? "ready" : "not found");
    if (touchReady) {
        touch.setMaxCoordinates(320, 240);
        touch.setSwapXY(true);
        touch.setMirrorXY(false, true);
    }

    Serial.println("Dashboard: initializing LVGL");
    WeatherServiceInit();
    TodoInit();
    setupLvgl();
    ScreenManagerInit();
    CortanaHandsFreeInit();
    TodoAlertInit();
    Serial.println("Dashboard: lock screen created");
}

void loop()
{
    WifiManagerUpdate();
    DeviceStatusUpdate();
    // Not in the middle of a conversation, where the download would compete with her voice.
    WeatherServiceKeepFresh((CortanaHandsFreeOn() || ScreenManagerCurrent() == AppScreen::Cortana) && !CortanaClientBusy());
    WeatherServiceUpdate();
    ClockServiceUpdate();
    TodoUpdate();
    lv_timer_handler();
    delay(5);
}
