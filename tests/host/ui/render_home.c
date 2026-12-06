// Offscreen renders of the companion home for visual review: PPM frames are
// converted to PNG outside the repository.
#include "presentation/ui_home.h"
#include "lvgl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static uint16_t framebuffer[240 * 320];
static uint16_t draw_buffer[240 * 20];
static const char *output_dir;

time_t time(time_t *result) {
    const time_t fixed = 1789382520; /* 10:42 */
    if (result) *result = fixed;
    return fixed;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    const uint16_t *source = (uint16_t *)pixels;
    for (int y = area->y1; y <= area->y2; ++y)
        for (int x = area->x1; x <= area->x2; ++x) framebuffer[y * 240 + x] = *source++;
    lv_display_flush_ready(display);
}

static void pump(void) {
    lv_tick_inc(40);
    lv_timer_handler();
    lv_refr_now(NULL);
}

static void settle(unsigned ms) {
    for (unsigned elapsed = 0; elapsed < ms; elapsed += 40) {
        lv_tick_inc(40);
        lv_timer_handler();
    }
    lv_refr_now(NULL);
}

static void screenshot(const char *name) {
    settle(40);
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.ppm", output_dir, name);
    FILE *file = fopen(path, "wb");
    assert(file);
    fprintf(file, "P6\n240 320\n255\n");
    for (unsigned i = 0; i < 240 * 320; ++i) {
        uint16_t c = framebuffer[i];
        uint8_t rgb[] = {((c >> 11) & 31) * 255 / 31, ((c >> 5) & 63) * 255 / 63,
                         (c & 31) * 255 / 31};
        fwrite(rgb, 1, sizeof(rgb), file);
    }
    fclose(file);
    lv_mem_monitor_t memory;
    lv_mem_monitor(&memory);
    printf("%s: used=%zu peak=%zu pool=%zu largest=%zu\n", name,
           memory.total_size - memory.free_size, memory.max_used, memory.total_size,
           memory.free_biggest_size);
    assert(lv_mem_test() == LV_RESULT_OK);
}

static void grid_select(unsigned target) {
    for (unsigned guard = 0; guard < 40 && ui_home_selection() != target; ++guard) {
        unsigned cur = ui_home_selection(), row = cur / 4, col = cur % 4;
        unsigned trow = target / 4, tcol = target % 4;
        if (row != trow) {
            if (trow == 2 && col > 1) ui_home_key(UI_PLAY_UP_DOUBLE);
            else ui_home_key(UI_PLAY_DOWN);
        } else if (col != tcol) ui_home_key(UI_PLAY_DOWN_DOUBLE);
        else break;
    }
    assert(ui_home_selection() == target);
    pump();
}

int main(int argc, char **argv) {
    assert(argc == 2);
    output_dir = argv[1];
    lv_init();
    lv_display_t *display = lv_display_create(240, 320);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);

    assert(ui_home_open());
    ui_home_set_battery(86, 5);
    ui_home_set_network(true);
    {
        lv_mem_monitor_t memory;
        lv_mem_monitor(&memory);
        printf("after-open: used=%zu peak=%zu pool=%zu largest=%zu objects=%u\n",
               memory.total_size - memory.free_size, memory.max_used, memory.total_size,
               memory.free_biggest_size, ui_home_object_count());
    }
    screenshot("home-heart");

    ui_home_key(UI_PLAY_UP); /* listening / blink expression */
    settle(1600);            /* let the state toast auto-hide */
    screenshot("home-heart-listening");

    ui_home_key(UI_PLAY_UP); /* thinking */
    settle(1600);
    ui_home_key(UI_PLAY_UP); /* talking */
    settle(1600);
    screenshot("home-heart-talking");

    ui_home_key(UI_PLAY_DOWN); /* app grid page */
    settle(220);
    screenshot("app-grid");

    // City radio list page (built-in presets supplied by the app).
    static const char *const radio_names[] = {
        "北京新闻广播", "北京音乐广播", "北京交通广播", "深圳先锋898", "深圳飞扬971",
        "深圳交通广播", "中国之声", "怀旧音乐广播", "第一财经广播"};
    ui_home_radio_open(radio_names, 9);
    settle(220);
    screenshot("radio-list");
    for (unsigned i = 0; i < 7; i++) ui_home_media_key(UI_PLAY_DOWN, NULL);
    settle(220);
    screenshot("radio-list-page2");

    // My music list page: loading, ready, empty and both failure states.
    static const char *const music_titles[] = {
        "夜空中最亮的星", "晴天", "海阔天空", "小幸运", "起风了",
        "平凡之路", "稻香", "十年", "后来", "消愁"};
    ui_home_show_grid();
    ui_home_music_open();
    ui_home_music_update(MEDIA_STATE_LOADING, NULL, 0);
    settle(220);
    screenshot("music-loading");
    ui_home_music_update(MEDIA_STATE_READY, music_titles, 10);
    settle(220);
    screenshot("music-list");
    ui_home_media_key(UI_PLAY_DOWN, NULL);
    ui_home_media_key(UI_PLAY_DOWN, NULL);
    settle(200);
    screenshot("music-list-selected");
    ui_home_music_update(MEDIA_STATE_EMPTY, NULL, 0);
    settle(200);
    screenshot("music-empty");
    ui_home_music_update(MEDIA_STATE_NET_ERROR, NULL, 0);
    settle(200);
    screenshot("music-net-error");
    ui_home_music_update(MEDIA_STATE_HTTP_ERROR, NULL, 0);
    settle(200);
    screenshot("music-http-error");
    ui_home_media_close();
    ui_home_show_grid();

    grid_select(10); /* toolbox tile focused (11th grid entry) */
    settle(220);
    screenshot("app-grid-tools-focus");

    grid_select(6); /* settings tile focused */
    settle(220);
    screenshot("app-grid-settings-focus");
    ui_home_key(UI_PLAY_OK);
    screenshot("settings");

    ui_home_key(UI_PLAY_OK);
    assert(ui_home_is_active());
    ui_home_close();
    puts("render_home: frames written");
    return 0;
}
