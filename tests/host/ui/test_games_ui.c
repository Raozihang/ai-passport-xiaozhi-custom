#include "lvgl.h"
#include "presentation/ui_games.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

// 2048 / 贪吃蛇页面:真实服务逻辑 + 生产页面外壳。验证开始/暂停/继续/结束/
// 重开/返回、最高分显示、双字体方块数字、睡眠冻结以及 100 次开关的内存稳定。
static uint16_t buffer[240 * 20];
static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    (void)area; (void)pixels; lv_display_flush_ready(display);
}
static unsigned exits, results;
static void exited(void *user) { (void)user; ++exits; }
static void result(int score, void *user) { (void)user; assert(score >= 0); ++results; }
static bool has(lv_obj_t *o, const char *text) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return false;
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text)) return true;
    for (unsigned i = 0; i < lv_obj_get_child_count(o); ++i)
        if (has(lv_obj_get_child(o, i), text)) return true;
    return false;
}
static bool has_text(lv_obj_t *o, const char *needle) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return false;
    if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), needle)) return true;
    for (unsigned i = 0; i < lv_obj_get_child_count(o); ++i)
        if (has_text(lv_obj_get_child(o, i), needle)) return true;
    return false;
}
// 2048 的 2/4 数字方块必须用 montserrat_24 渲染。
static unsigned number_tiles(lv_obj_t *o) {
    unsigned count = 0;
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    if (lv_obj_check_type(o, &lv_label_class) && lv_obj_get_style_text_font(o, 0) == &lv_font_montserrat_24) {
        const char *text = lv_label_get_text(o);
        if (!strcmp(text, "2") || !strcmp(text, "4")) ++count;
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(o); ++i) count += number_tiles(lv_obj_get_child(o, i));
    return count;
}
static void step(uint32_t ms) {
    lv_tick_inc(ms);
    lv_timer_handler();
}
static void key(ui_games_key_t k) {
    ui_games_key(k);
    step(20);
}
static void test_snake(void) {
    ui_games_open(UI_GAMES_SNAKE, 12, exited, NULL);
    assert(ui_games_is_active());
    step(20);
    assert(has(lv_screen_active(), "开始游戏"));
    assert(has_text(lv_screen_active(), "本局 0") && has_text(lv_screen_active(), "最好 12"));
    key(UI_GAMES_KEY_OK);
    assert(!has(lv_screen_active(), "开始游戏"));
    // 开局向右自动前进:6 步后撞墙结束,结果回调只触发一次。
    for (unsigned i = 0; i < 8; ++i) step(300);
    assert(results == 1 && has(lv_screen_active(), "游戏结束"));
    assert(has_text(lv_screen_active(), "确定再来一局"));
    for (unsigned i = 0; i < 3; ++i) step(300);
    assert(results == 1);
    // 结束后确定键重开;确定键暂停/继续。
    key(UI_GAMES_KEY_OK);
    assert(!has(lv_screen_active(), "游戏结束"));
    key(UI_GAMES_KEY_OK);
    assert(has(lv_screen_active(), "已暂停"));
    for (unsigned i = 0; i < 5; ++i) step(300);
    assert(has(lv_screen_active(), "已暂停"));
    key(UI_GAMES_KEY_OK);
    assert(!has(lv_screen_active(), "已暂停"));
    // 睡眠冻结:深睡前自动暂停。
    ui_games_pause_for_sleep();
    assert(has(lv_screen_active(), "已暂停"));
    key(UI_GAMES_KEY_BACK);
    assert(exits == 1 && !ui_games_is_active());
}
static void test_2048(void) {
    ui_games_open(UI_GAMES_2048, 0, exited, NULL);
    assert(ui_games_is_active());
    step(20);
    assert(has_text(lv_screen_active(), "本局 0"));
    assert(number_tiles(lv_screen_active()) == 2);
    for (unsigned i = 0; i < 4; ++i) {
        key(UI_GAMES_KEY_UP); key(UI_GAMES_KEY_DOWN);
        key(UI_GAMES_KEY_LEFT); key(UI_GAMES_KEY_RIGHT);
    }
    assert(ui_games_is_active());
    key(UI_GAMES_KEY_OK);  // 重开
    assert(has_text(lv_screen_active(), "本局 0") && number_tiles(lv_screen_active()) == 2);
    // 无路可走的终局页与得分显示。
    ui_games_preview_finish(128);
    assert(has(lv_screen_active(), "无路可走") && has_text(lv_screen_active(), "本局 128 分"));
    key(UI_GAMES_KEY_OK);
    assert(!has(lv_screen_active(), "无路可走"));
    key(UI_GAMES_KEY_BACK);
    assert(exits == 2 && !ui_games_is_active());
}
static void test_memory_cycles(void) {
    lv_mem_monitor_t before, after;
    lv_mem_monitor(&before);
    for (unsigned i = 0; i < 100; ++i) {
        ui_games_open(UI_GAMES_SNAKE, 3, exited, NULL);
        key(UI_GAMES_KEY_OK);
        key(UI_GAMES_KEY_BACK);
        ui_games_open(UI_GAMES_2048, 3, exited, NULL);
        key(UI_GAMES_KEY_UP);
        key(UI_GAMES_KEY_BACK);
    }
    lv_mem_monitor(&after);
    assert(before.free_size == after.free_size);
    assert(lv_mem_test() == LV_RESULT_OK);
}
int main(void) {
    lv_init();
    lv_display_t *display = lv_display_create(240, 320);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_obj_t *home = lv_screen_active();
    ui_games_set_result_cb(result, NULL);
    test_snake();
    assert(lv_screen_active() == home);
    test_2048();
    assert(lv_screen_active() == home);
    test_memory_cycles();
    assert(exits == 202);
    assert(lv_screen_active() == home);
    puts("games UI: snake ready/run/over/restart/pause, 2048 tiles/restart/over, sleep freeze and 100 cycles passed");
    return 0;
}
