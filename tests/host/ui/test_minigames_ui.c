#include "lvgl.h"
#include "presentation/ui_minigames.h"
#include "presentation/ui_minigames_text.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

// 「更多游戏」合集页的真实页面外壳 + 真实服务层逻辑:
// 列表页导航、10 个游戏页进入/开始/返回、结束浮层、退出回调与内存稳定。
static uint16_t buffer[240 * 20];
static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    (void)area; (void)pixels; lv_display_flush_ready(display);
}
static unsigned exits, results;
static void exited(void *user) { (void)user; ++exits; }
static void result(int score, void *user) { (void)user; assert(score >= 0); ++results; }
static bool has(lv_obj_t *object, const char *text) {
    if (lv_obj_has_flag(object, LV_OBJ_FLAG_HIDDEN)) return false;
    if (lv_obj_check_type(object, &lv_label_class) && !strcmp(lv_label_get_text(object), text)) return true;
    for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i)
        if (has(lv_obj_get_child(object, i), text)) return true;
    return false;
}
static void step(uint32_t ms) { lv_tick_inc(ms); lv_timer_handler(); }
static void key(ui_mg_key_t k) { ui_minigames_key(k); step(20); }

static const char *const titles[] = {
    MG_T_TETRIS, MG_T_BREAKOUT, MG_T_MINES, MG_T_GOMOKU, MG_T_MEMORY,
    MG_T_WHACK, MG_T_SHOOTER, MG_T_SOKOBAN, MG_T_PUZZLE, MG_T_TICTACTOE,
};

int main(void) {
    lv_init();
    lv_display_t *display = lv_display_create(240, 320);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer, NULL, sizeof buffer, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_obj_t *home = lv_screen_active();
    ui_minigames_set_result_cb(result, NULL);
    ui_minigames_open(0, exited, NULL);
    assert(ui_minigames_is_active());
    step(20);
    assert(has(lv_screen_active(), MG_T_LIST_TITLE));
    assert(has(lv_screen_active(), MG_T_TETRIS));
    lv_refr_now(NULL);
    // 列表选择 + 进入五子棋
    key(UI_MG_KEY_DOWN);
    key(UI_MG_KEY_DOWN);
    key(UI_MG_KEY_DOWN);
    key(UI_MG_KEY_OK);
    assert(!has(lv_screen_active(), MG_T_LIST_TITLE) && has(lv_screen_active(), MG_T_GOMOKU));
    assert(has(lv_screen_active(), MG_T_READY));
    key(UI_MG_KEY_OK);
    assert(!has(lv_screen_active(), MG_T_READY));
    key(UI_MG_KEY_RIGHT);
    key(UI_MG_KEY_OK);   // 落子,人机各一步
    assert(results == 0);
    lv_refr_now(NULL);
    key(UI_MG_KEY_BACK); // 长按确定返回列表,不算退出
    assert(has(lv_screen_active(), MG_T_LIST_TITLE) && exits == 0);
    key(UI_MG_KEY_BACK); // 列表里长按确定退出合集
    assert(!ui_minigames_is_active() && exits == 1 && lv_screen_active() == home);
    // 逐个进入 10 个游戏:标题正确、能开始、长按返回列表
    for (unsigned i = 0; i < 10; ++i) {
        ui_minigames_open(0, exited, NULL);
        step(20);
        for (unsigned k = 0; k < i; ++k) key(UI_MG_KEY_DOWN);
        key(UI_MG_KEY_OK);
        step(40);
        assert(has(lv_screen_active(), titles[i]) && has(lv_screen_active(), MG_T_READY));
        key(UI_MG_KEY_OK);
        step(300);
        key(UI_MG_KEY_BACK);
        assert(has(lv_screen_active(), MG_T_LIST_TITLE));
        key(UI_MG_KEY_BACK);
        assert(!ui_minigames_is_active() && exits == i + 2);
    }
    // 终局浮层:预览钩子只切到结束画面,不重复上报得分
    ui_minigames_open(12, exited, NULL);
    step(20);
    key(UI_MG_KEY_OK);   // 俄罗斯方块
    assert(has(lv_screen_active(), MG_T_TETRIS));
    key(UI_MG_KEY_OK);
    ui_minigames_preview_finish(120);
    step(20);
    assert(has(lv_screen_active(), MG_T_OVER) && results == 0);
    key(UI_MG_KEY_OK);   // 重开
    assert(!has(lv_screen_active(), MG_T_OVER));
    // 深睡冻结
    ui_minigames_pause_for_sleep();
    assert(has(lv_screen_active(), MG_T_PAUSED));
    key(UI_MG_KEY_BACK);
    key(UI_MG_KEY_BACK);
    assert(!ui_minigames_is_active());
    // 真实结束:打地鼠 30 秒倒计时归零,得分回调只触发一次
    unsigned results_before = results;
    ui_minigames_open(0, exited, NULL);
    step(20);
    for (unsigned k = 0; k < 5; ++k) key(UI_MG_KEY_DOWN);
    key(UI_MG_KEY_OK);
    assert(has(lv_screen_active(), MG_T_WHACK));
    key(UI_MG_KEY_OK);
    for (unsigned i = 0; i < 1520 && results == results_before; ++i) step(60);
    assert(results == results_before + 1 && has(lv_screen_active(), MG_T_OVER));
    for (unsigned i = 0; i < 5; ++i) step(60);
    assert(results == results_before + 1);
    key(UI_MG_KEY_BACK);
    key(UI_MG_KEY_BACK);
    assert(!ui_minigames_is_active());
    // 反复开关的内存稳定
    lv_mem_monitor_t before, after;
    lv_mem_monitor(&before);
    for (unsigned i = 0; i < 30; ++i) {
        ui_minigames_open(1, exited, NULL);
        step(20);
        key(UI_MG_KEY_OK);
        step(40);
        key(UI_MG_KEY_BACK);
        key(UI_MG_KEY_BACK);
    }
    lv_mem_monitor(&after);
    assert(before.free_size == after.free_size);
    assert(lv_mem_test() == LV_RESULT_OK);
    puts("minigames navigation: list + 10 games passed");
    return 0;
}
