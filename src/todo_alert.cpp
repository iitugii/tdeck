#include "todo_alert.h"
#include "cortana/cortana_client.h"
#include "theme.h"
#include "todo_service.h"
#include <Arduino.h>
#include <time.h>

namespace {
constexpr uint32_t chimeAgainMs = 60 * 1000;
constexpr int chimeTimes = 5;                 // then it only stays on the screen
constexpr time_t snoozeSeconds = 10 * 60;

lv_obj_t *popup = nullptr;
lv_obj_t *title = nullptr;
lv_obj_t *text = nullptr;
TodoItem item = {};
bool showing = false;
int chimes = 0;
bool chimeWaiting = false;                    // Cortana was busy
uint32_t lastChime = 0;

void close()
{
    showing = false;
    chimeWaiting = false;
    TodoSetRinging(0);
    CortanaClientStopAnnouncing();
    lv_obj_add_flag(popup, LV_OBJ_FLAG_HIDDEN);
}

void doneEvent(lv_event_t *)
{
    TodoSetDone(item.id, true);
    close();
}

void snoozeEvent(lv_event_t *)
{
    TodoSnooze(item.id, time(nullptr) + snoozeSeconds);
    close();
}

lv_obj_t *button(lv_obj_t *parent, const char *label, bool main, lv_event_cb_t callback)
{
    lv_obj_t *object = lv_button_create(parent);
    lv_group_remove_obj(object);              // so Enter still goes to what the user is typing in
    lv_obj_set_flex_grow(object, 1);
    lv_obj_set_height(object, 34);
    lv_obj_set_style_bg_color(object, main ? TDECK_ACCENT : TDECK_BG, 0);
    lv_obj_set_style_border_color(object, TDECK_ACCENT, 0);
    lv_obj_set_style_border_width(object, 1, 0);
    lv_obj_t *name = lv_label_create(object);
    lv_label_set_text(name, label);
    lv_obj_set_style_text_color(name, main ? TDECK_BG : TDECK_ACCENT_2, 0);
    lv_obj_center(name);
    lv_obj_add_event_cb(object, callback, LV_EVENT_CLICKED, nullptr);
    return object;
}

void create()
{
    popup = lv_obj_create(lv_layer_top());
    lv_obj_set_width(popup, 304);
    lv_obj_set_height(popup, LV_SIZE_CONTENT);
    lv_obj_align(popup, LV_ALIGN_TOP_MID, 0, 34);
    lv_obj_set_style_bg_color(popup, TDECK_PANEL, 0);
    lv_obj_set_style_border_color(popup, lv_color_hex(0xE5B567), 0);
    lv_obj_set_style_border_width(popup, 2, 0);
    lv_obj_set_style_radius(popup, 8, 0);
    lv_obj_set_style_pad_all(popup, 10, 0);
    lv_obj_set_style_pad_row(popup, 8, 0);
    lv_obj_set_flex_flow(popup, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(popup, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(popup, LV_OBJ_FLAG_HIDDEN);

    title = lv_label_create(popup);
    lv_obj_set_style_text_color(title, lv_color_hex(0xE5B567), 0);
    text = lv_label_create(popup);
    lv_obj_set_width(text, lv_pct(100));
    lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(text, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(text, lv_color_white(), 0);

    lv_obj_t *row = lv_obj_create(popup);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 8, 0);
    button(row, "Done", true, doneEvent);
    button(row, "Snooze 10 min", false, snoozeEvent);
}

void setTitle()
{
    static char shown[48];
    char due[20], line[48];
    TodoFormatDue(item.due, due, sizeof(due));
    size_t waiting = TodoAlertsWaiting();
    if (waiting) snprintf(line, sizeof(line), "Reminder  %s  |  %u more", due, (unsigned)waiting);
    else snprintf(line, sizeof(line), "Reminder  %s", due);
    if (strcmp(line, shown) == 0 && strcmp(lv_label_get_text(title), line) == 0) return;
    strlcpy(shown, line, sizeof(shown));
    lv_label_set_text(title, line);
}

void chime()
{
    // She says it with the first chime only.
    char words[todoTextSize + 16];
    snprintf(words, sizeof(words), "Reminder. %s.", item.text);
    chimeWaiting = !CortanaClientAnnounce(chimes == 0 ? words : "");
    if (chimeWaiting) return;
    chimes++;
    lastChime = millis();
}

void update(lv_timer_t *)
{
    if (showing) {
        // Cortana may have been told "done" or "snooze" in the meantime.
        TodoItem now;
        if (!TodoFind(item.id, now) || now.done || !now.alerted) {
            close();
            return;
        }
        setTitle();
        if (chimeWaiting || (chimes < chimeTimes && millis() - lastChime >= chimeAgainMs)) chime();
        return;
    }
    if (!TodoTakeAlert(item)) return;
    Serial.println("To-do: reminder due");
    showing = true;
    chimes = 0;
    TodoSetRinging(item.id);
    setTitle();
    lv_label_set_text(text, item.text);
    lv_obj_remove_flag(popup, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(popup);
    chime();
}
}

void TodoAlertInit()
{
    create();
    lv_timer_create(update, 250, nullptr);
}
