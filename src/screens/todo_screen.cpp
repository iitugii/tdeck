#include "todo_screen.h"
#include "../screen_manager.h"
#include "../theme.h"
#include "../todo_service.h"
#include <Arduino.h>
#include <time.h>

namespace {
struct TodoView {
    lv_obj_t *count;
    lv_obj_t *clear;
    lv_obj_t *list;
    lv_obj_t *input;
    lv_timer_t *timer;
    unsigned revision;
    int minute;           // so times turn amber and "Fri 09:00" becomes "09:00" on their own
} view;

void rowEvent(lv_event_t *event)
{
    uint16_t id = (uint16_t)(uintptr_t)lv_event_get_user_data(event);
    TodoItem item;
    if (TodoFind(id, item)) TodoSetDone(id, !item.done);
}

lv_obj_t *label(lv_obj_t *parent, const char *text, lv_color_t color)
{
    lv_obj_t *object = lv_label_create(parent);
    lv_label_set_text(object, text);
    lv_obj_set_style_text_color(object, color, 0);
    return object;
}

// Shared by all rows, which saves most of the memory a long list would need.
lv_style_t rowStyle, boxStyle;

void createStyles()
{
    static bool created = false;
    if (created) return;
    created = true;
    lv_style_init(&rowStyle);
    lv_style_set_width(&rowStyle, lv_pct(100));
    lv_style_set_height(&rowStyle, 30);
    lv_style_set_layout(&rowStyle, LV_LAYOUT_FLEX);
    lv_style_set_flex_flow(&rowStyle, LV_FLEX_FLOW_ROW);
    lv_style_set_flex_cross_place(&rowStyle, LV_FLEX_ALIGN_CENTER);
    lv_style_set_flex_track_place(&rowStyle, LV_FLEX_ALIGN_CENTER);
    lv_style_set_pad_column(&rowStyle, 8);
    lv_style_set_border_side(&rowStyle, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_border_width(&rowStyle, 1);
    lv_style_set_border_color(&rowStyle, TDECK_MUTED);
    lv_style_set_border_opa(&rowStyle, LV_OPA_30);
    lv_style_init(&boxStyle);
    lv_style_set_width(&boxStyle, 16);
    lv_style_set_height(&boxStyle, 16);
    lv_style_set_radius(&boxStyle, 3);
    lv_style_set_border_width(&boxStyle, 2);
    lv_style_set_border_color(&boxStyle, TDECK_ACCENT);
}

void addRow(const TodoItem &item, time_t now)
{
    lv_obj_t *row = lv_obj_create(view.list);
    lv_obj_remove_style_all(row);
    lv_obj_add_style(row, &rowStyle, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(row, rowEvent, LV_EVENT_CLICKED, (void *)(uintptr_t)item.id);

    lv_obj_t *box = lv_obj_create(row);
    lv_obj_remove_style_all(box);
    lv_obj_add_style(box, &boxStyle, 0);
    if (item.done) lv_obj_set_style_border_color(box, TDECK_MUTED, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
    if (item.done) lv_obj_center(label(box, LV_SYMBOL_OK, TDECK_MUTED));

    lv_obj_t *text = label(row, item.text, item.done ? TDECK_MUTED : lv_color_white());
    lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
    lv_obj_set_height(text, 17);
    lv_obj_set_flex_grow(text, 1);
    if (item.done) lv_obj_set_style_text_decor(text, LV_TEXT_DECOR_STRIKETHROUGH, 0);
    if (item.due && !item.done) {
        char due[20];
        TodoFormatDue(item.due, due, sizeof(due));
        label(row, due, (time_t)item.due <= now ? lv_color_hex(0xE5B567) : TDECK_ACCENT_2);
    }
}

void refresh(lv_timer_t *)
{
    time_t now = time(nullptr);
    int minute = now / 60;
    unsigned revision = TodoRevision();
    if (revision == view.revision && minute == view.minute) return;
    view.revision = revision;
    view.minute = minute;

    static TodoItem items[todoMaxItems];
    size_t count = TodoList(items, todoMaxItems);
    size_t open = 0;
    while (open < count && !items[open].done) open++;

    int32_t scroll = lv_obj_get_scroll_y(view.list);
    lv_obj_clean(view.list);
    for (size_t i = 0; i < count; i++) addRow(items[i], now);
    if (count == 0) {
        lv_obj_t *hint = label(view.list, "Nothing to do.\n\nSay \"Cortana, remind me at 5 to call the shop\", "
                                          "or type below.", TDECK_MUTED);
        lv_obj_set_width(hint, lv_pct(100));
        lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    }
    lv_obj_update_layout(view.list);
    lv_obj_scroll_to_y(view.list, scroll, LV_ANIM_OFF);

    lv_label_set_text_fmt(view.count, "To-do  |  %u open", (unsigned)open);
    if (open < count) lv_obj_remove_flag(view.clear, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(view.clear, LV_OBJ_FLAG_HIDDEN);
}

void inputEvent(lv_event_t *)
{
    const char *text = lv_textarea_get_text(view.input);
    if (text == nullptr || text[0] == '\0') return;
    if (TodoAdd(text)) {
        lv_textarea_set_text(view.input, "");
        refresh(nullptr);
    } else lv_label_set_text(view.count, "The list is full");
}

void backEvent(lv_event_t *) { ScreenManagerShow(AppScreen::Home); }

void clearEvent(lv_event_t *)
{
    TodoClearDone();
    lv_group_focus_obj(view.input);        // so Enter goes back to adding
}

void deleteEvent(lv_event_t *)
{
    lv_timer_delete(view.timer);
    view.timer = nullptr;
}

lv_obj_t *smallButton(lv_obj_t *parent, const char *text, int x, int width, lv_event_cb_t callback)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, width, 24);
    lv_obj_set_pos(button, x, 6);
    lv_obj_t *name = lv_label_create(button);
    lv_label_set_text(name, text);
    lv_obj_center(name);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
    return button;
}
}

void TodoScreenCreate(lv_obj_t *parent)
{
    ThemeApplyScreen(parent);
    ThemeCreateStatusBar(parent);
    createStyles();
    view = {};
    view.minute = -1;

    lv_obj_t *root = lv_obj_create(parent);
    lv_obj_remove_style_all(root);
    lv_obj_set_pos(root, 0, 28);
    lv_obj_set_size(root, 320, 212);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(root, deleteEvent, LV_EVENT_DELETE, nullptr);

    smallButton(root, "Back", 6, 54, backEvent);
    view.clear = smallButton(root, "Clear done", 216, 94, clearEvent);
    view.count = label(root, "", TDECK_ACCENT_2);
    lv_obj_set_pos(view.count, 72, 10);

    view.list = lv_obj_create(root);
    lv_obj_set_pos(view.list, 10, 36);
    lv_obj_set_size(view.list, 300, 132);
    lv_obj_set_style_bg_color(view.list, TDECK_PANEL, 0);
    lv_obj_set_style_border_color(view.list, TDECK_ACCENT, 0);
    lv_obj_set_style_border_opa(view.list, LV_OPA_60, 0);
    lv_obj_set_style_pad_hor(view.list, 8, 0);
    lv_obj_set_style_pad_ver(view.list, 2, 0);
    lv_obj_set_style_pad_row(view.list, 0, 0);
    lv_obj_set_flex_flow(view.list, LV_FLEX_FLOW_COLUMN);

    view.input = lv_textarea_create(root);
    lv_obj_set_pos(view.input, 10, 174);
    lv_obj_set_size(view.input, 300, 34);
    lv_textarea_set_one_line(view.input, true);
    lv_textarea_set_max_length(view.input, todoTextSize - 1);
    lv_textarea_set_placeholder_text(view.input, "Add an item...");
    lv_obj_add_event_cb(view.input, inputEvent, LV_EVENT_READY, nullptr);
    if (lv_group_get_default()) lv_group_focus_obj(view.input);

    view.revision = TodoRevision() - 1;
    view.timer = lv_timer_create(refresh, 250, nullptr);
    refresh(view.timer);
}
