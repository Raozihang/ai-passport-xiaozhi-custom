// Companion home + application grid native test.
// Production ui_home.c/ui_skin.c with the same fonts as the firmware; a fixed
// clock keeps the status bar deterministic.
#include "presentation/ui_home.h"
#include "lvgl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static uint16_t framebuffer[240 * 320];
static uint16_t draw_buffer[240 * 20];

// Preview/test only: deterministic status-bar time.
time_t time(time_t *result) {
    const time_t fixed = 1789382520; /* 10:42 */
    if (result) *result = fixed;
    return fixed;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    const uint16_t *source = (uint16_t *)pixels;
    for (int y = area->y1; y <= area->y2; ++y)
        for (int x = area->x1; x <= area->x2; ++x) {
            assert(x >= 0 && x < 240 && y >= 0 && y < 320);
            framebuffer[y * 240 + x] = *source++;
        }
    lv_display_flush_ready(display);
}

static void pump(void) {
    lv_tick_inc(50);
    lv_timer_handler();
    lv_refr_now(NULL);
}

static ui_home_action_t press(ui_play_key_t key) {
    ui_home_action_t action = ui_home_key(key);
    pump();
    return action;
}

static ui_home_action_t media_press(ui_play_key_t key, unsigned *index) {
    ui_home_action_t action = ui_home_media_key(key, index);
    pump();
    return action;
}

static void grid_select(unsigned target) {
    for (unsigned guard = 0; guard < 40 && ui_home_selection() != target; ++guard) {
        unsigned cur = ui_home_selection(), row = cur / 4, col = cur % 4;
        unsigned trow = target / 4, tcol = target % 4;
        if (row != trow) {
            if (trow == 2 && col > 1) (void)press(UI_PLAY_UP_DOUBLE);
            else (void)press(UI_PLAY_DOWN);
        } else if (col != tcol) (void)press(UI_PLAY_DOWN_DOUBLE);
        else break;
    }
    assert(ui_home_selection() == target);
}

static void check_label_bounds(lv_obj_t *object) {
    if (lv_obj_has_flag(object, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(object, &lv_label_class)) {
        lv_area_t area;
        lv_obj_get_coords(object, &area);
        assert(area.x1 >= 0 && area.y1 >= 0 && area.x2 < 240 && area.y2 < 320);
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i)
        check_label_bounds(lv_obj_get_child(object, i));
}

int main(void) {
    lv_init();
    lv_display_t *display = lv_display_create(240, 320);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);

    assert(ui_home_open());
    assert(ui_home_is_active());
    assert(ui_home_page() == 0);
    assert(ui_home_selection() == 0);
    assert(ui_home_mood() == 0);
    assert(ui_home_object_count() < 24);
    ui_home_set_battery(86, 5);
    ui_home_set_network(true);
    ui_home_set_network(true); /* idempotent */
    pump();
    check_label_bounds(lv_screen_active());

    // Heart page: DOWN flips to the grid, UP cycles XiaoZhi states, OK talks.
    assert(press(UI_PLAY_OK) == UI_HOME_XIAOZHI);
    assert(press(UI_PLAY_UP) == UI_HOME_NONE && ui_home_mood() == 1);
    check_label_bounds(lv_screen_active());
    assert(press(UI_PLAY_UP) == UI_HOME_NONE && ui_home_mood() == 2);
    assert(press(UI_PLAY_UP) == UI_HOME_NONE && ui_home_mood() == 3);
    check_label_bounds(lv_screen_active());
    assert(press(UI_PLAY_UP) == UI_HOME_NONE && ui_home_mood() == 0);
    assert(press(UI_PLAY_BACK) == UI_HOME_NONE && ui_home_page() == 0);
    assert(press(UI_PLAY_DOWN) == UI_HOME_NONE && ui_home_page() == 1);
    assert(ui_home_is_active());
    check_label_bounds(lv_screen_active());
    // Grid page: UP returns to the heart page (row 0) or moves up a row.
    assert(press(UI_PLAY_DOWN) == UI_HOME_NONE && ui_home_selection() == 4);
    assert(press(UI_PLAY_UP) == UI_HOME_NONE && ui_home_selection() == 0);
    assert(press(UI_PLAY_DOWN_DOUBLE) == UI_HOME_NONE && ui_home_selection() == 1);
    assert(press(UI_PLAY_UP_DOUBLE) == UI_HOME_NONE && ui_home_selection() == 0);
    assert(press(UI_PLAY_UP_DOUBLE) == UI_HOME_NONE && ui_home_selection() == 3);
    assert(press(UI_PLAY_DOWN) == UI_HOME_NONE && ui_home_selection() == 7);
    assert(press(UI_PLAY_DOWN) == UI_HOME_NONE && ui_home_selection() == 10);
    assert(press(UI_PLAY_UP) == UI_HOME_NONE && ui_home_selection() == 6);
    assert(press(UI_PLAY_UP) == UI_HOME_NONE && ui_home_selection() == 2);
    // Tenth tile: the own-AP WiFi advertisement mode entry.
    grid_select(9);
    assert(press(UI_PLAY_OK) == UI_HOME_ADS);
    assert(press(UI_PLAY_BACK) == UI_HOME_NONE);
    assert(press(UI_PLAY_UP) == UI_HOME_NONE && ui_home_page() == 0);

    // Settings page: enter from the grid, leave with OK back to the grid page.
    assert(press(UI_PLAY_DOWN) == UI_HOME_NONE && ui_home_page() == 1);
    grid_select(6);
    assert(press(UI_PLAY_OK) == UI_HOME_NONE);
    assert(!ui_home_is_active());
    check_label_bounds(lv_screen_active());
    assert(press(UI_PLAY_OK) == UI_HOME_NONE);
    assert(ui_home_is_active());
    assert(ui_home_page() == 1);
    // About page, leave with a long confirm.
    grid_select(8);
    assert(press(UI_PLAY_OK) == UI_HOME_NONE);
    assert(!ui_home_is_active());
    assert(press(UI_PLAY_BACK) == UI_HOME_NONE);
    assert(ui_home_is_active() && ui_home_page() == 1);

    // 游戏 tile: opens the existing plays menu; 工具 tile: opens the toolbox.
    grid_select(3);
    assert(press(UI_PLAY_OK) == UI_HOME_PLAYS);
    assert(ui_home_is_active() && ui_home_page() == 1);
    grid_select(10);
    assert(press(UI_PLAY_OK) == UI_HOME_TOOLS);
    assert(ui_home_is_active() && ui_home_page() == 1);
    // Placeholder tile (天气) shows a notice and never leaves the page.
    grid_select(7);
    assert(press(UI_PLAY_OK) == UI_HOME_NONE);
    assert(ui_home_is_active() && ui_home_page() == 1);
    lv_tick_inc(2000);
    lv_timer_handler();
    assert(ui_home_is_active());

    // External page contract: the app worker opens these.
    grid_select(0);
    assert(press(UI_PLAY_OK) == UI_HOME_XIAOZHI);
    grid_select(1);
    assert(press(UI_PLAY_OK) == UI_HOME_CARD);
    grid_select(2);
    assert(press(UI_PLAY_OK) == UI_HOME_VOCAB);

    // City radio page: the app supplies the preset catalog, up/down wraps and
    // scrolls a 6-row window, OK reports the station index, long OK exits.
    static const char *const radio_names[] = {"电台一", "电台二", "电台三", "电台四",
                                              "电台五", "电台六", "电台七", "电台八", "电台九"};
    grid_select(4);
    assert(press(UI_PLAY_OK) == UI_HOME_RADIO);
    ui_home_radio_open(radio_names, 9);
    pump();
    assert(ui_home_media_active() && !ui_home_music_active());
    assert(ui_home_page() == 1);
    unsigned index = 99;
    assert(media_press(UI_PLAY_UP, &index) == UI_HOME_NONE && ui_home_media_selection() == 8);
    assert(media_press(UI_PLAY_DOWN, &index) == UI_HOME_NONE && ui_home_media_selection() == 0);
    for (unsigned i = 0; i < 7; i++) assert(media_press(UI_PLAY_DOWN, &index) == UI_HOME_NONE);
    assert(ui_home_media_selection() == 7);
    assert(media_press(UI_PLAY_OK, &index) == UI_HOME_MEDIA_PLAY_RADIO && index == 7);
    assert(media_press(UI_PLAY_BACK, &index) == UI_HOME_MEDIA_EXIT);
    ui_home_media_close();
    ui_home_show_grid();
    assert(!ui_home_media_active() && ui_home_page() == 1 && ui_home_is_active());
    check_label_bounds(lv_screen_active());

    // My music page: every request state is reachable, errors offer retry and
    // a ready list reports the track index for playback.
    static const char *const music_titles[] = {"歌一", "歌二", "歌三"};
    grid_select(5);
    assert(press(UI_PLAY_OK) == UI_HOME_MUSIC);
    ui_home_music_open();
    pump();
    assert(ui_home_music_active() && ui_home_media_state() == MEDIA_STATE_LOADING);
    assert(media_press(UI_PLAY_OK, &index) == UI_HOME_NONE);
    ui_home_music_update(MEDIA_STATE_EMPTY, NULL, 0);
    assert(media_press(UI_PLAY_OK, &index) == UI_HOME_NONE);
    assert(media_press(UI_PLAY_DOWN, &index) == UI_HOME_NONE);
    ui_home_music_update(MEDIA_STATE_NET_ERROR, NULL, 0);
    assert(media_press(UI_PLAY_OK, &index) == UI_HOME_MEDIA_RETRY);
    ui_home_music_update(MEDIA_STATE_HTTP_ERROR, NULL, 0);
    assert(media_press(UI_PLAY_OK, &index) == UI_HOME_MEDIA_RETRY);
    ui_home_music_update(MEDIA_STATE_READY, music_titles, 3);
    assert(ui_home_media_state() == MEDIA_STATE_READY);
    assert(media_press(UI_PLAY_UP, &index) == UI_HOME_NONE && ui_home_media_selection() == 2);
    assert(media_press(UI_PLAY_DOWN, &index) == UI_HOME_NONE && ui_home_media_selection() == 0);
    assert(media_press(UI_PLAY_DOWN, &index) == UI_HOME_NONE && ui_home_media_selection() == 1);
    assert(media_press(UI_PLAY_OK, &index) == UI_HOME_MEDIA_PLAY_MUSIC && index == 1);
    assert(media_press(UI_PLAY_BACK, &index) == UI_HOME_MEDIA_EXIT);
    ui_home_media_close();
    // Emptying the list while the page is hidden must not touch stale titles.
    ui_home_music_update(MEDIA_STATE_EMPTY, NULL, 0);
    ui_home_show();
    assert(ui_home_page() == 0 && ui_home_is_active());
    assert(press(UI_PLAY_DOWN) == UI_HOME_NONE && ui_home_page() == 1);

    // Long confirm returns from the grid to the heart page.
    assert(press(UI_PLAY_BACK) == UI_HOME_NONE);
    assert(ui_home_page() == 0);
    check_label_bounds(lv_screen_active());

    lv_mem_monitor_t before, after;
    lv_mem_monitor(&before);
    ui_home_close();
    assert(!ui_home_is_active());
    lv_tick_inc(100);
    lv_timer_handler();
    lv_mem_monitor(&after);
    // The media screens created above must be gone again. Largest-block size is
    // layout-dependent, so check total free memory; the open/close cycles below
    // additionally pin one full cycle to the same heap state.
    assert(after.free_size + 1024 >= before.free_size);
    assert(lv_mem_test() == LV_RESULT_OK);

    // A second open/close cycle must return to the same heap state (the blank
    // fallback screen created by close is reused, not leaked).
    lv_mem_monitor_t first, second;
    assert(ui_home_open());
    ui_home_close();
    lv_mem_monitor(&first);
    assert(ui_home_open());
    ui_home_close();
    lv_mem_monitor(&second);
    assert(first.free_size == second.free_size);
    assert(after.free_size + 512 >= first.free_size);
    puts("home_ui: pages, navigation, expressions, info pages, external actions and heap reuse passed");
    return 0;
}
