// Vocabulary page (背单词) — full-screen overlay, same pattern as ui_card.c.
//
// 240x320 layout, nine objects total (1 screen + 8 labels), created once when
// the page opens. Every later state change only rewrites label text or toggles
// LV_OBJ_FLAG_HIDDEN; no object is created or deleted per word, and there is no
// timer or animation. The page frees its item array when it closes, so a
// repeated visit does not leave anything behind.
//
// Chinese glyphs come from the existing ui_font_* subsets plus their GB2312
// fallbacks; the big word uses the Latin-only ui_font_answer (or ui_font_body
// for words longer than one line), and the IPA string has already been
// transcribed to ASCII by the wire layer because no retained font has IPA.
#include "presentation/ui_vocab.h"
#include "presentation/ui_theme.h"
#include "presentation/ui_xiaozhi_theme.h"
#include "lvgl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCREEN_W 240

// Column layout (all labels are horizontally centred unless noted).
enum {
    TITLE_X = 14, TITLE_Y = 12, TITLE_W = 120,
    PROGRESS_X = 150, PROGRESS_Y = 15, PROGRESS_W = 76,
    WORD_X = 8, WORD_Y = 56, WORD_W = 224,
    PHONETIC_X = 12, PHONETIC_Y = 98, PHONETIC_W = 216,
    MESSAGE_X = 14, MESSAGE_Y = 118, MESSAGE_W = 212,
    GLOSS_X = 14, GLOSS_Y = 136, GLOSS_W = 212,
    HINT_X = 8, HINT_Y = 246, HINT_W = 224,
    STATUS_X = 12, STATUS_Y = 292, STATUS_W = 216,
};

#define VOCAB_WORD_FONT_MAX 12           // longer words use ui_font_body, not the 24px face

static const char *const HINT_WORD = "上键熟知 · 下键认识 · 确定忘记";

static struct {
    bool active;
    ui_vocab_state_t state;
    lv_obj_t *screen, *previous;
    lv_obj_t *title, *progress, *word, *phonetic, *hint, *status, *gloss, *message;
    vocab_item_t *items;
    uint16_t count, index, total, learned;
    uint16_t page_offset, next_offset;   // server pagination for the current page
    bool more;                           // more pages remain after this one
} S;

static void screen_loaded(lv_event_t *event) {
    lv_obj_t *screen = lv_event_get_target_obj(event);
    // Same board-level rounded corners as ui_card/ui_xiaozhi: keep the radius
    // but skip whole-screen clip_corner, which would need an intermediate layer.
    if (lv_obj_get_style_radius(screen, LV_PART_MAIN) <= 30)
        lv_obj_set_style_clip_corner(screen, false, LV_PART_MAIN);
}

static lv_obj_t *make_label(lv_obj_t *parent, int x, int y, int width, const lv_font_t *font,
                            uint32_t color, bool centered) {
    lv_obj_t *label = ui_theme_text(parent, "", x, y, width, font, color);
    if (centered) lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    return label;
}

static void set_visible(lv_obj_t *object, bool visible) {
    if (!object) return;
    if (visible)
        lv_obj_remove_flag(object, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(object, LV_OBJ_FLAG_HIDDEN);
}

static void reset_word_style(void) {
    lv_obj_set_style_text_color(S.word, lv_color_hex(XZ_UI_INK), 0);
    lv_obj_set_style_text_color(S.gloss, lv_color_hex(XZ_UI_INK), 0);
    lv_obj_set_style_text_font(S.message, &ui_font_body, 0);
    lv_obj_set_style_text_color(S.message, lv_color_hex(XZ_UI_MUTED), 0);
}

static void show_loading(void) {
    if (!S.active) return;
    reset_word_style();
    set_visible(S.progress, false);
    set_visible(S.word, false);
    set_visible(S.phonetic, false);
    set_visible(S.gloss, false);
    set_visible(S.status, false);
    set_visible(S.message, true);
    set_visible(S.hint, true);
    lv_obj_set_style_text_font(S.message, &ui_font_title, 0);
    lv_label_set_text(S.message, "加载中…");
    lv_label_set_text(S.hint, "长按确定返回");
    S.state = UI_VOCAB_LOADING;
}

static void show_done(void) {
    if (!S.active) return;
    reset_word_style();
    set_visible(S.progress, true);
    set_visible(S.phonetic, false);
    set_visible(S.gloss, false);
    set_visible(S.status, false);
    set_visible(S.message, true);
    set_visible(S.hint, true);
    set_visible(S.word, true);
    lv_obj_set_style_text_font(S.word, &ui_font_title, 0);
    lv_obj_set_style_text_color(S.word, lv_color_hex(XZ_UI_ACCENT), 0);
    lv_label_set_text(S.word, "今日完成");
    lv_label_set_text_fmt(S.progress, "%u/%u", S.total, S.total);
    lv_label_set_text_fmt(S.message, "已学 %u / 共 %u", S.learned, S.total);
    lv_label_set_text(S.hint, "任意键返回");
    S.state = UI_VOCAB_DONE;
}

static void show_word(void) {
    if (!S.active) return;
    reset_word_style();
    const vocab_item_t *item = &S.items[S.index];
    lv_obj_remove_flag(S.word, LV_OBJ_FLAG_HIDDEN);
    set_visible(S.progress, true);
    set_visible(S.phonetic, item->p[0] != '\0');
    set_visible(S.gloss, item->t[0] != '\0');
    set_visible(S.message, false);
    set_visible(S.hint, true);
    set_visible(S.status, true);
    lv_obj_set_style_text_font(S.word,
                               strlen(item->w) > VOCAB_WORD_FONT_MAX ? &ui_font_body
                                                                     : &ui_font_answer,
                               0);
    lv_label_set_text(S.word, item->w);
    lv_label_set_text(S.phonetic, item->p);
    lv_label_set_text(S.gloss, item->t);
    unsigned position = (unsigned)S.page_offset + S.index + 1;
    lv_label_set_text_fmt(S.progress, "%u/%u", position, (unsigned)S.total);
    lv_label_set_text_fmt(S.status, "已学 %u", (unsigned)S.learned);
    lv_label_set_text(S.hint, HINT_WORD);
    S.state = UI_VOCAB_WORD;
}

void ui_vocab_open(void) {
    if (S.active) return;
    S.previous = lv_screen_active();
    S.screen = ui_theme_screen();
    lv_obj_set_style_bg_color(S.screen, lv_color_hex(XZ_UI_BG), 0);
    lv_obj_add_event_cb(S.screen, screen_loaded, LV_EVENT_SCREEN_LOADED, NULL);

    S.title = make_label(S.screen, TITLE_X, TITLE_Y, TITLE_W, &ui_font_title, XZ_UI_INK, false);
    lv_label_set_text(S.title, "背单词");
    S.progress = make_label(S.screen, PROGRESS_X, PROGRESS_Y, PROGRESS_W, &ui_font_body,
                            XZ_UI_MUTED, true);
    S.word = make_label(S.screen, WORD_X, WORD_Y, WORD_W, &ui_font_answer, XZ_UI_INK, true);
    lv_label_set_long_mode(S.word, LV_LABEL_LONG_DOT);
    S.phonetic = make_label(S.screen, PHONETIC_X, PHONETIC_Y, PHONETIC_W, &ui_font_body,
                            XZ_UI_MUTED, true);
    lv_label_set_long_mode(S.phonetic, LV_LABEL_LONG_DOT);
    S.message = make_label(S.screen, MESSAGE_X, MESSAGE_Y, MESSAGE_W, &ui_font_body, XZ_UI_MUTED,
                           true);
    S.gloss = make_label(S.screen, GLOSS_X, GLOSS_Y, GLOSS_W, &ui_font_body, XZ_UI_INK, true);
    S.hint = make_label(S.screen, HINT_X, HINT_Y, HINT_W, &ui_font_caption, XZ_UI_MUTED, true);
    S.status = make_label(S.screen, STATUS_X, STATUS_Y, STATUS_W, &ui_font_caption, XZ_UI_MUTED,
                          true);

    lv_screen_load(S.screen);
    S.active = true;
    S.state = UI_VOCAB_CLOSED;
    show_loading();
}

void ui_vocab_close(void) {
    if (!S.active) return;
    if (S.items) free(S.items);
    if (S.previous && lv_obj_is_valid(S.previous)) lv_screen_load(S.previous);
    if (S.screen) lv_obj_delete(S.screen);
    memset(&S, 0, sizeof S);
    S.state = UI_VOCAB_CLOSED;
}

bool ui_vocab_is_active(void) { return S.active; }
ui_vocab_state_t ui_vocab_state(void) { return S.state; }

void ui_vocab_show_loading(void) { show_loading(); }

void ui_vocab_show_pairing(const char *code) {
    if (!S.active) return;
    reset_word_style();
    lv_obj_remove_flag(S.word, LV_OBJ_FLAG_HIDDEN);
    set_visible(S.progress, false);
    set_visible(S.phonetic, false);
    set_visible(S.status, true);
    set_visible(S.message, true);
    set_visible(S.gloss, true);
    set_visible(S.hint, true);
    lv_obj_set_style_text_font(S.word, &ui_font_answer, 0);
    lv_obj_set_style_text_color(S.word, lv_color_hex(XZ_UI_ACCENT), 0);
    lv_label_set_text(S.word, code && code[0] ? code : "------");
    lv_label_set_text(S.message, "手机配对码");
    lv_label_set_text(S.gloss, "用手机打开\nsocializing.rzh.email/vocab/\n输入配对码绑定设备");
    lv_label_set_text(S.hint, "绑定后按确定继续");
    lv_label_set_text(S.status, "长按确定退出");
    S.state = UI_VOCAB_PAIRING;
}

void ui_vocab_show_error(uint8_t error) {
    if (!S.active) return;
    reset_word_style();
    lv_obj_remove_flag(S.word, LV_OBJ_FLAG_HIDDEN);
    set_visible(S.progress, false);
    set_visible(S.phonetic, false);
    set_visible(S.gloss, false);
    set_visible(S.status, false);
    set_visible(S.message, true);
    set_visible(S.hint, true);
    lv_obj_set_style_text_font(S.word, &ui_font_title, 0);
    const char *title = "服务暂不可用";
    const char *detail = "稍后重试";
    if (error == VOCAB_ERROR_NETWORK) {
        title = "需要 Wi-Fi";
        detail = "确认 Wi-Fi 正常后按确定重试";
    } else if (error == VOCAB_ERROR_MEMORY) {
        title = "内存不足";
        detail = "稍后重试";
    }
    lv_label_set_text(S.word, title);
    lv_obj_set_style_text_color(S.message, lv_color_hex(XZ_UI_ACCENT), 0);
    lv_label_set_text(S.message, detail);
    lv_label_set_text(S.hint, "确定重试 · 长按确定返回");
    S.state = UI_VOCAB_ERROR;
}

void ui_vocab_show_items(vocab_item_t *items, uint16_t count, uint16_t total, uint16_t done,
                         const char *date, uint16_t offset, uint16_t next_offset) {
    (void)date;
    if (!S.active) {
        free(items);
        return;
    }
    if (S.items) free(S.items);
    S.items = items;
    S.count = count;
    S.index = 0;
    S.learned = done;
    S.total = total;
    S.page_offset = offset;
    S.next_offset = next_offset;
    if (S.total < offset + count) S.total = (uint16_t)(offset + count);
    // The page is complete but the daily queue continues on a later page.
    S.more = count > 0 && next_offset > offset && next_offset < S.total;
    if (!count || !items) {
        if (!S.total) S.total = done;
        show_done();
        return;
    }
    if (S.total < 1) S.total = 1;
    show_word();
}

void ui_vocab_grade_result(uint16_t done, uint16_t total) {
    if (!S.active) return;
    if (done > S.learned) S.learned = done;
    if (total > S.total) S.total = total;
    if (S.state == UI_VOCAB_WORD) lv_label_set_text_fmt(S.status, "已学 %u", (unsigned)S.learned);
}

static ui_vocab_result_t grade_word(uint8_t grade) {
    ui_vocab_result_t result = {.action = UI_VOCAB_GRADE, .item = S.items[S.index].i,
                                .grade = grade};
    // Advance immediately: the POST happens in the background and the page must
    // never wait for the network.
    if (S.learned < 0xFFFF) ++S.learned;
    ++S.index;
    if (S.index >= S.count) {
        // A page ends inside a larger daily queue: show "加载中…" and let the
        // app fetch the next page; otherwise the day is complete.
        if (S.more) {
            result.next_page = true;
            show_loading();
        } else {
            show_done();
        }
    } else {
        show_word();
    }
    return result;
}

static ui_vocab_result_t exit_page(void) {
    ui_vocab_result_t result = {.action = UI_VOCAB_EXIT};
    return result;
}

ui_vocab_result_t ui_vocab_key(ui_play_key_t key) {
    ui_vocab_result_t none = {.action = UI_VOCAB_NONE};
    if (!S.active) return none;
    switch (S.state) {
    case UI_VOCAB_WORD:
        // 上=熟知(Easy 4)，下=认识(Good 3)，确定短按=忘记(Again 1)。
        // 长按确定在 app_plays 里转成 UI_PLAY_BACK，只退出、绝不评分。
        if (key == UI_PLAY_UP) return grade_word(4);
        if (key == UI_PLAY_DOWN) return grade_word(3);
        if (key == UI_PLAY_OK) return grade_word(1);
        if (key == UI_PLAY_BACK) return exit_page();
        return none;
    case UI_VOCAB_DONE:
        return exit_page();              // any key returns to the menu
    case UI_VOCAB_ERROR:
        if (key == UI_PLAY_OK) {
            ui_vocab_result_t result = {.action = UI_VOCAB_RETRY};
            show_loading();
            return result;
        }
        if (key == UI_PLAY_BACK) return exit_page();
        return none;
    case UI_VOCAB_PAIRING:
        if (key == UI_PLAY_OK) {
            ui_vocab_result_t result = {.action = UI_VOCAB_CONTINUE};
            show_loading();
            return result;
        }
        if (key == UI_PLAY_BACK) return exit_page();
        return none;
    case UI_VOCAB_LOADING:
        if (key == UI_PLAY_BACK) return exit_page();
        return none;
    case UI_VOCAB_CLOSED:
    default:
        return none;
    }
}

static unsigned count_objects(lv_obj_t *object) {
    if (!object) return 0;
    unsigned count = 1;
    for (uint32_t i = 0; i < lv_obj_get_child_count(object); ++i)
        count += count_objects(lv_obj_get_child(object, i));
    return count;
}

unsigned ui_vocab_object_count(void) { return count_objects(S.screen); }
