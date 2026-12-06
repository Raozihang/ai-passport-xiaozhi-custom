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

// Server queue is configurable in the app (20/30/40/50 by default 30). 50 is
// the protocol cap; the item array is a transient session allocation (50 x
// sizeof(vocab_item_t) = 8.1 KiB) freed when the page closes.
#define XZ_VOCAB_MAX_ITEMS 50

typedef enum {
    XZ_VOCAB_EVENT_PAIRING = 0,  // code[] holds the pairing code
    XZ_VOCAB_EVENT_READY,        // items[]/count/total/done; caller owns items
    XZ_VOCAB_EVENT_GRADED,       // done/total from POST /grade
    XZ_VOCAB_EVENT_ERROR,        // error holds VOCAB_ERROR_*
} xz_vocab_event_kind_t;

typedef struct {
    uint8_t kind;                // xz_vocab_event_kind_t
    uint8_t error;               // vocab_error_t
    uint16_t count, total, done;
    char code[8];
    char date[12];
    vocab_item_t *items;         // READY only; caller frees with xz_vocab_items_free()
} xz_vocab_event_t;

// Create the worker on first use and request register+session (or session when
// a token is already stored). Safe to call again to retry after an error.
bool xz_vocab_fetch(void);

// User confirmed the pairing code: clear the pending flag and fetch the queue.
bool xz_vocab_continue(void);

// Queue one rating (4 = Easy, 3 = Good, 1 = Again). Never blocks; returns false
// when the small retry queue is full (the rating is then dropped and logged).
bool xz_vocab_grade(uint16_t item, uint8_t grade);

// Non-blocking drain of finished network events. READY transfers item ownership.
bool xz_vocab_poll(xz_vocab_event_t *event);

// The page was left. In-flight HTTP still finishes (so a just-rated word is not
// lost), but its events are discarded. Queued READY payloads are freed.
void xz_vocab_cancel(void);

void xz_vocab_items_free(vocab_item_t *items);
