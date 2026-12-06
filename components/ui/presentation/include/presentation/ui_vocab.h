#pragma once
#include "presentation/ui_play_key.h"
#include "services/vocab_wire.h"
#include <stdbool.h>
#include <stdint.h>

// Vocabulary page (背单词) overlay for the 240x320 XiaoZhi screen.
//
// Same overlay contract as the name card: opening records the current screen,
// builds one screen and loads it; closing loads the previous screen and deletes
// the whole subtree, so repeated visits leave nothing behind. The nine objects
// (one screen + eight labels) are created once; every state change only calls
// lv_label_set_text / toggles LV_OBJ_FLAG_HIDDEN, never rebuilds the page.
// There is no LVGL timer or animation: the network worker posts events and the
// app worker applies them under the LVGL lock.
//
// Two phases per word:
//  1. blind:   only the word/phonetic are visible; UP = 认识 (q=1),
//              DOWN = 不认识 (q=0). No request is sent yet.
//  2. reveal:  the gloss is shown; UP = 太熟悉了 (a="familiar"),
//              DOWN = 下一个 (a="next") sends the single /grade answer.
// Long-OK is exit in every state and never answers.
//
// A need_repeat answer is re-inserted into the page's remaining queue at a
// random later slot (at least one word of distance), and a page is not ended
// while answers are still in flight, so a word that must be asked again is
// always shown before the next /session page is requested.
//
// All functions require the LVGL lock and are meant to run in the LVGL/app
// worker task.

typedef enum {
    UI_VOCAB_CLOSED = 0,
    UI_VOCAB_LOADING,
    UI_VOCAB_PAIRING,
    UI_VOCAB_WORD,
    UI_VOCAB_DONE,
    UI_VOCAB_ERROR,
} ui_vocab_state_t;

// Where the page's words came from; drives the small source marker (offline
// cache note / tomorrow progress) without adding any new object to the screen.
typedef enum {
    UI_VOCAB_SOURCE_ONLINE = 0,  // live day queue
    UI_VOCAB_SOURCE_CACHE,       // replay of today's offline cache
    UI_VOCAB_SOURCE_TOMORROW,    // tomorrow's plan (day_offset=1)
} ui_vocab_source_t;

typedef enum {
    UI_VOCAB_NONE = 0,
    UI_VOCAB_GRADE,     // result.item/q/familiar must be submitted in the background
    UI_VOCAB_EXIT,      // leave the page and return to the menu
    UI_VOCAB_RETRY,     // error page: fetch again
    UI_VOCAB_CONTINUE,  // pairing page: the code was read, fetch the queue
    UI_VOCAB_NEXT_DAY,  // completion page UP: load tomorrow's plan
} ui_vocab_action_t;

// The page's local queue is one /session page (at most 25 words) plus re-inserted
// repeats of those words. Repeats use queue slots, not copies of the item data.
#define UI_VOCAB_PAGE_MAX 25
#define UI_VOCAB_QUEUE_MAX 50
// Each word may be re-inserted at most this many times per visit; a user who
// keeps answering 不认识 must not loop on one word forever.
#define UI_VOCAB_REPEAT_MAX 2

typedef struct {
    uint8_t action;     // ui_vocab_action_t
    uint16_t item;      // server id of the word being answered
    uint8_t q;          // blind-phase answer: 1 = 认识, 0 = 不认识
    bool familiar;      // reveal-phase answer: 太熟悉了 (UP) vs 下一个 (DOWN)
    bool next_page;     // the page is complete and more words remain: fetch next
} ui_vocab_result_t;

// One finished /grade answer, applied by the app worker under the LVGL lock.
typedef struct {
    bool ok;            // the POST succeeded and its 200 body parsed
    uint16_t item;      // word the answer belongs to
    uint16_t pass_count;// this word's recognitions today (feeds 已认对 N/3)
    uint16_t done;      // distinct words passed today (progress)
    uint16_t total;     // today's queue length
    bool passed;        // this word is done for today
    bool need_repeat;   // this word must be shown again later today
    // Entropy supplied by the app (esp_random()) for the re-insertion slot. The
    // page itself stays deterministic so the native tests can pin the position.
    uint32_t random;
} ui_vocab_grade_t;

void ui_vocab_open(void);
void ui_vocab_close(void);
bool ui_vocab_is_active(void);
ui_vocab_state_t ui_vocab_state(void);

// Events from the network worker, applied by the app worker.
void ui_vocab_show_loading(void);
void ui_vocab_show_pairing(const char *code);
// Takes ownership of items (free()d on close or on the next page). offset and
// next_offset come from the server page; next_offset < total means more pages.
// Items the server reports as already passed are dropped. When a whole page is
// dropped that way, the result asks for the next page (or finishes the day).
// source says whether this is the live queue, an offline cache replay or the
// tomorrow plan; cache_stale marks a cached day that is not today (still
// readable, shown as "缓存为 X 日"); cached_count is the cache size (0 for
// online/tomorrow) and is shown as "离线 · 缓存N词".
ui_vocab_result_t ui_vocab_show_items(vocab_item_t *items, uint16_t count, uint16_t total,
                                      uint16_t done, const char *date, uint16_t offset,
                                      uint16_t next_offset, uint8_t source, bool cache_stale,
                                      uint16_t cached_count);
void ui_vocab_show_error(uint8_t error);                 // vocab_error_t
// Completion page: UP asked for tomorrow's plan but there is no network. Keeps
// the completion screen and shows "需要联网" instead of a request error page.
void ui_vocab_show_needs_network(void);
// Applies one /grade result. The returned result may carry next_page=true when
// this was the last awaited answer of a page that has more pages behind it.
ui_vocab_result_t ui_vocab_grade_result(const ui_vocab_grade_t *grade);
// The answer could not even be queued for the network worker (queue full or no
// worker): resolve it as a failed answer so the page cannot wait forever. Like
// ui_vocab_grade_result() it may return next_page=true.
ui_vocab_result_t ui_vocab_grade_dropped(void);

// Maps one key press to a page action (see the two-phase contract above).
ui_vocab_result_t ui_vocab_key(ui_play_key_t key);

// Test/debug hook: number of objects owned by the page screen (0 when closed).
unsigned ui_vocab_object_count(void);
