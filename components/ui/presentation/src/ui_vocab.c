// Vocabulary page (背单词) — full-screen overlay, same pattern as ui_card.c.
//
// 240x320 layout, nine objects total (1 screen + 8 labels), created once when
// the page opens. Every later state change only rewrites label text or toggles
// LV_OBJ_FLAG_HIDDEN; no object is created or deleted per word, and there is no
// timer or animation. The page frees its item array when it closes, so a
// repeated visit does not leave anything behind.
//
// Each word has two phases: blind (word/phonetic only; UP=认识 DOWN=不认识, no
// request) and reveal (gloss visible; UP=太熟悉了 DOWN=下一个, one /grade POST).
// The page never waits for the network: it advances immediately and keeps a
// small "answers outstanding" counter. When the queue of a page runs out it
// waits for those answers before asking the app for the next /session page, so
// a need_repeat word is re-inserted into this page's remaining queue (random
// slot, never immediately adjacent) and shown before paging on.
//
// Chinese glyphs come from the existing ui_font_* subsets plus their GB2312
// fallbacks; the big word uses the Latin-only ui_font_answer (or ui_font_body
// for words longer than one line). The phonetic line keeps the server's real
// IPA: its label uses a writable copy of ui_font_body whose fallback chain adds
// the runtime-only 16px ui_font_ipa subset (/ˈsɪstəm/ instead of "sistem").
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
#define VOCAB_REPEAT_FLAG 0x8000u        // queue entry: a re-inserted occurrence
#define VOCAB_PASS_TARGET 3              // recognitions the server needs per word

// Writable body-face copy for the phonetic label only: LVGL searches the primary
// font first and follows .fallback per code point, so the IPA glyphs come from
// the runtime-only ui_font_ipa subset while line metrics stay ui_font_body's.
static lv_font_t s_phonetic_font;

static const char *const HINT_BLIND = "上键 认识 · 下键 不认识";
static const char *const HINT_REVEAL = "上键 太熟悉了 · 下键 下一个";
static const char *const HINT_DONE = "上键 背明天 · 下键 结束\n长按确定退出";

static struct {
    bool active;
    ui_vocab_state_t state;
    lv_obj_t *screen, *previous;
    lv_obj_t *title, *progress, *word, *phonetic, *hint, *status, *gloss, *message;
    vocab_item_t *items;                 // this /session page, as received (owned)
    uint16_t item_count;                 // page slots (including already-passed ones)
    uint16_t order[UI_VOCAB_QUEUE_MAX];  // queue of page slots; high bit = repeat
    uint8_t passes[UI_VOCAB_PAGE_MAX];   // per page slot: recognitions today
    uint8_t repeats[UI_VOCAB_PAGE_MAX];  // per page slot: local re-insertions done
    uint16_t count, index;               // queue length and the slot being shown
    uint16_t total, learned;             // learned = distinct words passed today
    uint16_t page_offset, next_offset;   // server pagination for the current page
    bool more;                           // more pages remain after this one
    bool revealed;                       // blind phase done; gloss is visible
    uint8_t q;                           // blind answer: 1 = 认识, 0 = 不认识
    uint8_t outstanding;                 // submitted answers without a /grade result
    bool settling;                       // page body done; waiting for those results
    uint8_t source;                      // ui_vocab_source_t of the current page
    bool cache_stale;                    // cache replay: cached day is not today
    uint16_t cached_count;               // cache replay: words held by the cache
    char cache_date[12];                 // cache replay: cached "YYYY-MM-DD"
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

// "YYYY-MM-DD" -> "MM-DD" for the compact stale-cache marker; a short/absent
// date is shown unchanged instead of pointing past the buffer.
static const char *cache_day_short(void) {
    return strlen(S.cache_date) >= 10 ? S.cache_date + 5 : S.cache_date;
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
    lv_label_set_text_fmt(S.progress, "%u/%u", S.total, S.total);
    if (S.source == UI_VOCAB_SOURCE_TOMORROW) {
        lv_label_set_text(S.word, "明天完成");
        lv_label_set_text_fmt(S.message, "明天 · 已过关 %u / %u", S.learned, S.total);
    } else {
        lv_label_set_text(S.word, "今日完成");
        if (S.source == UI_VOCAB_SOURCE_CACHE) {
            if (S.cache_stale)
                lv_label_set_text_fmt(S.message, "缓存为 %s · 已学 %u / %u", cache_day_short(),
                                      S.learned, S.total);
            else
                lv_label_set_text_fmt(S.message, "离线 · 已学 %u / 共 %u", S.learned, S.total);
        } else {
            lv_label_set_text_fmt(S.message, "已学 %u / 共 %u", S.learned, S.total);
        }
    }
    lv_label_set_text(S.hint, HINT_DONE);
    S.state = UI_VOCAB_DONE;
}

static void set_status(void) {
    if (S.source == UI_VOCAB_SOURCE_TOMORROW) {
        lv_label_set_text_fmt(S.status, "明天 · 已过关 %u/%u", S.learned, S.total);
    } else if (S.source == UI_VOCAB_SOURCE_CACHE) {
        if (S.cache_stale)
            lv_label_set_text_fmt(S.status, "缓存为 %s", cache_day_short());
        else
            lv_label_set_text_fmt(S.status, "离线 · 缓存%u词", S.cached_count);
    } else {
        lv_label_set_text_fmt(S.status, "已学 %u", S.learned);
    }
}

static void show_word(void) {
    if (!S.active || !S.count) return;
    reset_word_style();
    uint16_t slot = S.order[S.index] & ~VOCAB_REPEAT_FLAG;
    const vocab_item_t *item = &S.items[slot];
    S.revealed = false;
    S.q = 0;
    lv_obj_remove_flag(S.word, LV_OBJ_FLAG_HIDDEN);
    set_visible(S.progress, true);
    set_visible(S.phonetic, item->p[0] != '\0');
    // Blind phase: never render the meaning (and no hidden-but-painted label).
    set_visible(S.gloss, false);
    set_visible(S.message, false);
    set_visible(S.hint, true);
    set_visible(S.status, true);
    lv_obj_set_style_text_font(S.word,
                               strlen(item->w) > VOCAB_WORD_FONT_MAX ? &ui_font_body
                                                                     : &ui_font_answer,
                               0);
    lv_label_set_text(S.word, item->w);
    lv_label_set_text(S.phonetic, item->p);
    lv_label_set_text(S.gloss, "");
    // The page-slot position is exact even when repeats are interleaved: a
    // repeat keeps the position of the word it repeats.
    unsigned position = (unsigned)S.page_offset + slot + 1;
    if (position > S.total) position = S.total;
    lv_label_set_text_fmt(S.progress, "%u/%u", position, (unsigned)S.total);
    set_status();
    if (S.passes[slot])
        lv_label_set_text_fmt(S.hint, "%s\n已认对 %u/%u", HINT_BLIND,
                              (unsigned)S.passes[slot], VOCAB_PASS_TARGET);
    else
        lv_label_set_text(S.hint, HINT_BLIND);
    S.state = UI_VOCAB_WORD;
}

// Second phase: the user answered 认识/不认识 blindly; show the meaning and let
// them choose 下一个 or 太熟悉了. No request is sent in the blind phase.
static void reveal_word(uint8_t q) {
    if (!S.active || S.state != UI_VOCAB_WORD || S.revealed) return;
    uint16_t slot = S.order[S.index] & ~VOCAB_REPEAT_FLAG;
    const vocab_item_t *item = &S.items[slot];
    S.q = q;
    S.revealed = true;
    set_visible(S.gloss, item->t[0] != '\0');
    lv_label_set_text(S.gloss, item->t);
    lv_label_set_text(S.hint, HINT_REVEAL);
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
    // Only the phonetic line needs the IPA fallback; the rest keep the plain
    // body face so no other label changes shape.
    s_phonetic_font = ui_font_body;
    s_phonetic_font.fallback = &ui_font_ipa;
    S.phonetic = make_label(S.screen, PHONETIC_X, PHONETIC_Y, PHONETIC_W, &s_phonetic_font,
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

void ui_vocab_show_needs_network(void) {
    if (!S.active) return;
    // Only reachable from the completion page's UP action: restore that page
    // (the UP already switched it to loading) and show the notice instead of a
    // request error, because tomorrow's plan is never available offline.
    show_done();
    lv_obj_set_style_text_color(S.message, lv_color_hex(XZ_UI_ACCENT), 0);
    lv_label_set_text(S.message, "需要联网");
}

ui_vocab_result_t ui_vocab_show_items(vocab_item_t *items, uint16_t count, uint16_t total,
                                      uint16_t done, const char *date, uint16_t offset,
                                      uint16_t next_offset, uint8_t source, bool cache_stale,
                                      uint16_t cached_count) {
    ui_vocab_result_t result = {.action = UI_VOCAB_NONE};
    if (!S.active) {
        free(items);
        return result;
    }
    if (S.items) free(S.items);
    uint16_t page_count = count > UI_VOCAB_PAGE_MAX ? UI_VOCAB_PAGE_MAX : count;
    S.items = items;
    S.item_count = items ? page_count : 0;
    S.count = 0;
    S.index = 0;
    S.learned = done;
    S.total = total;
    S.page_offset = offset;
    S.next_offset = next_offset;
    S.outstanding = 0;
    S.settling = false;
    S.revealed = false;
    S.q = 0;
    S.source = source;
    S.cache_stale = cache_stale;
    S.cached_count = cached_count;
    S.cache_date[0] = '\0';
    if (date) {
        size_t n = strlen(date);
        if (n >= sizeof S.cache_date) n = sizeof S.cache_date - 1;
        memcpy(S.cache_date, date, n);
        S.cache_date[n] = '\0';
    }
    memset(S.passes, 0, sizeof S.passes);
    memset(S.repeats, 0, sizeof S.repeats);
    if (S.total < (unsigned)offset + page_count) S.total = (uint16_t)(offset + page_count);
    // The page is complete but the daily queue continues on a later page.
    S.more = next_offset > offset && next_offset < S.total;
    if (S.items) {
        for (uint16_t i = 0; i < S.item_count; ++i) {
            S.passes[i] = S.items[i].pass_count;
            // Already passed today: the server keeps it in the frozen queue, but
            // showing it again would be a duplicate (e.g. after a local repeat).
            if (S.items[i].passed) continue;
            S.order[S.count++] = i;
        }
    }
    if (!S.count) {
        if (!S.total) S.total = done;
        if (S.more) {
            // Every word of this page was already done: silently take the next.
            result.next_page = true;
            show_loading();
            return result;
        }
        show_done();
        return result;
    }
    if (S.total < 1) S.total = 1;
    show_word();
    return result;
}

// Re-insert the answered word into this page's remaining queue. The slot is at
// least one word past the current one (random), and each word is re-inserted at
// most UI_VOCAB_REPEAT_MAX times per visit so a user who keeps answering
// 不认识 cannot loop on one word.
static void insert_repeat(uint16_t item, uint8_t pass_count, uint32_t random) {
    // While settling the page body is gone but the queue is still the same page:
    // a late need_repeat is appended after the last word (position count).
    if (!S.items || (S.state != UI_VOCAB_WORD && !S.settling)) return;
    int slot = -1;
    for (uint16_t i = 0; i < S.item_count; ++i)
        if (S.items[i].i == item) {
            slot = (int)i;
            break;
        }
    if (slot < 0) return;
    if (pass_count > S.passes[slot]) S.passes[slot] = pass_count;
    if (S.repeats[slot] >= UI_VOCAB_REPEAT_MAX) return;
    if (S.count >= UI_VOCAB_QUEUE_MAX) return;
    uint16_t low = (uint16_t)(S.index + 1);
    if (low > S.count) low = S.count;
    uint16_t span = (uint16_t)(S.count - low) + 1;
    uint16_t pos = span > 1 ? (uint16_t)(low + random % span) : low;
    memmove(&S.order[pos + 1], &S.order[pos], (size_t)(S.count - pos) * sizeof S.order[0]);
    S.order[pos] = (uint16_t)(slot | VOCAB_REPEAT_FLAG);
    ++S.count;
    ++S.repeats[slot];
}

// The page body is done. Show a re-inserted repeat if one was queued while the
// answers were in flight, otherwise ask for the next page or finish the day.
static ui_vocab_result_t finish_page(void) {
    ui_vocab_result_t result = {.action = UI_VOCAB_NONE};
    S.settling = false;
    if (S.index < S.count) {
        show_word();
        return result;
    }
    if (S.more) {
        result.next_page = true;
        show_loading();
        return result;
    }
    show_done();
    return result;
}

ui_vocab_result_t ui_vocab_grade_result(const ui_vocab_grade_t *grade) {
    ui_vocab_result_t result = {.action = UI_VOCAB_NONE};
    if (!S.active || !grade) return result;
    if (S.outstanding) --S.outstanding;
    if (grade->ok) {
        // Progress is server-authoritative: done counts distinct passed words.
        if (grade->done > S.learned) S.learned = grade->done;
        if (grade->total > S.total) S.total = grade->total;
        if (grade->need_repeat && !grade->passed)
            insert_repeat(grade->item, (uint8_t)(grade->pass_count > VOCAB_PASS_TARGET
                                                     ? VOCAB_PASS_TARGET
                                                     : grade->pass_count),
                          grade->random);
        if (S.state == UI_VOCAB_WORD) set_status();
    }
    if (S.settling && !S.outstanding) return finish_page();
    return result;
}

ui_vocab_result_t ui_vocab_grade_dropped(void) {
    ui_vocab_result_t result = {.action = UI_VOCAB_NONE};
    if (!S.active) return result;
    if (S.outstanding) --S.outstanding;
    if (S.settling && !S.outstanding) return finish_page();
    return result;
}

static ui_vocab_result_t answer_word(bool familiar) {
    if (!S.active || !S.count) {
        ui_vocab_result_t none = {.action = UI_VOCAB_NONE};
        return none;
    }
    uint16_t slot = S.order[S.index] & ~VOCAB_REPEAT_FLAG;
    ui_vocab_result_t result = {.action = UI_VOCAB_GRADE, .item = S.items[slot].i,
                                .q = S.q, .familiar = familiar};
    // Advance immediately: the POST happens in the background and the page must
    // never wait for the network.
    if (S.outstanding < 0xFF) ++S.outstanding;
    ++S.index;
    if (S.index >= S.count) {
        if (S.outstanding) {
            // Wait for the answers of this page before deciding whether a
            // repeat must be shown or the next /session page is needed.
            S.settling = true;
            show_loading();
            return result;
        }
        ui_vocab_result_t end = finish_page();
        result.next_page = end.next_page;
        return result;
    }
    show_word();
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
        // Two phases: blind (UP=认识, DOWN=不认识, gloss hidden, no request)
        // then reveal (UP=太熟悉了, DOWN=下一个, sends q + familiar). A short
        // OK does nothing: there are no three-way rating keys anymore.
        if (!S.revealed) {
            if (key == UI_PLAY_UP) { reveal_word(1); return none; }
            if (key == UI_PLAY_DOWN) { reveal_word(0); return none; }
            if (key == UI_PLAY_BACK) return exit_page();
            return none;
        }
        if (key == UI_PLAY_UP) return answer_word(true);
        if (key == UI_PLAY_DOWN) return answer_word(false);
        if (key == UI_PLAY_BACK) return exit_page();
        return none;
    case UI_VOCAB_DONE:
        // UP loads tomorrow's plan, DOWN ends, long-OK still exits; short OK is
        // ignored so the completion screen is not dismissed by an accidental tap.
        if (key == UI_PLAY_UP) {
            ui_vocab_result_t result = {.action = UI_VOCAB_NEXT_DAY};
            show_loading();
            return result;
        }
        if (key == UI_PLAY_DOWN || key == UI_PLAY_BACK) return exit_page();
        return none;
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
        // Includes the settle window: only the long-press exit is accepted.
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
