// Native LVGL checks for the vocabulary page (背单词) overlay.
//
// Covers what the on-device build cannot: the exact object budget, the
// nine-label layout, updates by text-only rewrites (same object pointers across
// words), the three-button rating mapping, pairing/error/done transitions, the
// width of the Chinese hint line in the real font, and leak-free open/close.
#include "overlay_test_display.h"
#include "presentation/ui_theme.h"
#include "presentation/ui_vocab.h"
#include <stdlib.h>

static const char *const HINT = "上键熟知 · 下键认识 · 确定忘记";

static unsigned object_count(lv_obj_t *object) {
    unsigned count = 1;
    for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i)
        count += object_count(lv_obj_get_child(object, i));
    return count;
}

static unsigned class_count(lv_obj_t *object, const lv_obj_class_t *cls) {
    unsigned count = lv_obj_check_type(object, cls) ? 1u : 0u;
    for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i)
        count += class_count(lv_obj_get_child(object, i), cls);
    return count;
}

static lv_obj_t *find_label(lv_obj_t *object, const char *text) {
    if (lv_obj_check_type(object, &lv_label_class) && !strcmp(lv_label_get_text(object), text))
        return object;
    for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i) {
        lv_obj_t *found = find_label(lv_obj_get_child(object, i), text);
        if (found) return found;
    }
    return NULL;
}

static void check_inside(lv_obj_t *object) {
    lv_obj_update_layout(object);
    lv_area_t area;
    lv_obj_get_coords(object, &area);
    assert(area.x1 >= 0 && area.y1 >= 0 && area.x2 < 240 && area.y2 < 320);
}

static vocab_item_t *make_items(unsigned count) {
    vocab_item_t *items = calloc(count, sizeof *items);
    assert(items);
    for (unsigned i = 0; i < count; ++i) {
        items[i].i = (uint16_t)(100 + i);
        snprintf(items[i].w, sizeof items[i].w, i == 0 ? "system" : i == 1 ? "communication" : "get");
        snprintf(items[i].p, sizeof items[i].p, "/'sistem/");
        snprintf(items[i].t, sizeof items[i].t, "系统；制度；体系");
    }
    return items;
}

static void check_layout(lv_obj_t *screen) {
    assert(lv_obj_get_width(screen) == 240 && lv_obj_get_height(screen) == 320);
    lv_obj_update_layout(screen);
    // Exact object budget: one screen + eight labels, nothing else.
    assert(ui_vocab_object_count() == 9);
    assert(object_count(screen) == 9);
    assert(class_count(screen, &lv_label_class) == 8);
    lv_obj_t *title = find_label(screen, "背单词");
    assert(title && lv_obj_get_y(title) == 12);
    check_inside(title);
}

static void check_word_page(lv_obj_t *screen) {
    lv_obj_update_layout(screen);
    lv_obj_t *word = find_label(screen, "system");
    assert(word);
    assert(lv_obj_get_style_text_font(word, 0) == &ui_font_answer);
    assert(lv_obj_get_y(word) == 56);
    check_inside(word);
    lv_obj_t *phonetic = find_label(screen, "/'sistem/");
    assert(phonetic && lv_obj_get_y(phonetic) == 98);
    assert(lv_obj_get_style_text_font(phonetic, 0) == &ui_font_body);
    check_inside(phonetic);
    lv_obj_t *gloss = find_label(screen, "系统；制度；体系");
    assert(gloss && lv_obj_get_y(gloss) == 136);
    check_inside(gloss);
    lv_obj_t *progress = find_label(screen, "1/3");
    assert(progress && lv_obj_get_y(progress) == 15);
    lv_obj_t *status = find_label(screen, "已学 0");
    assert(status);
    lv_obj_t *hint = find_label(screen, HINT);
    assert(hint);
    assert(lv_obj_get_style_text_font(hint, 0) == &ui_font_caption);
    lv_point_t hint_size;
    lv_text_get_size(&hint_size, HINT, &ui_font_caption, 0, 3, 400, LV_TEXT_FLAG_NONE);
    assert(hint_size.x <= 224);         // one line inside the 224 px hint band
    assert(hint_size.y <= 16);
    check_inside(hint);
}

static void check_pairing(lv_obj_t *screen) {
    lv_obj_t *code = find_label(screen, "ABC123");
    assert(code);
    assert(lv_obj_get_style_text_color(code, 0).red == 0xF3);   // XZ_UI_ACCENT
    assert(find_label(screen, "手机配对码"));
    assert(find_label(screen, "绑定后按确定继续"));
    assert(find_label(screen, "长按确定退出"));
    check_inside(code);
}

int main(void) {
    lv_obj_t *home = overlay_setup();
    uint16_t baseline[240 * 320];
    memcpy(baseline, overlay_frame, sizeof baseline);
    unsigned children = lv_obj_get_child_count(lv_layer_top());
    unsigned timers = overlay_timer_count(), animations = lv_anim_count_running();
    lv_mem_monitor_t before;
    lv_mem_monitor(&before);
    assert(!ui_vocab_is_active());

    ui_vocab_open();
    assert(ui_vocab_is_active());
    assert(ui_vocab_state() == UI_VOCAB_LOADING);
    lv_obj_t *screen = lv_screen_active();
    assert(screen && screen != home);
    check_layout(screen);
    assert(find_label(screen, "加载中…"));
    assert(find_label(screen, "长按确定返回"));

    // Long-OK leaves every pre-word state.
    assert(ui_vocab_key(UI_PLAY_BACK).action == UI_VOCAB_EXIT);
    ui_vocab_show_loading();

    // Pairing code page: OK continues to the queue, long-OK exits.
    ui_vocab_show_pairing("ABC123");
    assert(ui_vocab_state() == UI_VOCAB_PAIRING);
    check_pairing(screen);
    assert(find_label(screen, "ABC123"));
    assert(find_label(screen, "手机配对码"));
    assert(find_label(screen, "绑定后按确定继续"));
    assert(ui_vocab_key(UI_PLAY_UP).action == UI_VOCAB_NONE);
    assert(ui_vocab_key(UI_PLAY_OK).action == UI_VOCAB_CONTINUE);
    assert(ui_vocab_state() == UI_VOCAB_LOADING);
    ui_vocab_show_pairing("ABC123");
    assert(ui_vocab_key(UI_PLAY_BACK).action == UI_VOCAB_EXIT);

    // Word page: text-only updates, one object pointer per label.
    lv_obj_t *word = find_label(screen, "加载中…");
    (void)word;
    ui_vocab_show_items(make_items(3), 3, 3, 0, "2026-12-06", 0, 3);
    assert(ui_vocab_state() == UI_VOCAB_WORD);
    check_word_page(screen);
    lv_obj_t *word_ptr = find_label(screen, "system");
    lv_obj_t *progress_ptr = find_label(screen, "1/3");
    lv_obj_t *status_ptr = find_label(screen, "已学 0");
    assert(word_ptr && progress_ptr && status_ptr);

    // Long-OK exits the word page and never rates (app maps it to BACK).
    ui_vocab_result_t result = ui_vocab_key(UI_PLAY_BACK);
    assert(result.action == UI_VOCAB_EXIT);
    assert(find_label(screen, "1/3") == progress_ptr);   // word not advanced
    // UP = Easy(4). The page advances immediately; the item id is the server id.
    result = ui_vocab_key(UI_PLAY_UP);
    assert(result.action == UI_VOCAB_GRADE && result.grade == 4 && result.item == 100);
    assert(ui_vocab_state() == UI_VOCAB_WORD);
    assert(lv_obj_get_style_text_font(word_ptr, 0) == &ui_font_body);   // long word
    assert(find_label(screen, "communication") == word_ptr);
    assert(find_label(screen, "2/3") == progress_ptr);
    assert(find_label(screen, "已学 1") == status_ptr);
    check_inside(word_ptr);
    // DOWN = Good(3).
    result = ui_vocab_key(UI_PLAY_DOWN);
    assert(result.action == UI_VOCAB_GRADE && result.grade == 3 && result.item == 101);
    assert(find_label(screen, "get") == word_ptr);
    assert(find_label(screen, "3/3") == progress_ptr);
    // Short OK = Again(1) on the last word finishes the queue.
    result = ui_vocab_key(UI_PLAY_OK);
    assert(result.action == UI_VOCAB_GRADE && result.grade == 1 && result.item == 102);
    assert(ui_vocab_state() == UI_VOCAB_DONE);
    assert(find_label(screen, "今日完成"));
    assert(find_label(screen, "已学 3 / 共 3"));
    assert(find_label(screen, "任意键返回"));
    assert(ui_vocab_object_count() == 9);   // still the same nine objects
    // Any key returns to the menu.
    assert(ui_vocab_key(UI_PLAY_UP).action == UI_VOCAB_EXIT);
    assert(ui_vocab_key(UI_PLAY_BACK).action == UI_VOCAB_EXIT);

    // Server counts arrive after the optimistic local advance.
    ui_vocab_show_items(make_items(2), 2, 2, 5, "2026-12-06", 0, 2);
    assert(find_label(screen, "已学 5"));
    ui_vocab_grade_result(6, 2);
    assert(find_label(screen, "已学 6"));

    // Empty queue is a completed day, not an error.
    ui_vocab_show_items(NULL, 0, 0, 7, "2026-12-06", 0, 0);
    assert(ui_vocab_state() == UI_VOCAB_DONE);
    assert(find_label(screen, "今日完成"));
    assert(find_label(screen, "已学 7 / 共 7"));

    // Pagination: a 100-word day arrives 25 words at a time. The page end asks
    // for the next page (loading + next_page flag) and progress counts against
    // the full total, not the current page.
    ui_vocab_show_items(make_items(2), 2, 100, 0, "2026-12-06", 0, 2);
    assert(ui_vocab_state() == UI_VOCAB_WORD);
    assert(find_label(screen, "1/100"));
    ui_vocab_result_t page = ui_vocab_key(UI_PLAY_UP);
    assert(page.action == UI_VOCAB_GRADE && !page.next_page);
    page = ui_vocab_key(UI_PLAY_UP);
    assert(page.action == UI_VOCAB_GRADE && page.next_page);
    assert(ui_vocab_state() == UI_VOCAB_LOADING);
    assert(find_label(screen, "加载中…"));
    ui_vocab_show_items(make_items(2), 2, 100, 2, "2026-12-06", 2, 4);
    assert(ui_vocab_state() == UI_VOCAB_WORD);
    assert(find_label(screen, "3/100"));
    ui_vocab_show_items(make_items(2), 2, 100, 98, "2026-12-06", 98, 100);
    assert(find_label(screen, "99/100"));
    page = ui_vocab_key(UI_PLAY_UP);
    assert(!page.next_page);
    page = ui_vocab_key(UI_PLAY_UP);
    assert(page.action == UI_VOCAB_GRADE && !page.next_page);
    assert(ui_vocab_state() == UI_VOCAB_DONE);
    assert(find_label(screen, "今日完成"));
    assert(find_label(screen, "100/100"));
    assert(find_label(screen, "已学 100 / 共 100"));

    // Network, service and memory errors share the retry/exit key map.
    ui_vocab_show_error(VOCAB_ERROR_NETWORK);
    assert(ui_vocab_state() == UI_VOCAB_ERROR);
    assert(find_label(screen, "需要 Wi-Fi"));
    assert(find_label(screen, "确认 Wi-Fi 正常后按确定重试"));
    assert(ui_vocab_key(UI_PLAY_UP).action == UI_VOCAB_NONE);
    assert(ui_vocab_key(UI_PLAY_OK).action == UI_VOCAB_RETRY);
    assert(ui_vocab_state() == UI_VOCAB_LOADING);
    ui_vocab_show_error(VOCAB_ERROR_SERVICE);
    assert(find_label(screen, "服务暂不可用"));
    assert(find_label(screen, "稍后重试"));
    assert(ui_vocab_key(UI_PLAY_BACK).action == UI_VOCAB_EXIT);
    // A failed cJSON/malloc is shown as its own state so it can be told apart
    // from a real service error on the device.
    ui_vocab_show_error(VOCAB_ERROR_MEMORY);
    assert(ui_vocab_state() == UI_VOCAB_ERROR);
    assert(find_label(screen, "内存不足"));
    assert(find_label(screen, "稍后重试"));
    assert(ui_vocab_key(UI_PLAY_OK).action == UI_VOCAB_RETRY);
    assert(ui_vocab_key(UI_PLAY_BACK).action == UI_VOCAB_EXIT);

    // The page really paints and closing restores the retained screen exactly.
    ui_vocab_show_items(make_items(1), 1, 1, 0, "2026-12-06", 0, 1);
    lv_refr_now(NULL);
    assert(memcmp(baseline, overlay_frame, sizeof baseline));
    ui_vocab_close();
    lv_refr_now(NULL);
    assert(!ui_vocab_is_active());
    assert(ui_vocab_state() == UI_VOCAB_CLOSED);
    assert(ui_vocab_object_count() == 0);
    assert(lv_screen_active() == home);
    assert(!memcmp(baseline, overlay_frame, sizeof baseline));
    assert(lv_obj_get_child_count(lv_layer_top()) == children);
    assert(overlay_timer_count() == timers && lv_anim_count_running() == animations);
    ui_vocab_close();   // idempotent
    assert(lv_screen_active() == home);

    // Repeated open/close must not leak LVGL objects or the item array.
    lv_mem_monitor_t warm;
    unsigned peak = 0;
    for (unsigned i = 0; i < 30; ++i) {
        ui_vocab_open();
        ui_vocab_show_items(make_items(3), 3, 3, 0, "2026-12-06", 0, 3);
        ui_vocab_key(UI_PLAY_UP);
        lv_refr_now(NULL);
        ui_vocab_close();
        lv_refr_now(NULL);
        assert(!ui_vocab_is_active() && lv_screen_active() == home);
        assert(overlay_timer_count() == timers && lv_anim_count_running() == animations);
        assert(lv_obj_get_child_count(lv_layer_top()) == children);
        assert(!memcmp(baseline, overlay_frame, sizeof baseline));
        lv_mem_monitor(&warm);
        if (warm.max_used > peak) peak = warm.max_used;
        if (i == 4) before = warm;
        if (i > 4) {
            assert(warm.used_cnt == before.used_cnt);
            assert(warm.total_size - warm.free_size <= before.total_size - before.free_size);
        }
    }
    printf("vocab UI PASS: 9 objects (screen + 8 labels), layout/fonts/colours/bounds, "
           "UP=Easy/DOWN=Good/OK=Again + long-OK=exit key map, pairing/error/done/loading "
           "states, text-only word updates, pixel-exact restore, 30 open/close cycles, "
           "pool peak=%lu free=%lu\n", (unsigned long)peak, (unsigned long)warm.free_size);
    return 0;
}
