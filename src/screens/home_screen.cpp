#include "home_screen.h"
#include "../theme.h"
#include "../screen_manager.h"

// Original persistent outline paths; LVGL retains pointers to these points.
// Clipboard with two ticked lines.
static const lv_point_precise_t todo[] = {{11,5},{6,5},{6,27},{24,27},{24,5},{19,5},{19,3},{11,3},{11,7},{19,7},{19,5},{24,5},{24,13},{17,13},{24,13},{24,21},{17,21},{24,21},{24,27},{6,27},{6,19},{9,21},{10,22},{14,18},{10,22},{6,19},{6,11},{10,14},{14,10}};
// Speech bubble with a sound wave inside (original icon).
static const lv_point_precise_t cortana[] = {{5,4},{25,4},{27,6},{27,19},{25,21},{13,21},{7,27},{8,21},{5,21},{3,19},{3,6},{5,4},{9,12},{11,12},{13,8},{15,17},{17,10},{19,14},{21,12},{23,12}};
static const lv_point_precise_t salons[] = {{6,24},{24,5},{15,15},{24,24},{15,15},{6,5},{4,7},{4,10},{7,12},{10,10},{10,7},{7,5},{4,7},{7,5},{10,7},{15,15},{10,22},{10,25},{7,27},{4,25},{4,22},{7,20},{10,22}};
static const lv_point_precise_t reef[] = {{4,15},{10,9},{20,9},{25,15},{20,21},{10,21},{4,15},{1,10},{1,20},{4,15},{10,15},{11,15}};
static const lv_point_precise_t home[] = {{3,14},{15,4},{27,14},{24,14},{24,26},{18,26},{18,18},{12,18},{12,26},{6,26},{6,14},{3,14}};
static const lv_point_precise_t mesh[] = {{15,3},{15,15},{4,23},{15,15},{26,23},{15,15},{6,6},{15,15},{24,6},{15,3},{24,6},{26,23},{15,27},{4,23},{6,6},{15,3}};
static const lv_point_precise_t weather[] = {{4,19},{4,16},{7,13},{11,13},{13,9},{17,8},{21,10},{22,13},{25,14},{27,17},{26,20},{23,22},{8,22},{4,19}};
static const lv_point_precise_t mapIcon[] = {{4,6},{11,3},{19,6},{26,3},{26,24},{19,27},{11,24},{4,27},{4,6},{11,3},{11,24},{19,27},{19,6},{26,3}};
static const lv_point_precise_t settings[] = {{12,3},{18,3},{19,6},{22,7},{25,6},{28,11},{25,14},{25,17},{28,20},{25,25},{22,24},{19,25},{18,28},{12,28},{11,25},{8,24},{5,25},{2,20},{5,17},{5,14},{2,11},{5,6},{8,7},{11,6},{12,3}};

struct TileInfo { const char *label; AppScreen screen; const lv_point_precise_t *path; uint16_t points; };
static const TileInfo tiles[] = {
    {"To-do", AppScreen::Todo, todo, sizeof(todo) / sizeof(*todo)},
    {"Cortana", AppScreen::Cortana, cortana, sizeof(cortana) / sizeof(*cortana)},
    {"Salons", AppScreen::Salons, salons, sizeof(salons) / sizeof(*salons)},
    {"Reef", AppScreen::Reef, reef, sizeof(reef) / sizeof(*reef)},
    {"Home", AppScreen::HomeAssistant, home, sizeof(home) / sizeof(*home)},
    {"Mesh", AppScreen::Mesh, mesh, sizeof(mesh) / sizeof(*mesh)},
    {"Weather", AppScreen::Weather, weather, sizeof(weather) / sizeof(*weather)},
    {"Settings", AppScreen::Settings, settings, sizeof(settings) / sizeof(*settings)},
    // Second page
    {"Map", AppScreen::Map, mapIcon, sizeof(mapIcon) / sizeof(*mapIcon)}
};
constexpr int tileCount = sizeof(tiles) / sizeof(*tiles);
constexpr int perPage = 8;
constexpr int pageCount = (tileCount + perPage - 1) / perPage;

static lv_obj_t *pages = nullptr;
static lv_obj_t *dots[pageCount];
static int page = 0;                 // stays put when coming back from a tile

static void showDots()
{
    for (int i = 0; i < pageCount; i++)
        lv_obj_set_style_bg_opa(dots[i], i == page ? LV_OPA_COVER : LV_OPA_30, 0);
}

static void pageEvent(lv_event_t *)
{
    page = lv_obj_get_index(lv_tileview_get_tile_active(pages));
    showDots();
}

static void deleteEvent(lv_event_t *) { pages = nullptr; }

static void tileEvent(lv_event_t *e)
{
    const TileInfo *tile = static_cast<const TileInfo *>(lv_event_get_user_data(e));
    ScreenManagerShow(tile->screen);
}

void HomeScreenCreate(lv_obj_t *parent)
{
    ThemeApplyScreen(parent);
    ThemeCreateStatusBar(parent);

    pages = lv_tileview_create(parent);
    lv_obj_remove_style_all(pages);
    lv_obj_set_pos(pages, 0, 28);
    lv_obj_set_size(pages, 320, 212);
    lv_obj_set_scrollbar_mode(pages, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(pages, pageEvent, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(pages, deleteEvent, LV_EVENT_DELETE, nullptr);
    lv_obj_t *pageObjects[pageCount];
    for (int i = 0; i < pageCount; i++) {
        int directions = (i > 0 ? LV_DIR_LEFT : 0) | (i + 1 < pageCount ? LV_DIR_RIGHT : 0);
        pageObjects[i] = lv_tileview_add_tile(pages, i, 0, (lv_dir_t)directions);
        // Not lv_obj_remove_style_all: that would also remove the page's position.
        lv_obj_set_style_bg_opa(pageObjects[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(pageObjects[i], 0, 0);
        lv_obj_set_style_pad_all(pageObjects[i], 0, 0);
    }

    for (int i = 0; i < tileCount; i++) {
        int slot = i % perPage;
        lv_obj_t *tile = lv_button_create(pageObjects[i / perPage]);
        lv_obj_set_size(tile, 72, 81);
        lv_obj_set_pos(tile, 7 + (slot % 4) * 78, 7 + (slot / 4) * 87);
        lv_obj_set_style_pad_all(tile, 0, 0);
        lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(tile, TDECK_PANEL, 0);
        lv_obj_set_style_border_color(tile, TDECK_ACCENT, 0);
        lv_obj_set_style_border_opa(tile, LV_OPA_60, 0);
        lv_obj_set_style_border_width(tile, 1, 0);
        lv_obj_set_style_radius(tile, 7, 0);
        lv_obj_set_style_shadow_width(tile, 0, 0);
        lv_obj_set_style_border_width(tile, 2, LV_STATE_FOCUSED);
        lv_obj_set_style_border_opa(tile, LV_OPA_COVER, LV_STATE_FOCUSED);

        lv_obj_t *icon = lv_line_create(tile);
        lv_line_set_points(icon, tiles[i].path, tiles[i].points);
        lv_obj_set_style_line_color(icon, TDECK_ACCENT, 0);
        lv_obj_set_style_line_width(icon, 2, 0);
        lv_obj_set_style_line_rounded(icon, true, 0);
        lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 10);

        lv_obj_t *label = lv_label_create(tile);
        lv_label_set_text(label, tiles[i].label);
        lv_obj_set_style_text_color(label, lv_color_hex(0xE2F3F4), 0);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
        lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, -9);
        lv_obj_add_event_cb(tile, tileEvent, LV_EVENT_CLICKED, (void *)&tiles[i]);
    }

    for (int i = 0; i < pageCount; i++) {
        lv_obj_t *dot = dots[i] = lv_obj_create(parent);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 6, 6);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, TDECK_ACCENT, 0);
        lv_obj_align(dot, LV_ALIGN_BOTTOM_MID, i * 14 - (pageCount - 1) * 7, -8);
    }
    lv_obj_update_layout(pages);
    lv_tileview_set_tile_by_index(pages, page, 0, LV_ANIM_OFF);
    showDots();
}

void HomeScreenMovePage(int direction)
{
    int next = page + direction;
    if (pages == nullptr || next < 0 || next >= pageCount) return;
    lv_tileview_set_tile_by_index(pages, next, 0, LV_ANIM_ON);
}
