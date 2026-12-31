#include "cortana_screen.h"
#include "../screen_manager.h"
#include "../theme.h"
#include "../cortana/cortana_audio.h"
#include "../cortana/cortana_client.h"
#include "../cortana/cortana_handsfree.h"
#include "../cortana/cortana_link.h"
#include <Arduino.h>
#include <string.h>

namespace {
struct CortanaView {
    lv_obj_t *root;
    lv_obj_t *state;
    lv_obj_t *chat;
    lv_obj_t *heard;
    lv_obj_t *reply;
    lv_obj_t *level;
    lv_obj_t *input;
    lv_obj_t *talk;
    lv_obj_t *talkLabel;
    lv_obj_t *handsFree;
    lv_timer_t *timer;
    unsigned revision;
    bool keyListening;      // listening was started from the keyboard (Enter toggles)
    bool micReady;
} view;

const char *stateWord(CortanaState s)
{
    switch (s) {
        case CortanaState::Listening: return "Stop";
        case CortanaState::Connecting:
        case CortanaState::Thinking: return "...";
        case CortanaState::Speaking: return "Hush";
        default: return "Talk";
    }
}

void showHandsFree()
{
    bool on = CortanaHandsFreeOn();
    lv_obj_t *label = lv_obj_get_child(view.handsFree, 0);
    const char *text = on ? "Hands-free: On" : "Hands-free: Off";
    if (strcmp(lv_label_get_text(label), text) == 0) return;
    lv_label_set_text(label, text);
    lv_obj_set_style_bg_color(view.handsFree, on ? TDECK_ACCENT : TDECK_PANEL, 0);
    lv_obj_set_style_text_color(view.handsFree, on ? TDECK_BG : TDECK_MUTED, 0);
    view.revision = (unsigned)-1;      // the hint below depends on it
}

void refresh(lv_timer_t *)
{
    showHandsFree();
    static CortanaSnapshot snap;
    CortanaClientSnapshot(snap);
    lv_bar_set_value(view.level, (int32_t)(snap.level * 100), LV_ANIM_OFF);
    lv_label_set_text(view.talkLabel, stateWord(snap.state));
    if (snap.state != CortanaState::Listening) view.keyListening = false;
    if (snap.revision == view.revision) return;
    view.revision = snap.revision;

    char line[96];
    snprintf(line, sizeof(line), "%s  |  %s", snap.status, CortanaLinkLabel());
    lv_label_set_text(view.state, line);
    lv_obj_set_style_text_color(view.state,
                                snap.state == CortanaState::Error ? lv_color_hex(0xF2777A) : TDECK_MUTED, 0);
    if (snap.heard[0]) {
        lv_label_set_text_fmt(view.heard, "You: %s", snap.heard);
    } else {
        lv_label_set_text(view.heard, "");
    }
    const char *hint = CortanaHandsFreeOn() ? "Say \"Cortana\" and your question. You can also hold Talk, or type."
                                            : "Hold Talk, or type and press Enter.";
    lv_label_set_text(view.reply, snap.reply[0] ? snap.reply : hint);
    lv_obj_scroll_to_y(view.chat, LV_COORD_MAX, LV_ANIM_OFF);
}

void startTalking()
{
    if (!view.micReady || CortanaClientBusy()) return;
    CortanaClientStartListening();
}

void talkEvent(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        if (CortanaClientBusy()) CortanaClientCancel();   // tap while speaking/thinking = stop
        else startTalking();
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (!view.keyListening) CortanaClientStopListening();
    }
}

void inputEvent(lv_event_t *)
{
    const char *text = lv_textarea_get_text(view.input);
    if (text == nullptr || text[0] == '\0') {
        // Enter on an empty line toggles talking (the keyboard reports presses, not releases).
        if (view.keyListening) {
            CortanaClientStopListening();
            view.keyListening = false;
        } else if (!CortanaClientBusy()) {
            view.keyListening = true;
            startTalking();
        } else {
            CortanaClientCancel();
        }
        return;
    }
    CortanaClientAsk(text);
    lv_textarea_set_text(view.input, "");
}

void backEvent(lv_event_t *) { ScreenManagerShow(AppScreen::Home); }

void newEvent(lv_event_t *) { CortanaClientResetConversation(); }

void handsFreeEvent(lv_event_t *)
{
    if (!CortanaHandsFreeSet(!CortanaHandsFreeOn()))
        lv_label_set_text(view.state, "Mic failed to start");
    showHandsFree();
    lv_group_focus_obj(view.input);    // so Enter goes back to sending questions
}

void deleteEvent(lv_event_t *)
{
    if (view.timer) lv_timer_delete(view.timer);
    view.timer = nullptr;
    CortanaClientCancel();
    if (!CortanaHandsFreeOn()) CortanaMicStop();   // frees GPIO0 so the trackball click works again
}

lv_obj_t *smallButton(lv_obj_t *parent, const char *text, int x, int w, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, 24);
    lv_obj_set_pos(b, x, 6);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    return b;
}
}

void CortanaScreenCreate(lv_obj_t *parent)
{
    ThemeApplyScreen(parent);
    ThemeCreateStatusBar(parent);
    memset(&view, 0, sizeof(view));
    view.revision = (unsigned)-1;

    view.root = lv_obj_create(parent);
    lv_obj_remove_style_all(view.root);
    lv_obj_set_pos(view.root, 0, 28);
    lv_obj_set_size(view.root, 320, 212);
    lv_obj_remove_flag(view.root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(view.root, deleteEvent, LV_EVENT_DELETE, nullptr);

    smallButton(view.root, "Back", 6, 54, backEvent);
    smallButton(view.root, "New", 64, 46, newEvent);

    view.handsFree = smallButton(view.root, "", 180, 130, handsFreeEvent);

    view.state = lv_label_create(view.root);
    lv_obj_set_size(view.state, 300, 18);
    lv_label_set_long_mode(view.state, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(view.state, 10, 35);
    lv_obj_set_style_text_color(view.state, TDECK_MUTED, 0);

    view.chat = lv_obj_create(view.root);
    lv_obj_set_pos(view.chat, 10, 55);
    lv_obj_set_size(view.chat, 300, 105);
    lv_obj_set_style_bg_color(view.chat, TDECK_PANEL, 0);
    lv_obj_set_style_border_color(view.chat, TDECK_ACCENT, 0);
    lv_obj_set_style_border_opa(view.chat, LV_OPA_60, 0);
    lv_obj_set_style_pad_all(view.chat, 6, 0);
    lv_obj_set_flex_flow(view.chat, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(view.chat, 4, 0);

    view.heard = lv_label_create(view.chat);
    lv_obj_set_width(view.heard, lv_pct(100));
    lv_label_set_long_mode(view.heard, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(view.heard, TDECK_ACCENT_2, 0);
    lv_label_set_text(view.heard, "");

    view.reply = lv_label_create(view.chat);
    lv_obj_set_width(view.reply, lv_pct(100));
    lv_label_set_long_mode(view.reply, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(view.reply, lv_color_white(), 0);

    view.level = lv_bar_create(view.root);
    lv_obj_set_pos(view.level, 10, 164);
    lv_obj_set_size(view.level, 300, 4);
    lv_bar_set_range(view.level, 0, 100);
    lv_obj_set_style_bg_color(view.level, TDECK_PANEL, LV_PART_MAIN);
    lv_obj_set_style_bg_color(view.level, TDECK_ACCENT, LV_PART_INDICATOR);

    view.input = lv_textarea_create(view.root);
    lv_obj_set_pos(view.input, 10, 174);
    lv_obj_set_size(view.input, 226, 34);
    lv_textarea_set_one_line(view.input, true);
    lv_textarea_set_max_length(view.input, 240);
    lv_textarea_set_placeholder_text(view.input, "Ask Cortana...");
    lv_obj_add_event_cb(view.input, inputEvent, LV_EVENT_READY, nullptr);

    view.talk = lv_button_create(view.root);
    lv_obj_set_pos(view.talk, 242, 174);
    lv_obj_set_size(view.talk, 68, 34);
    lv_obj_set_style_bg_color(view.talk, TDECK_ACCENT, 0);
    view.talkLabel = lv_label_create(view.talk);
    lv_obj_set_style_text_color(view.talkLabel, TDECK_BG, 0);
    lv_label_set_text(view.talkLabel, "Talk");
    lv_obj_center(view.talkLabel);
    lv_obj_add_event_cb(view.talk, talkEvent, LV_EVENT_ALL, nullptr);

    CortanaClientInit();
    view.micReady = CortanaMicStart();
    CortanaSpeakerStart();
    if (lv_group_get_default()) lv_group_focus_obj(view.input);

    view.timer = lv_timer_create(refresh, 100, nullptr);
    refresh(view.timer);
    if (!view.micReady) lv_label_set_text(view.state, "Mic failed to start  |  typing still works");
}
