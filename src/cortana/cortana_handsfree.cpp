#include "cortana_handsfree.h"
#include "cortana_audio.h"
#include "cortana_client.h"
#include "../screen_manager.h"
#include "../theme.h"
#include <Arduino.h>
#include <Preferences.h>

namespace {
constexpr uint32_t replyShownMs = 8000;   // after she finishes speaking
constexpr uint32_t errorShownMs = 4000;

lv_obj_t *dot = nullptr;      // small light by the clock: the mic is on
lv_obj_t *popup = nullptr;    // the conversation, shown over any other screen
lv_obj_t *popupStatus = nullptr;
lv_obj_t *popupHeard = nullptr;
lv_obj_t *popupReply = nullptr;
unsigned shownRevision = 0;
unsigned dismissed = 0;       // the conversation the user tapped away
uint32_t endedAt = 0;

void save(bool on)
{
    Preferences prefs;
    if (!prefs.begin("tdeck", false) || prefs.putBool("cortana_hf", on) == 0)
        Serial.println("Cortana: could not save the hands-free setting");
    prefs.end();
}

void show(lv_obj_t *object, bool visible)
{
    if (visible) lv_obj_remove_flag(object, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(object, LV_OBJ_FLAG_HIDDEN);
}

void tapped(lv_event_t *)
{
    static CortanaSnapshot snap;
    CortanaClientSnapshot(snap);
    dismissed = snap.conversation;
    if (CortanaClientBusy()) CortanaClientCancel();
    show(popup, false);
}

lv_obj_t *popupLabel(lv_color_t color)
{
    lv_obj_t *label = lv_label_create(popup);
    lv_obj_set_width(label, lv_pct(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_text(label, "");
    return label;
}

void createPopup()
{
    dot = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 8, 8);
    lv_obj_set_pos(dot, 92, 10);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, TDECK_ACCENT, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
    show(dot, false);

    popup = lv_obj_create(lv_layer_top());
    lv_obj_set_width(popup, 304);
    lv_obj_set_height(popup, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(popup, 170, 0);
    lv_obj_align(popup, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_bg_color(popup, TDECK_PANEL, 0);
    lv_obj_set_style_border_color(popup, TDECK_ACCENT, 0);
    lv_obj_set_style_border_width(popup, 2, 0);
    lv_obj_set_style_radius(popup, 8, 0);
    lv_obj_set_style_pad_all(popup, 8, 0);
    lv_obj_set_style_pad_row(popup, 4, 0);
    lv_obj_set_flex_flow(popup, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_event_cb(popup, tapped, LV_EVENT_CLICKED, nullptr);
    popupStatus = popupLabel(TDECK_MUTED);
    popupHeard = popupLabel(TDECK_ACCENT_2);
    popupReply = popupLabel(lv_color_white());
    show(popup, false);
}

void fillPopup(const CortanaSnapshot &snap)
{
    if (snap.revision == shownRevision) return;
    shownRevision = snap.revision;
    bool speaking = snap.state == CortanaState::Speaking;
    lv_label_set_text_fmt(popupStatus, speaking ? "Cortana  |  %s, tap to stop" : "Cortana  |  %s", snap.status);
    lv_obj_set_style_text_color(popupStatus,
                                snap.state == CortanaState::Error ? lv_color_hex(0xF2777A) : TDECK_MUTED, 0);
    // The text of the previous conversation stays in the snapshot until there is something new.
    bool fresh = snap.textConversation == snap.conversation;
    show(popupHeard, fresh && snap.heard[0]);
    show(popupReply, fresh && snap.reply[0]);
    if (fresh) {
        lv_label_set_text_fmt(popupHeard, "You: %s", snap.heard);
        lv_label_set_text(popupReply, snap.reply);
    }
}

void update(lv_timer_t *)
{
    // The worker switches hands-free off by itself if the wake word can't run.
    bool onCortana = ScreenManagerCurrent() == AppScreen::Cortana;
    if (!CortanaClientHandsFree() && CortanaMicActive() && !onCortana) CortanaMicStop();
    show(dot, CortanaClientHandsFree() && CortanaMicActive());

    static CortanaSnapshot snap;
    CortanaClientSnapshot(snap);
    bool talking = snap.state != CortanaState::Idle && snap.state != CortanaState::Error;
    if (talking) endedAt = millis();
    uint32_t since = millis() - endedAt;
    bool visible = snap.wake && !onCortana && snap.conversation != dismissed;
    if (visible && snap.state == CortanaState::Error) visible = since < errorShownMs;
    // A false trigger ends without text, so its pop-up goes away at once.
    if (visible && snap.state == CortanaState::Idle)
        visible = snap.textConversation == snap.conversation && since < replyShownMs;
    if (visible) fillPopup(snap);
    if (visible == lv_obj_has_flag(popup, LV_OBJ_FLAG_HIDDEN)) show(popup, visible);
}

bool crashedLastTime()
{
    esp_reset_reason_t reason = esp_reset_reason();
    return reason == ESP_RST_PANIC || reason == ESP_RST_TASK_WDT || reason == ESP_RST_INT_WDT || reason == ESP_RST_WDT;
}
}

void CortanaHandsFreeInit()
{
    createPopup();
    lv_timer_create(update, 100, nullptr);
    Preferences prefs;
    bool on = prefs.begin("tdeck", false) && prefs.isKey("cortana_hf") && prefs.getBool("cortana_hf");
    prefs.end();
    if (!on) return;
    if (crashedLastTime()) {
        // Never let an always-on feature turn one crash into a boot loop.
        Serial.println("Cortana: restarted after a crash, so hands-free stays off until you turn it on");
        save(false);
        return;
    }
    CortanaHandsFreeSet(true);
}

bool CortanaHandsFreeOn() { return CortanaClientHandsFree(); }

bool CortanaHandsFreeSet(bool on)
{
    CortanaClientInit();
    if (on && !CortanaMicStart()) return false;
    CortanaClientSetHandsFree(on);
    if (!on && ScreenManagerCurrent() != AppScreen::Cortana) CortanaMicStop();
    save(on);
    return true;
}
