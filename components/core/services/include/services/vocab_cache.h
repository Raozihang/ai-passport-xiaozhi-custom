#pragma once
#include "services/vocab_wire.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Offline vocabulary cache: the compact on-NVS encoding of one day's queue, the
// local pass rule used while offline, and the persistent retry queue of answers
// that could not be submitted. Pure logic only (no ESP-IDF/NVS), so the native
// tests can pin every boundary without a device.
//
// One day is stored as a small metadata blob plus at most four page blobs of 25
// words each (page aligned with the UI/API page so an offline page is exactly
// one blob). Per word the encoding keeps i, w, p, t and the server's
// pass_count/passed state; p and t are cut on a UTF-8 boundary to the caps the
// metadata records, so a tighter flash budget only shortens glosses/phonetics
// instead of dropping words.

#define VOCAB_CACHE_MAX_WORDS 100
#define VOCAB_CACHE_CHUNK_WORDS 25
#define VOCAB_CACHE_MAX_CHUNKS (VOCAB_CACHE_MAX_WORDS / VOCAB_CACHE_CHUNK_WORDS)
// Worst case with 48-byte phonetic and 48-byte gloss caps:
// 25 * (2 + 1 + 1 + 24 + 1 + 48 + 1 + 48) = 3150 bytes.
#define VOCAB_CACHE_CHUNK_BYTES 3200
#define VOCAB_CACHE_META_BYTES 64
#define VOCAB_CACHE_STATES_BYTES (16 + VOCAB_CACHE_MAX_WORDS)
// One offline day is at most 100 words, so a 100-entry FIFO covers a full
// cache-free day plus repeats; deeper queues only cost page-time RAM and NVS.
#define VOCAB_GRADE_QUEUE_MAX 100
#define VOCAB_GRADE_QUEUE_BYTES (16 + VOCAB_GRADE_QUEUE_MAX * 4)
#define VOCAB_CACHE_DATE_BYTES 11
#define VOCAB_CACHE_VERSION_BYTES 32

typedef struct {
    uint16_t done;                      // distinct words passed when cached
    uint16_t total;                     // server day total (may exceed count)
    uint16_t count;                     // words actually stored (<= 100)
    uint8_t chunks;                     // stored page blobs
    uint8_t phonetic_cap;               // UTF-8 bytes kept from p
    uint8_t gloss_cap;                  // UTF-8 bytes kept from t
    bool truncated;                     // server day had more words than stored
    char date[VOCAB_CACHE_DATE_BYTES];  // server "YYYY-MM-DD"
    char version[VOCAB_CACHE_VERSION_BYTES]; // server queue version
} vocab_cache_meta_t;

size_t vocab_cache_encode_meta(const vocab_cache_meta_t *meta, uint8_t *out, size_t cap);
bool vocab_cache_decode_meta(const uint8_t *data, size_t len, vocab_cache_meta_t *meta);
// FNV-1a over date+version: ties the local progress/queue to one cache image.
uint32_t vocab_cache_stamp(const vocab_cache_meta_t *meta);
bool vocab_cache_same_day(const char *date, const char *today);

// ---- page blobs -----------------------------------------------------------
// Append one word to an encoded page (call with *len = 0 for a new page).
bool vocab_cache_chunk_append(uint8_t *out, size_t *len, size_t cap,
                              const vocab_cache_meta_t *meta, const vocab_item_t *item);
// Decode a complete page blob into items; returns the item count or -1.
int vocab_cache_chunk_decode(const uint8_t *data, size_t len, vocab_item_t *items,
                             unsigned max_items);

// ---- offline learning state (one byte per cached word) --------------------
// bits 0-1: recognitions today (0..3); bit2: a "不认识" was answered;
// bit3: this word passed while offline; bit4: seeded from the cached snapshot.
enum {
    VOCAB_CACHE_STATE_REPS = 0x03,
    VOCAB_CACHE_STATE_FAILED = 0x04,
    VOCAB_CACHE_STATE_PASSED = 0x08,
    VOCAB_CACHE_STATE_SEEDED = 0x10,
};
// Seed a fresh state byte from the cached server state. A word the server
// already passed is left out of the offline "done" delta (metadata.done has it).
void vocab_cache_seed_state(uint8_t *state, const vocab_item_t *item);
unsigned vocab_cache_passed_count(const uint8_t *states, unsigned count);

// Local pass rule, kept equal to the server's:
//  - 太熟悉了 passes immediately;
//  - the first 认识 of a word that was never missed passes immediately;
//  - after any 不认识 the word needs 3 total 认识 to pass;
//  - a 不认识 never passes and asks for a repeat.
typedef struct {
    bool passed;
    bool need_repeat;
    uint8_t pass_count;
} vocab_cache_grade_result_t;
vocab_cache_grade_result_t vocab_cache_grade(uint8_t *state, bool recognised, bool familiar);

size_t vocab_cache_encode_states(const vocab_cache_meta_t *meta, const uint8_t *states,
                                 unsigned count, uint8_t *out, size_t cap);
bool vocab_cache_decode_states(const uint8_t *data, size_t len, const vocab_cache_meta_t *meta,
                               uint8_t *states, unsigned count);

// ---- offline answer retry queue -------------------------------------------
// answer: 0 = q=0 & a=next, 1 = q=1 & a=next, 2 = q=1 & a=familiar.
enum {
    VOCAB_GRADE_ANSWER_AGAIN = 0,
    VOCAB_GRADE_ANSWER_GOOD = 1,
    VOCAB_GRADE_ANSWER_FAMILIAR = 2,
};
typedef struct {
    uint16_t item;
    uint8_t day_offset;
    uint8_t answer;
} vocab_grade_entry_t;

size_t vocab_grade_queue_encode(const vocab_grade_entry_t *entries, unsigned count,
                                uint32_t dropped, uint8_t *out, size_t cap);
int vocab_grade_queue_decode(const uint8_t *data, size_t len, vocab_grade_entry_t *entries,
                             unsigned max_entries, uint32_t *dropped);
// FIFO with a hard cap: the oldest answer is dropped (and counted) when full.
unsigned vocab_grade_queue_append(vocab_grade_entry_t *entries, unsigned count,
                                  uint32_t *dropped, const vocab_grade_entry_t *entry);
void vocab_grade_queue_remove(vocab_grade_entry_t *entries, unsigned *count, unsigned remove_count);
const char *vocab_grade_action(uint8_t answer); // "next" or "familiar"
uint8_t vocab_grade_q(uint8_t answer);          // 0 or 1
