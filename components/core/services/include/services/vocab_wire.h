#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Pure helpers for the vocabulary page's API (socializing.rzh.email/vocab/api).
// Kept in services so the wire format, UTF-8 handling and the JSON helpers can be
// unit-tested natively without ESP-IDF or LVGL.

// One word from GET /session. w is bounded ASCII; p is the server's real UTF-8
// IPA (/ˈsɪstəm/) rendered through the 16px ui_font_ipa fallback face; t is
// UTF-8 Chinese.
// The page never displays the "se"/"sz" example sentences, so they are dropped
// before parsing (see vocab_json_filter_*); on a C3 without PSRAM the transient
// JSON working set is the largest allocation of the page, so the compact body is
// parsed envelope-first and then item-by-item (vocab_json_items_*).
//
// pass_count/passed are the two-stage learning state the page needs: a word the
// server already considers done for today (passed) is skipped, and pass_count
// feeds the "已认对 N/3" hint when the word comes back for another showing.
#define VOCAB_WORD_BYTES    24
// The longest shipped phonetic is 64 UTF-8 bytes (a few multi-pronunciation
// entries): 48 holds every single-pronunciation entry and truncates the rest on
// a code-point boundary, while keeping the 25-item page array small.
#define VOCAB_PHONETIC_BYTES 48
#define VOCAB_GLOSS_BYTES   96
typedef struct {
    uint16_t i;                          // server item id, echoed by /grade
    char w[VOCAB_WORD_BYTES];            // word, printable ASCII
    char p[VOCAB_PHONETIC_BYTES];        // phonetic, real UTF-8 IPA as served
    char t[VOCAB_GLOSS_BYTES];           // Chinese gloss, valid UTF-8
    uint8_t pass_count;                  // today's recognitions of this word (0..3)
    bool passed;                         // this word is done for today
} vocab_item_t;

typedef enum {
    VOCAB_ERROR_NETWORK = 0,             // connect/TLS/DNS/timeout
    VOCAB_ERROR_SERVICE,                 // HTTP 4xx/5xx, bad JSON, oversize body
    VOCAB_ERROR_MEMORY,                  // malloc/cJSON allocation failure
} vocab_error_t;

// One connection attempt of an API request. The primary channel is the direct
// origin IP on its dedicated plain-HTTP port 8443 (4 s per attempt, no Cloudflare
// port-80 dependency); a 3xx there means "switch to HTTPS now" and does not wait
// out the remaining HTTP timeout. The Cloudflare HTTPS domain is the only
// fallback, with 15 s per attempt for the weak Wi-Fi link.
typedef struct {
    bool tls;
    int timeout_ms;
} vocab_attempt_t;
#define VOCAB_ATTEMPT_COUNT 4
void vocab_attempt_plan(vocab_attempt_t plan[VOCAB_ATTEMPT_COUNT]);

// "aa:bb:cc:dd:ee:ff" (17 chars + NUL). Uses the factory base MAC.
void vocab_mac_string(const uint8_t mac[6], char out[18]);

// Exact API request paths, so the native tests pin the contract (including the
// day_offset=1 variant used for tomorrow's plan) instead of only the firmware.
// Return the path length, or 0 when the output buffer is too small.
size_t vocab_session_path(char *out, size_t cap, const char *token, unsigned offset,
                          unsigned limit, bool tomorrow);
size_t vocab_grade_path(char *out, size_t cap, bool tomorrow);
size_t vocab_batch_path(char *out, size_t cap, bool tomorrow);

// The /device token is URL-safe text: [A-Za-z0-9_-], length 8..64. Current
// servers issue 48-char hex but older ones issued 43-char base64url, so both
// formats must be accepted; anything else is rejected before it reaches a URL.
bool vocab_token_valid(const char *token);

// The allowed fonts (LXGW WenKai subsets + GB2312 fallbacks) have no IPA
// glyphs, so a raw /ˈsɪstəm/ would draw missing-glyph boxes. Transliterate the
// common IPA alphabet to readable ASCII (ˈ -> ', ɪ -> i, ə -> e, ʃ -> sh ...).
// Unknown non-ASCII code points are dropped rather than shown as boxes.
// Retained for callers/tests that still want ASCII; the vocabulary page now
// keeps the real IPA (the 16px ui_font_ipa face supplies the glyphs).
void vocab_phonetic_ascii(const char *ipa, char *out, size_t cap);

// Copy at most cap-1 bytes without splitting a UTF-8 code point, NUL-terminates.
size_t vocab_utf8_copy(char *out, size_t cap, const char *src, size_t max_bytes);

// Keep only printable ASCII (the big word label uses a Latin-only font) and
// trim surrounding blanks. Vocabulary words themselves are ASCII.
void vocab_ascii_copy(char *out, size_t cap, const char *src);

// Streaming filter for the GET /session body: copies bytes while dropping the
// "se"/"sz" key/value pairs (the bodies this page does not use). Output stays
// valid JSON for cJSON. Returns false on overflow or a contract violation
// (a non-string se/sz value, unbalanced containers, or a truncated stream).
// Compact (se/sz-stripped) session body cap. The client fetches the daily queue
// in pages (25 words, ~3.5 KiB), so 6 KiB keeps headroom for long glosses.
#define VOCAB_JSON_FILTER_CAP 6144
typedef struct {
    char *out;
    size_t cap, len;
    size_t key_start;
    uint8_t depth;
    uint8_t container[6];               // 1 = object, 0 = array
    uint8_t mode;                       // vocab_filter_mode_t
    uint8_t key_len;
    bool expect_key, drop_colon, drop_value, skip_comma, esc;
    bool overflow, failed;
    char key[4];
} vocab_json_filter_t;

void vocab_json_filter_init(vocab_json_filter_t *filter, char *out, size_t cap);
bool vocab_json_filter_push(vocab_json_filter_t *filter, const void *data, size_t len);
bool vocab_json_filter_complete(const vocab_json_filter_t *filter);
const char *vocab_json_filter_data(const vocab_json_filter_t *filter);
size_t vocab_json_filter_size(const vocab_json_filter_t *filter);

// Random access into the compact (se/sz-filtered) /session body, so cJSON only
// ever copies the small envelope or a single item instead of the whole response.
// Element strings/escapes and nested braces are handled; the caller must already
// have a complete, filtered body.
typedef struct {
    const char *cursor, *end;
} vocab_json_items_t;

bool vocab_json_items_begin(const char *json, vocab_json_items_t *items);
// Number of elements in the top-level "items" array (capped iteration is the
// caller's choice). 0 when the array is absent/empty/malformed.
unsigned vocab_json_items_count(const char *json);
// Copy the next array element (a complete {...} object) into out with a NUL
// terminator. Returns false at the end of the array or when out is too small;
// out may be NULL to only advance.
bool vocab_json_items_next(vocab_json_items_t *items, char *out, size_t cap);
// Copy json with the contents of the top-level "items" array removed
// ("items":[]), so the small envelope can be cJSON-parsed on its own.
bool vocab_json_envelope(const char *json, char *out, size_t cap);

// ---- streaming snapshot reader --------------------------------------------
// GET /session/snapshot returns up to 100 words including the se/sz example
// sentences: buffering that body would be a 10-20 KiB transient allocation with
// TLS still up, which a C3 without PSRAM should not need. This splitter instead
// consumes the body incrementally while HTTP delivers it. It rebuilds a small,
// valid envelope JSON ("items" replaced by an empty array) and pushes every item
// object, with its se/sz pairs already removed, to a callback. Item JSON is
// bounded by VOCAB_SNAPSHOT_ITEM_JSON_CAP; a snapshot whose single item or
// envelope exceeds either cap fails closed and the caller can fall back to the
// paged /session fetch.
#define VOCAB_SNAPSHOT_ENVELOPE_CAP 512
#define VOCAB_SNAPSHOT_ITEM_JSON_CAP 384
typedef bool (*vocab_snapshot_item_fn)(void *user, const char *json);
typedef struct {
    char envelope[VOCAB_SNAPSHOT_ENVELOPE_CAP];
    size_t envelope_len;
    vocab_json_filter_t filter;         // per-item se/sz filter, output in item[]
    char item[VOCAB_SNAPSHOT_ITEM_JSON_CAP];
    uint8_t depth;                      // envelope container depth (top object = 1)
    uint8_t item_depth;                 // braces open in the item being captured
    bool in_items, saw_items, in_string, esc, failed;
    unsigned count;
    vocab_snapshot_item_fn on_item;
    void *on_user;
} vocab_snapshot_t;

void vocab_snapshot_init(vocab_snapshot_t *snapshot);
// Feed one HTTP data chunk. Returns false after any contract violation, cap
// overflow, or false return from on_item (the caller aborts the transfer then).
bool vocab_snapshot_feed(vocab_snapshot_t *snapshot, const void *data, size_t len,
                         vocab_snapshot_item_fn on_item, void *user);
bool vocab_snapshot_complete(const vocab_snapshot_t *snapshot);
unsigned vocab_snapshot_count(const vocab_snapshot_t *snapshot);
// Valid JSON envelope with an empty "items" array (for cJSON), or "" before the
// first byte has been consumed.
const char *vocab_snapshot_envelope(const vocab_snapshot_t *snapshot);
