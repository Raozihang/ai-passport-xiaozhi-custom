#pragma once
#include "services/vocab_wire.h"
#include <stdbool.h>
#include <stdint.h>

// Vocabulary page client for https://socializing.rzh.email/vocab/api.
//
// The page never blocks the LVGL/voice workers: one long-lived FreeRTOS task
// owns NVS identity, HTTP/HTTPS and cJSON, and every result crosses back through
// a FreeRTOS queue as xz_vocab_event_t. The app worker (which holds the LVGL
// lock) drains it with xz_vocab_poll() and updates the existing labels.
//
// The token is the day-to-day identity of the card and is kept in the default
// "nvs" partition. First use registers the device MAC and shows the returned
// pairing code; the user confirms with OK before the first session is fetched.
// The same token authorizes the owner firmware update service.

// One NUL-terminated /device token, matching shared/update/ota_format.h.
#define XZ_VOCAB_TOKEN_BYTES 65

// Copy the stored token without touching the worker's in-memory identity, so
// the XiaoZhi update worker can call this from a different task. False when the
// card has not registered yet; `token` is then empty.
bool xz_vocab_token(char token[XZ_VOCAB_TOKEN_BYTES]);

// The daily queue can be up to 100+ words, so it is fetched 25 words per page
// (?offset=N&limit=25). The item array is a transient page allocation (25 x
// sizeof(vocab_item_t) = ~4 KiB) freed when the page closes.
#define XZ_VOCAB_MAX_ITEMS 25
#define XZ_VOCAB_PAGE_LIMIT 25

// Repeated handling lives in the page, not here: a need_repeat=true answer is
// re-inserted by the UI into today's remaining queue at a random later slot.
// The queue above the page (GET /session) is the only source of words, and
// items the server reports as already passed are skipped by the page.
typedef enum {
    XZ_VOCAB_EVENT_PAIRING = 0,  // code[] holds the pairing code
    XZ_VOCAB_EVENT_READY,        // items[]/count/total/done; caller owns items
    XZ_VOCAB_EVENT_GRADED,       // one /grade answer finished (ok=false on failure)
    XZ_VOCAB_EVENT_ERROR,        // error holds VOCAB_ERROR_*
} xz_vocab_event_kind_t;

// Where the words on a READY page came from. The page shows its source so the
// user knows an offline day came from the local cache (and how stale it is),
// and so the app can offer tomorrow's plan only while online.
typedef enum {
    XZ_VOCAB_SOURCE_ONLINE = 0,  // live /session (or the snapshot just fetched)
    XZ_VOCAB_SOURCE_CACHE,       // today's queue replayed from the NVS cache
    XZ_VOCAB_SOURCE_TOMORROW,    // GET /session?day_offset=1 plan
} xz_vocab_source_t;

typedef struct {
    uint8_t kind;                // xz_vocab_event_kind_t
    uint8_t error;               // vocab_error_t
    // GRADED: the POST succeeded and its 200 body parsed. A failed POST is still
    // delivered (ok=0) so the page can resolve its pending-answer counter and
    // never stalls waiting for a reply that will not come.
    uint8_t ok;
    uint8_t passed;              // GRADED: this word is done for today
    uint8_t need_repeat;         // GRADED: show this word again later today
    uint8_t source;              // READY: xz_vocab_source_t
    uint8_t stale;               // READY: cache day is not today
    uint16_t cached_count;       // READY: words held by the offline cache
    uint16_t item;               // GRADED: word index this answer belongs to
    uint16_t pass_count;         // GRADED: per-word recognitions today (0..3)
    uint16_t count;              // READY: words in this page
    uint16_t total;              // READY/GRADED: today's queue length
    uint16_t done;               // READY/GRADED: distinct words passed today
    uint16_t offset, next_offset; // READY: page start and the next page to fetch
    char code[8];
    char date[12];
    vocab_item_t *items;         // READY only; caller frees with xz_vocab_items_free()
} xz_vocab_event_t;

// Create the worker on first use and request register+session (or session when
// a token is already stored). Starts again at the first page (offset 0).
bool xz_vocab_fetch(void);

// User confirmed the pairing code: clear the pending flag and fetch page one.
bool xz_vocab_continue(void);

// Current page finished and more words remain: fetch the next page (the client
// remembers the server's next_offset). False when the day is complete.
bool xz_vocab_next_page(void);

// Error page confirm: retry the page that failed, not the first page.
bool xz_vocab_retry(void);

// Start tomorrow's plan (GET /session?day_offset=1). Returns false without
// queueing anything when the network is down or the worker is unavailable, so
// the page can say "需要联网" instead of showing a request error.
bool xz_vocab_next_day(void);

// Queue one answer: q=1 "认识" / q=0 "不认识" from the blind phase, plus
// familiar=1 when the reveal phase chose "太熟悉了". Never blocks; returns
// false when the small retry queue is full (the answer is then dropped/logged).
bool xz_vocab_grade(uint16_t item, uint8_t q, bool familiar);

// Non-blocking drain of finished network events. READY transfers item ownership.
bool xz_vocab_poll(xz_vocab_event_t *event);

// The page was left. In-flight HTTP still finishes (so a just-rated word is not
// lost), queued READY payloads are freed, and an offline answer queue that has
// not been uploaded yet gets one best-effort /grade/batch flush in the
// background before the worker retires.
void xz_vocab_cancel(void);

void xz_vocab_items_free(vocab_item_t *items);
