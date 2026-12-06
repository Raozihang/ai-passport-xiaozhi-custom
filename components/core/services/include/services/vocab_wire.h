#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Pure helpers for the vocabulary page's HTTPS API (socializing.rzh.email/vocab/api).
// Kept in services so the wire format, ASan-clean UTF-8 handling and the JSON
// example-field filter can be unit-tested natively without ESP-IDF or LVGL.

// One word from GET /session. w/p are bounded ASCII, t is UTF-8 Chinese.
// The page never displays the "se"/"sz" example sentences, so they are dropped
// before parsing (see vocab_json_filter_*): on a C3 without PSRAM the cJSON
// tree is the largest transient allocation of the page.
#define VOCAB_WORD_BYTES    24
#define VOCAB_PHONETIC_BYTES 40
#define VOCAB_GLOSS_BYTES   96
typedef struct {
    uint16_t i;                          // server item id, echoed by /grade
    char w[VOCAB_WORD_BYTES];            // word, printable ASCII
    char p[VOCAB_PHONETIC_BYTES];        // phonetic transliterated to ASCII
    char t[VOCAB_GLOSS_BYTES];           // Chinese gloss, valid UTF-8
} vocab_item_t;

typedef enum { VOCAB_ERROR_NETWORK = 0, VOCAB_ERROR_SERVICE } vocab_error_t;

// "aa:bb:cc:dd:ee:ff" (17 chars + NUL). Uses the factory base MAC.
void vocab_mac_string(const uint8_t mac[6], char out[18]);

// The /device token is a hex string; only that alphabet reaches a URL.
bool vocab_token_valid(const char *token);

// The allowed fonts (LXGW WenKai subsets + GB2312 fallbacks) have no IPA
// glyphs, so a raw /ˈsɪstəm/ would draw missing-glyph boxes. Transliterate the
// common IPA alphabet to readable ASCII (ˈ -> ', ɪ -> i, ə -> e, ʃ -> sh ...).
// Unknown non-ASCII code points are dropped rather than shown as boxes.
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
