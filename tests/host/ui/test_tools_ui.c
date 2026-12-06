#include "lvgl.h"
#include "presentation/ui_theme.h"
#include "presentation/ui_tools.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

// 工具箱页面:列表 3 项、秒表(开始/暂停/清零/睡眠冻结)、日历月视图
// (今天高亮、翻月)、世界时钟(5 城市固定时区换算)与 60 次开关的内存稳定。
// 固定 time() 让日历/世界时钟的期望值确定(2026-09-14 10:42 UTC)。
static uint16_t buffer[240 * 20];
static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    (void)area; (void)pixels; lv_display_flush_ready(display);
}
time_t time(time_t *result) {
    const time_t fixed = 1789382520;  // 2026-09-14 10:42:00 UTC
    if (result) *result = fixed;
    return fixed;
}
static unsigned exits;
static void exited(void *user) { (void)user; ++exits; }
static void step(uint32_t ms) { lv_tick_inc(ms); lv_timer_handler(); }
static void key(ui_tools_key_t k) { ui_tools_key(k); step(40); }

static unsigned count_font(lv_obj_t *o, const lv_font_t *font) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    unsigned count = lv_obj_check_type(o, &lv_label_class) &&
                     lv_obj_get_style_text_font(o, 0) == font;
    for (unsigned i = 0; i < lv_obj_get_child_count(o); ++i)
        count += count_font(lv_obj_get_child(o, i), font);
    return count;
}
static void collect_font(lv_obj_t *o, const lv_font_t *font, lv_obj_t **out, unsigned max, unsigned *n) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(o, &lv_label_class) && lv_obj_get_style_text_font(o, 0) == font &&
        *n < max) out[(*n)++] = o;
    for (unsigned i = 0; i < lv_obj_get_child_count(o); ++i)
        collect_font(lv_obj_get_child(o, i), font, out, max, n);
}
static bool has_text(lv_obj_t *o, const char *needle) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return false;
    if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), needle)) return true;
    for (unsigned i = 0; i < lv_obj_get_child_count(o); ++i)
        if (has_text(lv_obj_get_child(o, i), needle)) return true;
    return false;
}
static bool accent(lv_obj_t *o) {
    lv_color_t color = lv_obj_get_style_text_color(o, 0);
    return color.red == 0x35 && color.green == 0xE0 && color.blue == 0x7E;
}
static void check_bounds(lv_obj_t *o) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(o, &lv_label_class)) {
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        if (a.x1 < 0 || a.y1 < 0 || a.x2 >= 240 || a.y2 >= 320)
            fprintf(stderr, "label outside screen: %s\n", lv_label_get_text(o));
        assert(a.x1 >= 0 && a.y1 >= 0 && a.x2 < 240 && a.y2 < 320);
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(o); ++i) check_bounds(lv_obj_get_child(o, i));
}
static unsigned list_items(void) {
    // 列表页:标题 + 3 个工具名都用标题字体;标题文案单独排除。
    unsigned n = count_font(lv_screen_active(), &ui_font_title);
    return has_text(lv_screen_active(), UI_TOOLS_TITLE) ? n - 1 : n;
}

static void test_stopwatch(void) {
    key(UI_TOOLS_KEY_OK);
    lv_obj_t *screen = lv_screen_active();
    lv_obj_t *big[8];
    unsigned n = 0;
    collect_font(screen, &lv_font_montserrat_28, big, 8, &n);
    assert(n == 1);
    assert(!strcmp(lv_label_get_text(big[0]), "00:00.00"));
    assert(has_text(screen, "\xE6\x9C\xAA\xE5\xBC\x80\xE5\xA7\x8B"));  // 未开始
    key(UI_TOOLS_KEY_OK);  // 开始
    step(2500);
    assert(!strcmp(lv_label_get_text(big[0]), "00:02.50"));
    assert(has_text(screen, "\xE8\xBF\x90\xE8\xA1\x8C\xE4\xB8\xAD"));  // 运行中
    key(UI_TOOLS_KEY_OK);  // 暂停(+40ms)
    assert(!strcmp(lv_label_get_text(big[0]), "00:02.54"));
    step(1000);
    assert(!strcmp(lv_label_get_text(big[0]), "00:02.54"));
    // 睡眠冻结:暂停并丢弃待处理键。
    key(UI_TOOLS_KEY_OK);  // 继续
    step(1000);
    ui_tools_pause_for_sleep();
    step(3000);
    assert(!strcmp(lv_label_get_text(big[0]), "00:03.54"));
    key(UI_TOOLS_KEY_UP);  // 清零
    assert(!strcmp(lv_label_get_text(big[0]), "00:00.00"));
    assert(has_text(screen, "\xE6\x9C\xAA\xE5\xBC\x80\xE5\xA7\x8B"));
    check_bounds(screen);
    key(UI_TOOLS_KEY_BACK);
    assert(ui_tools_is_active() && list_items() == 3);
}

static void test_calendar(void) {
    key(UI_TOOLS_KEY_DOWN);  // 选中日历
    key(UI_TOOLS_KEY_OK);
    lv_obj_t *screen = lv_screen_active();
    assert(has_text(screen, "2026\xE5\xB9\xB4" "09\xE6\x9C\x88"));  // 2026年09月
    const lv_font_t *grid_font = &lv_font_montserrat_14;
    lv_obj_t *cells[64];
    unsigned n = 0;
    collect_font(screen, grid_font, cells, 64, &n);
    assert(n == 42);
    // 2026-09-01 是周二:前两格为空,第 3 格是 1 号;9 月 30 天,14 号高亮。
    assert(!strcmp(lv_label_get_text(cells[0]), "") && !strcmp(lv_label_get_text(cells[1]), ""));
    assert(!strcmp(lv_label_get_text(cells[2]), "1"));
    assert(!strcmp(lv_label_get_text(cells[31]), "30"));
    assert(!strcmp(lv_label_get_text(cells[32]), ""));
    assert(!strcmp(lv_label_get_text(cells[15]), "14") && accent(cells[15]));
    assert(!accent(cells[14]));
    key(UI_TOOLS_KEY_UP);   // 上翻月:2026-08
    assert(has_text(screen, "2026\xE5\xB9\xB4" "08\xE6\x9C\x88"));
    n = 0;
    collect_font(screen, grid_font, cells, 64, &n);
    assert(n == 42 && !strcmp(lv_label_get_text(cells[6]), "1"));  // 8/1 周六
    key(UI_TOOLS_KEY_DOWN);  // 09
    key(UI_TOOLS_KEY_DOWN);  // 10
    assert(has_text(screen, "2026\xE5\xB9\xB4" "10\xE6\x9C\x88"));
    n = 0;
    collect_font(screen, grid_font, cells, 64, &n);
    assert(n == 42 && !strcmp(lv_label_get_text(cells[4]), "1"));  // 10/1 周四
    key(UI_TOOLS_KEY_OK);   // 回到今天
    assert(has_text(screen, "2026\xE5\xB9\xB4" "09\xE6\x9C\x88"));
    check_bounds(screen);
    key(UI_TOOLS_KEY_BACK);
    assert(ui_tools_is_active() && list_items() == 3);
}

static void test_world_clock(void) {
    key(UI_TOOLS_KEY_DOWN);  // 选中世界时钟(日历返回后选择项停在日历)
    key(UI_TOOLS_KEY_OK);
    lv_obj_t *screen = lv_screen_active();
    static const char *const expected[] = {"18:42", "19:42", "10:42", "05:42", "02:42"};
    const char *const names[] = {"\xE5\x8C\x97\xE4\xBA\xAC", "\xE4\xB8\x9C\xE4\xBA\xAC",
        "\xE4\xBC\xA6\xE6\x95\xA6", "\xE7\xBA\xBD\xE7\xBA\xA6", "\xE6\xB4\x9B\xE6\x9D\x89\xE7\x9F\xB6"};
    lv_obj_t *times[8];
    unsigned n = 0;
    collect_font(screen, &lv_font_montserrat_24, times, 8, &n);
    assert(n == 5);
    for (unsigned i = 0; i < 5; ++i) {
        assert(!strcmp(lv_label_get_text(times[i]), expected[i]));
        assert(has_text(screen, names[i]));
    }
    assert(accent(times[0]));  // 默认选中北京
    key(UI_TOOLS_KEY_UP);      // 上翻回绕到洛杉矶
    n = 0;
    collect_font(screen, &lv_font_montserrat_24, times, 8, &n);
    assert(n == 5 && accent(times[4]) && !accent(times[0]));
    key(UI_TOOLS_KEY_DOWN);    // 回到北京
    n = 0;
    collect_font(screen, &lv_font_montserrat_24, times, 8, &n);
    assert(n == 5 && accent(times[0]));
    key(UI_TOOLS_KEY_OK);      // 确定无操作
    assert(ui_tools_is_active() && count_font(lv_screen_active(), &lv_font_montserrat_24) == 5);
    check_bounds(screen);
    key(UI_TOOLS_KEY_BACK);
    assert(ui_tools_is_active() && list_items() == 3);
}

static void cycle_pages(void) {
    ui_tools_open(exited, NULL);
    key(UI_TOOLS_KEY_OK);   // 秒表
    key(UI_TOOLS_KEY_OK);   // 开始
    step(100);
    key(UI_TOOLS_KEY_BACK);
    key(UI_TOOLS_KEY_DOWN);
    key(UI_TOOLS_KEY_OK);   // 日历
    key(UI_TOOLS_KEY_UP);
    key(UI_TOOLS_KEY_BACK);
    key(UI_TOOLS_KEY_DOWN);
    key(UI_TOOLS_KEY_OK);   // 世界时钟
    key(UI_TOOLS_KEY_DOWN);
    key(UI_TOOLS_KEY_BACK);
    key(UI_TOOLS_KEY_BACK); // 关闭
}

int main(void) {
    lv_init();
    lv_display_t *display = lv_display_create(240, 320);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_obj_t *home = lv_screen_active();
    ui_tools_open(exited, NULL);
    assert(ui_tools_is_active());
    ui_tools_open(exited, NULL);  // 重复打开被忽略
    assert(exits == 0 && list_items() == 3);
    assert(count_font(lv_screen_active(), &ui_font_title) == 4);  // 标题 + 3 项
    ui_tools_key(UI_TOOLS_KEY_BACK);
    step(40);
    assert(!ui_tools_is_active() && exits == 1 && lv_screen_active() == home);
    exits = 0;
    ui_tools_open(exited, NULL);
    test_stopwatch();
    test_calendar();
    test_world_clock();
    key(UI_TOOLS_KEY_BACK);
    assert(!ui_tools_is_active() && exits == 1 && lv_screen_active() == home);
    lv_mem_monitor_t first, last;
    cycle_pages();  // 预热一次,让不同页面的分配空洞先合并
    lv_mem_monitor(&first);
    for (unsigned i = 0; i < 60; ++i) cycle_pages();
    lv_mem_monitor(&last);
    assert(first.free_size == last.free_size);
    assert(lv_mem_test() == LV_RESULT_OK);
    puts("tools navigation: list, stopwatch, calendar, world clock and page cycles passed");
    return 0;
}
