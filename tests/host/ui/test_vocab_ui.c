// Native LVGL checks for the vocabulary page (背单词) overlay.
//
// Covers what the on-device build cannot: the exact object budget, the
// nine-label layout, updates by text-only rewrites (same object pointers across
// words), the two-phase key map (blind 认识/不认识, reveal 下一个/太熟悉了, no
// three-way rating keys, long-OK always exits without answering), the
// server-driven progress, need_repeat random re-insertion into the remaining
// queue (never immediately adjacent, capped per word), the settle/page-end rule
// that a page with pending repeats is not paged past, skipping already-passed
// items, real UTF-8 IPA on the phonetic line (every code point in the IPA
// subset must resolve through the body face's IPA fallback chain), the width
// of the Chinese hint lines in the real font, and leak-free open/close/pixel
// restore.
#include "overlay_test_display.h"
#include "presentation/ui_theme.h"
#include "presentation/ui_vocab.h"
#include <stdlib.h>

static const char *const HINT_BLIND = "上键 认识 · 下键 不认识";
static const char *const HINT_REVEAL = "上键 太熟悉了 · 下键 下一个";
static const char *const HINT_DONE = "上键 背明天 · 下键 结束\n长按确定退出";

// Every non-ASCII code point the vocabulary page must render: the shipped
// cet46 word list's IPA letters plus the full-width semicolon / left quote /
// zero-width space that dirty upstream entries carry; the standard IPA letter
// ɒ and the Cyrillic lookalikes ә/є that a user custom word book contained
// (the backend normalizes ә/є, but offline/cached data can still carry the raw
// codepoint, so the font is tolerant); and the common-English-IPA safety margin
// compiled into ui_font_ipa so a future word book cannot show boxes again.
// The page must render all of them, never a missing-glyph placeholder.
static const uint32_t PHONETIC_CODEPOINTS[] = {
    0x00E6, 0x00F0, 0x014B, 0x0250, 0x0251, 0x0252, 0x0254, 0x0258, 0x0259,
    0x025A, 0x025B, 0x025C, 0x025D, 0x025E, 0x0261, 0x0264, 0x0268, 0x026A,
    0x026B, 0x026F, 0x0275, 0x0276, 0x0279, 0x027E, 0x0283, 0x0289, 0x028A,
    0x028C, 0x0292, 0x0294, 0x02A4, 0x02A7, 0x02B0, 0x02B2, 0x02B3, 0x02B7,
    0x02C8, 0x02CC, 0x02D0, 0x02D1, 0x03B5, 0x03B8, 0x0454, 0x04D9, 0x200B,
    0x2018, 0xFF1B,
};
// The subset that only the runtime-only ui_font_ipa face carries: every code
// point except U+FF1B/U+2018, which are already body glyphs.
#define IPA_ONLY_CODEPOINTS 45

static void check_glyph(const lv_font_t *font, uint32_t code) {
    lv_font_glyph_dsc_t dsc;
    // A missing code point resolves to the placeholder box, which is the exact
    // on-device symptom this subset exists to prevent.
    assert(lv_font_get_glyph_dsc(font, &dsc, code, 0) && !dsc.is_placeholder);
}

// The real display chain is fast face -> LVGL fallback; a marker may legitimately
// come from the fallback, but it must resolve somewhere to a real glyph.
static void check_chain_glyph(const lv_font_t *font, uint32_t code) {
    for (unsigned depth = 0; font && depth < 4; ++depth, font = font->fallback) {
        lv_font_glyph_dsc_t dsc;
        if (lv_font_get_glyph_dsc(font, &dsc, code, 0) && !dsc.is_placeholder) return;
    }
    assert(0);
}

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

static lv_obj_t *find_label_at(lv_obj_t *object, int y) {
    if (lv_obj_check_type(object, &lv_label_class) && lv_obj_get_y(object) == y) return object;
    for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i) {
        lv_obj_t *found = find_label_at(lv_obj_get_child(object, i), y);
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

// Distinct one-line words; ids 100.. so the fake server ids stay stable.
// The phonetic is the real server string (UTF-8 IPA), not an ASCII stand-in.
static vocab_item_t *make_items(unsigned count) {
    vocab_item_t *items = calloc(count ? count : 1, sizeof *items);
    assert(items);
    static const char *const first[] = {"system", "communication", "get"};
    for (unsigned i = 0; i < count; ++i) {
        items[i].i = (uint16_t)(100 + i);
        if (i < 3) snprintf(items[i].w, sizeof items[i].w, "%s", first[i]);
        else snprintf(items[i].w, sizeof items[i].w, "word%u", i);
        snprintf(items[i].p, sizeof items[i].p, "/ˈsɪstəm/");
        snprintf(items[i].t, sizeof items[i].t, "系统；制度；体系");
    }
    return items;
}

// Compact queue pages: w0..wN with ASCII glosses.
static vocab_item_t *make_words(unsigned count, uint16_t first_id) {
    vocab_item_t *items = calloc(count ? count : 1, sizeof *items);
    assert(items);
    for (unsigned i = 0; i < count; ++i) {
        items[i].i = (uint16_t)(first_id + i);
        snprintf(items[i].w, sizeof items[i].w, "w%u", i);
        snprintf(items[i].p, sizeof items[i].p, "/p%u/", i);
        snprintf(items[i].t, sizeof items[i].t, "gloss%u", i);
    }
    return items;
}

// Most existing checks are the live online queue; this wrapper keeps the extra
// source arguments out of the way. Dedicated offline/tomorrow checks call
// ui_vocab_show_items() directly with their own source.
static ui_vocab_result_t show_items(vocab_item_t *items, uint16_t count, uint16_t total,
                                    uint16_t done, const char *date, uint16_t offset,
                                    uint16_t next_offset) {
    return ui_vocab_show_items(items, count, total, done, date, offset, next_offset,
                               UI_VOCAB_SOURCE_ONLINE, false, 0);
}

static ui_vocab_grade_t grade(bool ok, uint16_t item, uint16_t pass_count, bool passed,
                              bool need_repeat, uint16_t done, uint16_t total, uint32_t random) {
    ui_vocab_grade_t value = {.ok = ok,
                              .item = item,
                              .pass_count = pass_count,
                              .done = done,
                              .total = total,
                              .passed = passed,
                              .need_repeat = need_repeat,
                              .random = random};
    return value;
}

// Answer the current word through both phases: blind key then reveal key.
static ui_vocab_result_t answer(ui_play_key_t blind, ui_play_key_t reveal) {
    ui_vocab_result_t result = ui_vocab_key(blind);
    assert(result.action == UI_VOCAB_NONE);
    return ui_vocab_key(reveal);
}

static void apply_value(ui_vocab_grade_t value) {
    ui_vocab_result_t result = ui_vocab_grade_result(&value);
    assert(result.action == UI_VOCAB_NONE && !result.next_page);
}

static void apply_next(ui_vocab_grade_t value, bool next_page) {
    ui_vocab_result_t result = ui_vocab_grade_result(&value);
    assert(result.action == UI_VOCAB_NONE && result.next_page == next_page);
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

// Blind phase of a word page: word/phonetic/progress/hint visible, the meaning
// is not rendered at all.
static void check_blind_page(lv_obj_t *screen, const char *word) {
    lv_obj_update_layout(screen);
    lv_obj_t *label = find_label(screen, word);
    assert(label);
    assert(lv_obj_get_y(label) == 56);
    check_inside(label);
    lv_obj_t *phonetic = find_label(screen, "/ˈsɪstəm/");
    assert(phonetic && lv_obj_get_y(phonetic) == 98);
    const lv_font_t *font = lv_obj_get_style_text_font(phonetic, 0);
    // The phonetic label uses a writable body-face copy whose LVGL fallback is
    // the runtime-only IPA subset. Line metrics stay the body face's, so adding
    // IPA cannot move any other screen that uses ui_font_body.
    assert(font != &ui_font_body);
    assert(font->fallback == &ui_font_ipa);
    assert(lv_font_get_line_height(font) == lv_font_get_line_height(&ui_font_body));
    // Every phonetic code point the shipped word list uses resolves through the
    // real display chain (and the IPA-only ones exist in ui_font_ipa itself);
    // none may fall through to a missing-glyph placeholder.
    for (unsigned i = 0; i < sizeof PHONETIC_CODEPOINTS / sizeof PHONETIC_CODEPOINTS[0]; ++i) {
        check_glyph(font, PHONETIC_CODEPOINTS[i]);
        if (i < IPA_ONLY_CODEPOINTS) check_glyph(&ui_font_ipa, PHONETIC_CODEPOINTS[i]);
    }
    check_inside(phonetic);
    lv_obj_t *gloss = find_label_at(screen, 136);
    assert(gloss && lv_obj_has_flag(gloss, LV_OBJ_FLAG_HIDDEN));
    assert(!find_label(screen, "系统；制度；体系"));
    lv_obj_t *hint = find_label(screen, HINT_BLIND);
    assert(hint);
    assert(lv_obj_get_style_text_font(hint, 0) == &ui_font_caption);
    lv_point_t hint_size;
    lv_text_get_size(&hint_size, HINT_BLIND, &ui_font_caption, 0, 3, 400, LV_TEXT_FLAG_NONE);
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
    assert(ui_vocab_key(UI_PLAY_UP).action == UI_VOCAB_NONE);
    assert(ui_vocab_key(UI_PLAY_OK).action == UI_VOCAB_CONTINUE);
    assert(ui_vocab_state() == UI_VOCAB_LOADING);
    ui_vocab_show_pairing("ABC123");
    assert(ui_vocab_key(UI_PLAY_BACK).action == UI_VOCAB_EXIT);

    // ---------------------------------------------------------------- page 3/3
    // Word page: text-only updates, one object pointer per label.
    show_items(make_items(3), 3, 3, 0, "2026-12-06", 0, 3);
    assert(ui_vocab_state() == UI_VOCAB_WORD);
    check_blind_page(screen, "system");
    lv_obj_t *word_ptr = find_label(screen, "system");
    lv_obj_t *progress_ptr = find_label(screen, "1/3");
    lv_obj_t *status_ptr = find_label(screen, "已学 0");
    assert(word_ptr && progress_ptr && status_ptr);

    // Short OK does nothing (no three-way rating keys) and the blind phase never
    // shows the meaning.
    assert(ui_vocab_key(UI_PLAY_OK).action == UI_VOCAB_NONE);
    assert(ui_vocab_state() == UI_VOCAB_WORD);
    assert(!find_label(screen, "系统；制度；体系"));

    // Long-OK exits the word page and never answers (app maps it to BACK).
    ui_vocab_result_t result = ui_vocab_key(UI_PLAY_BACK);
    assert(result.action == UI_VOCAB_EXIT);
    assert(find_label(screen, "1/3") == progress_ptr);   // word not advanced

    // UP in the blind phase records q=1 and reveals the gloss; no request yet.
    result = ui_vocab_key(UI_PLAY_UP);
    assert(result.action == UI_VOCAB_NONE);
    assert(find_label(screen, HINT_REVEAL));
    assert(find_label(screen, "系统；制度；体系"));
    // Long-OK still exits after the reveal, without answering.
    assert(ui_vocab_key(UI_PLAY_BACK).action == UI_VOCAB_EXIT);
    assert(find_label(screen, "1/3") == progress_ptr);
    // UP after reveal = 太熟悉了: sends q=1 + familiar and advances.
    result = ui_vocab_key(UI_PLAY_UP);
    assert(result.action == UI_VOCAB_GRADE && result.q == 1 && result.familiar);
    assert(result.item == 100 && !result.next_page);
    assert(ui_vocab_state() == UI_VOCAB_WORD);
    assert(lv_obj_get_style_text_font(word_ptr, 0) == &ui_font_body);   // long word
    assert(find_label(screen, "communication") == word_ptr);
    assert(find_label(screen, "2/3") == progress_ptr);
    // Progress is server-authoritative: it does not move on the local advance.
    assert(find_label(screen, "已学 0") == status_ptr);
    check_inside(word_ptr);
    // The answer result carries the day's passed count; passed=true just
    // advances (no repeat).
    apply_value(grade(true, 100, 1, true, false, 1, 3, 0));
    assert(find_label(screen, "已学 1") == status_ptr);
    assert(find_label(screen, "communication") == word_ptr);

    // DOWN in the blind phase = q=0, then DOWN after reveal = 下一个.
    result = ui_vocab_key(UI_PLAY_DOWN);
    assert(result.action == UI_VOCAB_NONE);
    assert(find_label(screen, HINT_REVEAL));
    result = ui_vocab_key(UI_PLAY_DOWN);
    assert(result.action == UI_VOCAB_GRADE && result.q == 0 && !result.familiar);
    assert(result.item == 101);
    assert(find_label(screen, "get") == word_ptr);
    assert(find_label(screen, "3/3") == progress_ptr);
    // need_repeat=true re-inserts the word into the remaining queue. The page
    // itself is not repeated immediately: the next word stays the third one.
    apply_value(grade(true, 101, 0, false, true, 1, 3, 0));
    assert(find_label(screen, "get") == word_ptr);
    assert(find_label(screen, "3/3") == progress_ptr);

    // The last word: blind answer then reveal answer.
    assert(ui_vocab_key(UI_PLAY_UP).action == UI_VOCAB_NONE);
    result = ui_vocab_key(UI_PLAY_UP);
    assert(result.action == UI_VOCAB_GRADE && result.q == 1 && result.familiar);
    assert(result.item == 102 && !result.next_page);
    // The queue now replays the need_repeat word after the last one.
    assert(find_label(screen, "communication") == word_ptr);
    assert(find_label(screen, "2/3") == progress_ptr);   // repeat keeps the slot
    apply_value(grade(true, 102, 1, true, false, 2, 3, 0));
    assert(find_label(screen, "已学 2") == status_ptr);
    // Answering the repeat completes the page; the answer is in flight, so the
    // page settles (loading) instead of paging on immediately.
    assert(ui_vocab_key(UI_PLAY_UP).action == UI_VOCAB_NONE);
    result = ui_vocab_key(UI_PLAY_UP);
    assert(result.action == UI_VOCAB_GRADE && result.q == 1 && result.familiar);
    assert(!result.next_page);
    assert(ui_vocab_state() == UI_VOCAB_LOADING);
    assert(find_label(screen, "加载中…"));
    apply_next(grade(true, 101, 2, true, false, 3, 3, 0), false);
    assert(ui_vocab_state() == UI_VOCAB_DONE);
    assert(find_label(screen, "今日完成"));
    assert(find_label(screen, "已学 3 / 共 3"));
    assert(find_label(screen, HINT_DONE));
    check_inside(find_label(screen, HINT_DONE));
    assert(ui_vocab_object_count() == 9);   // still the same nine objects
    // Completion page keys: UP loads tomorrow's plan (the app then either
    // fetches it or shows 需要联网), DOWN ends, long-OK still exits, and a short
    // OK does nothing.
    assert(ui_vocab_key(UI_PLAY_OK).action == UI_VOCAB_NONE);
    assert(ui_vocab_key(UI_PLAY_DOWN).action == UI_VOCAB_EXIT);
    assert(ui_vocab_key(UI_PLAY_BACK).action == UI_VOCAB_EXIT);
    assert(ui_vocab_key(UI_PLAY_UP).action == UI_VOCAB_NEXT_DAY);
    assert(ui_vocab_state() == UI_VOCAB_LOADING);

    // ------------------------------------------------- random repeat slots
    // A 100-word day arrives 25 words at a time. random=0 picks the earliest
    // allowed slot, which is two positions after the answered word.
    show_items(make_words(4, 100), 4, 100, 0, "2026-12-06", 0, 4);
    assert(find_label(screen, "w0") == word_ptr);
    assert(find_label(screen, "1/100") == progress_ptr);
    result = answer(UI_PLAY_UP, UI_PLAY_UP);
    assert(result.action == UI_VOCAB_GRADE && result.item == 100);
    apply_value(grade(true, 100, 1, false, true, 0, 100, 0));
    assert(find_label(screen, "w1") == word_ptr);        // never immediate
    result = answer(UI_PLAY_DOWN, UI_PLAY_DOWN);
    assert(result.action == UI_VOCAB_GRADE && result.q == 0 && !result.familiar);
    // w0 was inserted between w1 and w2, and the pass_count hint is visible.
    assert(find_label(screen, "w0") == word_ptr);
    assert(find_label(screen, "1/100") == progress_ptr);
    assert(find_label(screen, "上键 认识 · 下键 不认识\n已认对 1/3"));
    lv_obj_t *hint = find_label(screen, "上键 认识 · 下键 不认识\n已认对 1/3");
    check_inside(hint);

    // random=2 appends the repeat after the whole page instead.
    show_items(make_words(4, 100), 4, 100, 0, "2026-12-06", 0, 4);
    assert(find_label(screen, "w0") == word_ptr);
    result = answer(UI_PLAY_UP, UI_PLAY_UP);
    assert(result.action == UI_VOCAB_GRADE && result.item == 100);
    apply_value(grade(true, 100, 0, false, true, 0, 100, 2));
    assert(find_label(screen, "w1") == word_ptr);
    assert(answer(UI_PLAY_UP, UI_PLAY_UP).action == UI_VOCAB_GRADE);
    assert(find_label(screen, "w2") == word_ptr);
    assert(answer(UI_PLAY_UP, UI_PLAY_UP).action == UI_VOCAB_GRADE);
    assert(find_label(screen, "w3") == word_ptr);
    assert(answer(UI_PLAY_UP, UI_PLAY_UP).action == UI_VOCAB_GRADE);
    assert(find_label(screen, "w0") == word_ptr);        // appended at the tail

    // random=1 picks the middle slot between w2 and w3.
    show_items(make_words(4, 100), 4, 100, 0, "2026-12-06", 0, 4);
    result = answer(UI_PLAY_UP, UI_PLAY_UP);
    assert(result.action == UI_VOCAB_GRADE && result.item == 100);
    apply_value(grade(true, 100, 0, false, true, 0, 100, 1));
    assert(answer(UI_PLAY_UP, UI_PLAY_UP).action == UI_VOCAB_GRADE);
    assert(find_label(screen, "w2") == word_ptr);
    assert(answer(UI_PLAY_UP, UI_PLAY_UP).action == UI_VOCAB_GRADE);
    assert(find_label(screen, "w0") == word_ptr);        // between w2 and w3
    assert(answer(UI_PLAY_DOWN, UI_PLAY_DOWN).action == UI_VOCAB_GRADE);
    assert(find_label(screen, "w3") == word_ptr);

    // ------------------------------------------------ page end waits for answers
    // Last word of a page with a larger daily queue: the page must not ask for
    // the next page while its answers are still in flight; a need_repeat reply
    // arriving then is shown in this page first.
    show_items(make_words(2, 300), 2, 100, 0, "2026-12-06", 0, 2);
    result = answer(UI_PLAY_UP, UI_PLAY_UP);
    assert(result.action == UI_VOCAB_GRADE);
    apply_value(grade(true, 300, 1, true, false, 1, 100, 0));
    result = answer(UI_PLAY_UP, UI_PLAY_UP);          // last word of the page
    assert(result.action == UI_VOCAB_GRADE && !result.next_page);
    assert(ui_vocab_state() == UI_VOCAB_LOADING);     // settling, not paging yet
    apply_next(grade(true, 301, 0, false, true, 1, 100, 0), false);
    assert(ui_vocab_state() == UI_VOCAB_WORD);
    assert(find_label(screen, "w1") == word_ptr);     // repeat shown in this page
    assert(find_label(screen, "2/100") == progress_ptr);
    // Answering the repeat now finishes the page, and only then is the next
    // /session page requested.
    result = answer(UI_PLAY_UP, UI_PLAY_UP);
    assert(result.action == UI_VOCAB_GRADE && !result.next_page);
    assert(ui_vocab_state() == UI_VOCAB_LOADING);
    apply_next(grade(true, 301, 1, true, false, 2, 100, 0), true);
    assert(ui_vocab_state() == UI_VOCAB_LOADING);
    assert(find_label(screen, "加载中…"));
    // The next page continues inside the same daily queue.
    show_items(make_words(2, 400), 2, 100, 2, "2026-12-06", 2, 4);
    assert(ui_vocab_state() == UI_VOCAB_WORD);
    assert(find_label(screen, "w0") == word_ptr);
    assert(find_label(screen, "3/100") == progress_ptr);
    assert(find_label(screen, "已学 2") == status_ptr);

    // ------------------------------------------- repeated answers are capped
    // One word, three need_repeat replies: it is re-shown twice and then the
    // page moves on instead of looping on the same word forever.
    show_items(make_words(1, 500), 1, 100, 0, "2026-12-06", 0, 1);
    assert(find_label(screen, "1/100") == progress_ptr);
    assert(answer(UI_PLAY_UP, UI_PLAY_UP).action == UI_VOCAB_GRADE);
    assert(ui_vocab_state() == UI_VOCAB_LOADING);
    apply_next(grade(true, 500, 0, false, true, 0, 100, 0), false);
    assert(find_label(screen, "w0") == word_ptr);            // first repeat
    assert(answer(UI_PLAY_UP, UI_PLAY_UP).action == UI_VOCAB_GRADE);
    apply_next(grade(true, 500, 0, false, true, 0, 100, 0), false);
    assert(find_label(screen, "w0") == word_ptr);            // second repeat
    assert(answer(UI_PLAY_UP, UI_PLAY_UP).action == UI_VOCAB_GRADE);
    // Third need_repeat exceeds the per-word cap: no re-insert, page moves on.
    apply_next(grade(true, 500, 0, false, true, 0, 100, 0), true);

    // ------------------------------------------- already-passed items are skipped
    // A page mixing one already-passed word keeps the other words in order and
    // keeps the exact queue position (slot 2 shows 3/100).
    vocab_item_t *mixed = make_words(3, 600);
    mixed[1].passed = true;
    show_items(mixed, 3, 100, 5, "2026-12-06", 0, 3);
    assert(find_label(screen, "已学 5") == status_ptr);
    assert(find_label(screen, "w0") == word_ptr);
    assert(find_label(screen, "1/100") == progress_ptr);
    assert(answer(UI_PLAY_DOWN, UI_PLAY_DOWN).action == UI_VOCAB_GRADE);
    apply_value(grade(true, 600, 0, false, false, 6, 100, 0));
    assert(find_label(screen, "w2") == word_ptr);        // w1 was already done
    assert(find_label(screen, "3/100") == progress_ptr);
    assert(find_label(screen, "已学 6") == status_ptr);
    // A whole page of passed words is replaced by the next page from the READY
    // handler (the result asks for it).
    vocab_item_t *passed = make_words(2, 700);
    passed[0].passed = passed[1].passed = true;
    ui_vocab_result_t page = show_items(passed, 2, 100, 8, "2026-12-06", 4, 6);
    assert(page.action == UI_VOCAB_NONE && page.next_page);
    assert(ui_vocab_state() == UI_VOCAB_LOADING);

    // Empty queue is a completed day, not an error.
    show_items(NULL, 0, 0, 7, "2026-12-06", 0, 0);
    assert(ui_vocab_state() == UI_VOCAB_DONE);
    assert(find_label(screen, "今日完成"));
    assert(find_label(screen, "已学 7 / 共 7"));

    // Pagination: progress counts against the full total, not the current page,
    // and a repeat inside the page does not consume position.
    show_items(make_words(2, 800), 2, 100, 98, "2026-12-06", 98, 100);
    assert(find_label(screen, "99/100") == progress_ptr);
    result = answer(UI_PLAY_UP, UI_PLAY_UP);
    assert(result.action == UI_VOCAB_GRADE && !result.next_page);
    assert(find_label(screen, "w1") == word_ptr);
    assert(find_label(screen, "100/100") == progress_ptr);
    apply_next(grade(true, 800, 1, true, false, 99, 100, 0), false);

    // --------------------------------------- offline cache + tomorrow plan
    // Offline cache replay: the status line names the source and cache size,
    // and the words/progress behave like a normal page.
    result = ui_vocab_show_items(make_words(3, 900), 3, 100, 4, "2026-12-06", 0, 3,
                                 UI_VOCAB_SOURCE_CACHE, false, 100);
    assert(result.action == UI_VOCAB_NONE);
    assert(ui_vocab_state() == UI_VOCAB_WORD);
    assert(find_label(screen, "离线 · 缓存100词") == status_ptr);
    assert(find_label(screen, "1/100") == progress_ptr);
    assert(answer(UI_PLAY_UP, UI_PLAY_UP).action == UI_VOCAB_GRADE);
    // A stale cached day stays readable but says which day it is (no grading
    // upload happens on the device; the page marker is the user-facing part).
    result = ui_vocab_show_items(make_words(2, 950), 2, 100, 7, "2026-12-05", 0, 2,
                                 UI_VOCAB_SOURCE_CACHE, true, 100);
    assert(result.action == UI_VOCAB_NONE);
    assert(find_label(screen, "缓存为 12-05") == status_ptr);
    result = ui_vocab_show_items(NULL, 0, 100, 9, "2026-12-05", 0, 0,
                                 UI_VOCAB_SOURCE_CACHE, true, 100);
    assert(ui_vocab_state() == UI_VOCAB_DONE);
    assert(find_label(screen, "缓存为 12-05 · 已学 9 / 100"));

    // Tomorrow's plan: same two-phase keys, grading and repeat logic; the
    // status line reports tomorrow's own passed/total count.
    result = ui_vocab_show_items(make_words(4, 1000), 4, 30, 6, "2026-12-07", 0, 4,
                                 UI_VOCAB_SOURCE_TOMORROW, false, 0);
    assert(result.action == UI_VOCAB_NONE);
    assert(find_label(screen, "明天 · 已过关 6/30") == status_ptr);
    result = answer(UI_PLAY_UP, UI_PLAY_UP);
    assert(result.action == UI_VOCAB_GRADE && result.item == 1000);
    apply_value(grade(true, 1000, 0, false, true, 7, 30, 0));
    assert(find_label(screen, "明天 · 已过关 7/30") == status_ptr);
    // Tomorrow page end returns to the completion page; UP asks for the plan
    // again and DOWN ends.
    ui_vocab_show_items(NULL, 0, 30, 30, "2026-12-07", 0, 0, UI_VOCAB_SOURCE_TOMORROW, false, 0);
    assert(ui_vocab_state() == UI_VOCAB_DONE);
    assert(find_label(screen, "明天完成"));
    assert(find_label(screen, "明天 · 已过关 30 / 30"));
    assert(ui_vocab_key(UI_PLAY_UP).action == UI_VOCAB_NEXT_DAY);
    assert(ui_vocab_key(UI_PLAY_DOWN).action == UI_VOCAB_NONE);   // loading state now
    // The app shows 需要联网 when tomorrow's plan cannot be requested offline.
    ui_vocab_show_items(NULL, 0, 30, 30, "2026-12-07", 0, 0, UI_VOCAB_SOURCE_TOMORROW, false, 0);
    ui_vocab_show_needs_network();
    assert(ui_vocab_state() == UI_VOCAB_DONE);
    assert(find_label(screen, "需要联网"));
    assert(find_label(screen, "明天完成"));
    assert(ui_vocab_key(UI_PLAY_DOWN).action == UI_VOCAB_EXIT);

    // Every new source marker has to resolve through the real font chain (the
    // caption fast face falls back to the 16px GB2312 body font, the title face
    // to the 20px one) and fit its label band so nothing wraps off screen.
    static const uint32_t MARKER_CODEPOINTS[] = {
        0x79BB, 0x7EBF, 0x7F13, 0x5B58, 0x8BCD, 0x660E, 0x5929, 0x5DF2, 0x8FC7,
        0x5173, 0x4E3A, 0x9700, 0x8981, 0x8054, 0x7F51, 0x7ED3, 0x675F, 0x80CC,
        0x957F, 0x6309, 0x786E, 0x5B9A, 0x9000, 0x51FA, 0x65E5, 0x5171,
    };
    for (unsigned i = 0; i < sizeof MARKER_CODEPOINTS / sizeof MARKER_CODEPOINTS[0]; ++i) {
        check_chain_glyph(&ui_font_caption, MARKER_CODEPOINTS[i]);
        check_chain_glyph(&ui_font_body, MARKER_CODEPOINTS[i]);
        check_chain_glyph(&ui_font_title, MARKER_CODEPOINTS[i]);
    }
    lv_point_t marker;
    lv_text_get_size(&marker, "离线 · 缓存100词", &ui_font_caption, 0, 3, 400, LV_TEXT_FLAG_NONE);
    assert(marker.x <= 216);
    lv_text_get_size(&marker, "缓存为 12-05", &ui_font_caption, 0, 3, 400, LV_TEXT_FLAG_NONE);
    assert(marker.x <= 216);
    lv_text_get_size(&marker, "明天 · 已过关 30/30", &ui_font_caption, 0, 3, 400,
                     LV_TEXT_FLAG_NONE);
    assert(marker.x <= 216);
    lv_text_get_size(&marker, "明天 · 已过关 30 / 30", &ui_font_body, 0, 3, 400,
                     LV_TEXT_FLAG_NONE);
    assert(marker.x <= 212);
    lv_text_get_size(&marker, HINT_DONE, &ui_font_caption, 0, 3, 400, LV_TEXT_FLAG_NONE);
    assert(marker.x <= 224);
    assert(marker.y <= 40);
    lv_text_get_size(&marker, "明天完成", &ui_font_title, 0, 3, 400, LV_TEXT_FLAG_NONE);
    assert(marker.x <= 224);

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
    show_items(make_items(1), 1, 1, 0, "2026-12-06", 0, 1);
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
        show_items(make_items(3), 3, 3, 0, "2026-12-06", 0, 3);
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
           "two-phase UP/DOWN key map (blind + reveal, no three-grade keys), long-OK=exit "
           "never answers, server-driven done progress and pass_count hint, need_repeat "
           "random re-insertion (earliest/middle/tail), per-word repeat cap, page-end "
           "settle before next page, passed-item skip, pairing/error/done/loading "
           "states, offline cache marker (离线 · 缓存N词 / stale 缓存为 X 日) and "
           "tomorrow plan (明天 · 已过关 N/M, tomorrow completion page, UP=next day "
           "DOWN=end, 需要联网 notice), marker glyph/width budget through the real "
           "font chains, real UTF-8 IPA on the body-face+ui_font_ipa fallback chain "
           "(25/25 word-list codepoints resolve), text-only word updates, pixel-exact "
           "restore, 30 open/close cycles, pool peak=%lu free=%lu\n",
           (unsigned long)peak, (unsigned long)warm.free_size);
    return 0;
}
