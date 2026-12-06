#include "presentation/ui_tools.h"
#include "presentation/ui_theme.h"
#include "services/tools.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

// 合集页与两个工具共用一套页面外壳;同一时刻只有一个工具打开,静态状态即可。
#define TOOLS_TICK_MS 20
#define CALENDAR_CELLS 42
#define CALENDAR_WEEKDAYS 7
#define CALENDAR_COL_W 32

typedef enum { TOOL_NONE, TOOL_STOPWATCH, TOOL_CALENDAR, TOOL_CLOCK } tools_tool_t;
#define TOOL_COUNT 3

static struct {
    lv_obj_t *screen, *previous;
    tools_tool_t tool;
    unsigned selection;
    stopwatch_t watch;
    uint64_t drawn_elapsed;
    calendar_month_t month, today_month;
    calendar_date_t today;
    lv_obj_t *time_label, *run_label, *month_label;
    int drawn_run_state;  // 0=未开始 1=已暂停 2=运行中;-1 表示尚未绘制
    lv_obj_t *day_labels[CALENDAR_CELLS];
    unsigned clock_selection;
    lv_obj_t *clock_times[WORLD_CLOCK_CITY_COUNT];
    int64_t clock_minute;
    lv_timer_t *timer;
    ui_tools_exit_cb_t exit;
    void *user;
} T;
static atomic_bool running;
static atomic_uint pending_keys;
static const char *const tool_titles[] = {UI_TOOLS_STOPWATCH, UI_TOOLS_CALENDAR, UI_TOOLS_WORLD_CLOCK};

static void tools_list_page(void);
static void stopwatch_page(void);
static void calendar_page(void);
static void world_clock_page(void);

static void tools_close(void) {
    if (!atomic_load(&running)) return;
    atomic_store(&running, false);
    atomic_store(&pending_keys, 0);
    if (T.timer) { lv_timer_delete(T.timer); T.timer = NULL; }
    lv_screen_load(T.previous);
    lv_obj_delete(T.screen);
    T.screen = T.previous = NULL;
    if (T.exit) T.exit(T.user);
}
static void stopwatch_draw_status(void) {
    int state = T.watch.running ? 2 : T.watch.started ? 1 : 0;
    if (state == T.drawn_run_state) return;
    T.drawn_run_state = state;
    const char *text = state == 2 ? "\xE8\xBF\x90\xE8\xA1\x8C\xE4\xB8\xAD"      // 运行中
                     : state == 1 ? "\xE5\xB7\xB2\xE6\x9A\x82\xE5\x81\x9C"        // 已暂停
                     : "\xE6\x9C\xAA\xE5\xBC\x80\xE5\xA7\x8B";                    // 未开始
    lv_label_set_text(T.run_label, text);
    lv_obj_set_style_text_color(T.run_label, lv_color_hex(state == 2 ? UI_ACCENT : UI_MUTED), 0);
}
static void stopwatch_render(void) {
    uint64_t elapsed = stopwatch_elapsed_ms(&T.watch, lv_tick_get());
    if (elapsed != T.drawn_elapsed) {
        char text[9];
        stopwatch_format(elapsed, text);
        lv_label_set_text(T.time_label, text);
        T.drawn_elapsed = elapsed;
    }
    stopwatch_draw_status();
}
static void stopwatch_page(void) {
    lv_obj_clean(T.screen);
    T.tool = TOOL_STOPWATCH;
    T.time_label = T.run_label = NULL;
    stopwatch_init(&T.watch);
    T.drawn_elapsed = UINT64_MAX;
    T.drawn_run_state = -1;
    ui_theme_text(T.screen, UI_TOOLS_STOPWATCH, 14, 4, 140, &ui_font_title, UI_INK);
    T.run_label = ui_theme_text(T.screen, "", 130, 10, 96, &ui_font_caption, UI_MUTED);
    lv_obj_set_style_text_align(T.run_label, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *panel = ui_theme_panel(T.screen, 14, 76, 212, 110, false);
    T.time_label = ui_theme_text(panel, "00:00.00", 6, 34, 200, &lv_font_montserrat_28, UI_INK);
    lv_obj_set_style_text_align(T.time_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *hint = ui_theme_text(T.screen,
        "\xE7\xA1\xAE\xE5\xAE\x9A \xE5\xBC\x80\xE5\xA7\x8B/\xE6\x9A\x82\xE5\x81\x9C  "
        "\xE4\xB8\x8A\xE9\x94\xAE \xE6\xB8\x85\xE9\x9B\xB6\n"
        "\xE9\x95\xBF\xE6\x8C\x89\xE7\xA1\xAE\xE5\xAE\x9A \xE8\xBF\x94\xE5\x9B\x9E",
        12, 232, 216, &ui_font_caption, UI_MUTED);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    stopwatch_render();
}
static void calendar_render(void) {
    char text[32];
    snprintf(text, sizeof text, "%d\xE5\xB9\xB4%02d\xE6\x9C\x88", T.month.year, T.month.month);
    lv_label_set_text(T.month_label, text);
    int first = calendar_weekday(T.month.year, T.month.month, 1);
    int days = calendar_days_in_month(T.month.year, T.month.month);
    bool this_month = T.month.year == T.today.year && T.month.month == T.today.month;
    for (int i = 0; i < CALENDAR_CELLS; ++i) {
        int day = i - first + 1;
        bool visible = day >= 1 && day <= days;
        char cell[4];
        if (visible) {
            // 1..31 手工格式化,避免 GCC 对 int 上界做 format-truncation 诊断。
            if (day < 10) {
                cell[0] = (char)('0' + day);
                cell[1] = 0;
            } else {
                cell[0] = (char)('0' + day / 10);
                cell[1] = (char)('0' + day % 10);
                cell[2] = 0;
            }
        } else cell[0] = 0;
        lv_label_set_text(T.day_labels[i], cell);
        bool is_today = visible && this_month && day == T.today.day;
        lv_obj_set_style_text_color(T.day_labels[i],
            lv_color_hex(is_today ? UI_ACCENT : (i % CALENDAR_WEEKDAYS >= 5 ? UI_MUTED : UI_INK)), 0);
    }
}
static void calendar_page(void) {
    lv_obj_clean(T.screen);
    T.tool = TOOL_CALENDAR;
    T.month_label = NULL;
    time_t now = time(NULL);
    calendar_date_from_epoch((int64_t)now, &T.today);
    calendar_month_init(&T.today_month, T.today.year, T.today.month);
    T.month = T.today_month;
    ui_theme_text(T.screen, UI_TOOLS_CALENDAR, 14, 2, 100, &ui_font_title, UI_INK);
    T.month_label = ui_theme_text(T.screen, "", 12, 30, 216, &ui_font_title, UI_ACCENT);
    lv_obj_set_style_text_align(T.month_label, LV_TEXT_ALIGN_CENTER, 0);
    static const char *const weekdays[CALENDAR_WEEKDAYS] = {
        "\xE6\x97\xA5", "\xE4\xB8\x80", "\xE4\xBA\x8C", "\xE4\xB8\x89",
        "\xE5\x9B\x9B", "\xE4\xBA\x94", "\xE5\x85\xAD"};  // 日一二三四五六
    for (int col = 0; col < CALENDAR_WEEKDAYS; ++col) {
        lv_obj_t *label = ui_theme_text(T.screen, weekdays[col], 9 + col * CALENDAR_COL_W, 62,
                                        CALENDAR_COL_W, &ui_font_caption, UI_MUTED);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    }
    for (int i = 0; i < CALENDAR_CELLS; ++i) {
        int row = i / CALENDAR_WEEKDAYS, col = i % CALENDAR_WEEKDAYS;
        lv_obj_t *label = ui_theme_text(T.screen, "", 9 + col * CALENDAR_COL_W, 88 + row * 31,
                                        CALENDAR_COL_W, &lv_font_montserrat_14, UI_INK);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        T.day_labels[i] = label;
    }
    lv_obj_t *hint = ui_theme_text(T.screen,
        "\xE4\xB8\x8A\xE4\xB8\x8B\xE7\xBF\xBB\xE6\x9C\x88  \xE7\xA1\xAE\xE5\xAE\x9A\xE5\x9B\x9E\xE4\xBB\x8A\xE5\xA4\xA9\n"
        "\xE9\x95\xBF\xE6\x8C\x89\xE7\xA1\xAE\xE5\xAE\x9A \xE8\xBF\x94\xE5\x9B\x9E",
        12, 274, 216, &ui_font_caption, UI_MUTED);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    calendar_render();
}
static void world_clock_render_times(void) {
    int64_t now = (int64_t)time(NULL);
    T.clock_minute = now / 60;
    for (unsigned i = 0; i < WORLD_CLOCK_CITY_COUNT; ++i) {
        int hour, minute, delta;
        world_clock_local(now, world_clock_cities[i].offset_minutes, &hour, &minute, &delta);
        char text[32];
        if (delta > 0) snprintf(text, sizeof text, "%02d:%02d+1", hour, minute);
        else if (delta < 0) snprintf(text, sizeof text, "%02d:%02d-1", hour, minute);
        else snprintf(text, sizeof text, "%02d:%02d", hour, minute);
        lv_label_set_text(T.clock_times[i], text);
    }
}
static void world_clock_page(void) {
    lv_obj_clean(T.screen);
    T.tool = TOOL_CLOCK;
    ui_theme_text(T.screen, UI_TOOLS_WORLD_CLOCK, 12, 2, 216, &ui_font_title, UI_INK);
    for (unsigned i = 0; i < WORLD_CLOCK_CITY_COUNT; ++i) {
        bool selected = i == T.clock_selection;
        lv_obj_t *row = ui_theme_panel(T.screen, 10, 36 + (int)i * 48, 220, 44, selected);
        ui_theme_text(row, world_clock_cities[i].name, 12, 13, 100, &ui_font_body,
                      selected ? UI_ACCENT : UI_INK);
        T.clock_times[i] = ui_theme_text(row, "", 100, 9, 108, &lv_font_montserrat_24,
                                         selected ? UI_ACCENT : UI_INK);
        lv_obj_set_style_text_align(T.clock_times[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    lv_obj_t *hint = ui_theme_text(T.screen,
        "\xE4\xB8\x8A\xE4\xB8\x8B\xE9\x80\x89\xE6\x8B\xA9\xE5\x9F\x8E\xE5\xB8\x82\n"
        "\xE9\x95\xBF\xE6\x8C\x89\xE7\xA1\xAE\xE5\xAE\x9A \xE8\xBF\x94\xE5\x9B\x9E",
        12, 274, 216, &ui_font_caption, UI_MUTED);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    world_clock_render_times();
}
static void tools_list_page(void) {
    lv_obj_clean(T.screen);
    T.tool = TOOL_NONE;
    ui_theme_text(T.screen, UI_TOOLS_TITLE, 14, 4, 212, &ui_font_title, UI_INK);
    for (unsigned i = 0; i < TOOL_COUNT; ++i) {
        bool selected = i == T.selection;
        lv_obj_t *row = ui_theme_panel(T.screen, 14, 60 + (int)i * 68, 212, 54, selected);
        ui_theme_text(row, tool_titles[i], 18, 15, 160, &ui_font_title, selected ? UI_ACCENT : UI_INK);
        if (selected) ui_theme_text(row, ">", 184, 16, 15, &lv_font_montserrat_14, UI_ACCENT);
    }
    lv_obj_t *hint = ui_theme_text(T.screen, "\xE4\xB8\x8A\xE4\xB8\x8B\xE9\x80\x89\xE6\x8B\xA9  "
        "\xE7\xA1\xAE\xE5\xAE\x9A\xE8\xBF\x9B\xE5\x85\xA5", 12, 292, 216, &ui_font_caption, UI_MUTED);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
}
static void tools_handle_key(ui_tools_key_t key) {
    if (!atomic_load(&running)) return;
    if (key == UI_TOOLS_KEY_BACK) {
        if (T.tool == TOOL_NONE) tools_close();
        else tools_list_page();
        return;
    }
    if (T.tool == TOOL_NONE) {
        if (key == UI_TOOLS_KEY_UP) T.selection = (T.selection + TOOL_COUNT - 1) % TOOL_COUNT;
        else if (key == UI_TOOLS_KEY_DOWN) T.selection = (T.selection + 1) % TOOL_COUNT;
        else if (key == UI_TOOLS_KEY_OK) {
            if (T.selection == 0) stopwatch_page();
            else if (T.selection == 1) calendar_page();
            else world_clock_page();
        } else return;
        if (T.tool == TOOL_NONE) tools_list_page();
        return;
    }
    if (T.tool == TOOL_STOPWATCH) {
        if (key == UI_TOOLS_KEY_OK) stopwatch_toggle(&T.watch, lv_tick_get());
        else if (key == UI_TOOLS_KEY_UP) stopwatch_reset(&T.watch);
        else return;
        stopwatch_render();
        return;
    }
    if (T.tool == TOOL_CLOCK) {
        // 世界时钟:上/下切换城市,确定无操作,长按返回由上面的 BACK 分支处理。
        if (key == UI_TOOLS_KEY_UP)
            T.clock_selection = (T.clock_selection + WORLD_CLOCK_CITY_COUNT - 1) % WORLD_CLOCK_CITY_COUNT;
        else if (key == UI_TOOLS_KEY_DOWN)
            T.clock_selection = (T.clock_selection + 1) % WORLD_CLOCK_CITY_COUNT;
        else return;
        world_clock_page();
        return;
    }
    // 日历:上/下(或左/右)翻月,确定回到今天所在月。
    if (key == UI_TOOLS_KEY_UP || key == UI_TOOLS_KEY_LEFT) calendar_month_step(&T.month, -1);
    else if (key == UI_TOOLS_KEY_DOWN || key == UI_TOOLS_KEY_RIGHT) calendar_month_step(&T.month, 1);
    else if (key == UI_TOOLS_KEY_OK) T.month = T.today_month;
    else return;
    calendar_render();
}
static void tools_tick(lv_timer_t *timer) {
    (void)timer;
    unsigned keys = atomic_exchange(&pending_keys, 0);
    for (unsigned i = 0; i < 6; ++i) {
        if (!(keys & (1u << i))) continue;
        tools_handle_key((ui_tools_key_t)i);
        if (!atomic_load(&running)) return;  // BACK 关闭页后不再处理同帧其余键
    }
    if (atomic_load(&running) && T.tool == TOOL_STOPWATCH) stopwatch_render();
    else if (atomic_load(&running) && T.tool == TOOL_CLOCK) {
        int64_t now = (int64_t)time(NULL);
        if (now / 60 != T.clock_minute) world_clock_render_times();
    }
}
void ui_tools_open(ui_tools_exit_cb_t on_exit, void *user) {
    if (atomic_load(&running)) return;
    memset(&T, 0, sizeof T);
    T.previous = lv_screen_active();
    T.exit = on_exit;
    T.user = user;
    atomic_store(&pending_keys, 0);
    T.screen = ui_theme_screen();
    lv_obj_set_style_clip_corner(T.screen, false, 0);
    lv_obj_set_style_radius(T.screen, 0, 0);
    tools_list_page();
    lv_screen_load(T.screen);
    atomic_store(&running, true);
    T.timer = lv_timer_create(tools_tick, TOOLS_TICK_MS, NULL);
}
bool ui_tools_is_active(void) { return atomic_load(&running); }
void ui_tools_key(ui_tools_key_t key) {
    if (!atomic_load(&running)) return;
    atomic_fetch_or(&pending_keys, 1u << (unsigned)key);
}
void ui_tools_pause_for_sleep(void) {
    if (!atomic_load(&running)) return;
    atomic_store(&pending_keys, 0);
    if (T.tool == TOOL_STOPWATCH && T.watch.running) {
        stopwatch_toggle(&T.watch, lv_tick_get());
        stopwatch_render();
    }
}
