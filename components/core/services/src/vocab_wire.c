#include "services/vocab_wire.h"
#include <stdio.h>
#include <string.h>

static size_t path_copy(char *out, size_t cap, const char *text) {
    size_t n = strlen(text);
    if (!out || cap <= n) return 0;
    memcpy(out, text, n + 1);
    return n;
}

size_t vocab_session_path(char *out, size_t cap, const char *token, unsigned offset,
                          unsigned limit, bool tomorrow) {
    int n = snprintf(out, cap, "/session?token=%s&offset=%u&limit=%u%s", token ? token : "",
                     offset, limit, tomorrow ? "&day_offset=1" : "");
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

size_t vocab_grade_path(char *out, size_t cap, bool tomorrow) {
    return path_copy(out, cap, tomorrow ? "/grade?day_offset=1" : "/grade");
}

size_t vocab_batch_path(char *out, size_t cap, bool tomorrow) {
    return path_copy(out, cap, tomorrow ? "/grade/batch?day_offset=1" : "/grade/batch");
}

void vocab_attempt_plan(vocab_attempt_t plan[VOCAB_ATTEMPT_COUNT]) {
    // Primary channel is the direct origin IP on its own plain-HTTP port 8443
    // (fast and independent of Cloudflare's port-80 policy); HTTPS domain is the
    // only fallback. A 3xx on the plain channel switches to HTTPS immediately.
    static const vocab_attempt_t attempts[VOCAB_ATTEMPT_COUNT] = {
        {false, 4000}, {false, 4000}, {true, 15000}, {true, 15000},
    };
    memcpy(plan, attempts, sizeof attempts);
}

void vocab_mac_string(const uint8_t mac[6], char out[18]) {
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = 0; i < 6; ++i) {
        out[i * 3] = hex[mac[i] >> 4];
        out[i * 3 + 1] = hex[mac[i] & 15];
        out[i * 3 + 2] = i == 5 ? '\0' : ':';
    }
    out[17] = '\0';
}

// The service currently issues 48-character hex tokens (secrets.token_hex(24))
// but an earlier deployment issued 43-character unpadded base64url tokens, so
// accept the full URL-safe alphabet [A-Za-z0-9_-] with a sane length bound.
// The token goes into a query string verbatim, so anything outside that
// alphabet (spaces, '+', '/', '=', control bytes) is rejected.
bool vocab_token_valid(const char *token) {
    if (!token || !token[0])
        return false;
    size_t n = 0;
    for (; token[n]; ++n) {
        unsigned char c = (unsigned char)token[n];
        bool url_safe = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                        (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
        if (!url_safe || n >= 64)
            return false;
    }
    return n >= 8;
}

// IPA (and a few Latin-1 letters) -> printable ASCII approximations. Digraphs
// are spelled out so the result still reads like the familiar phonetic.
typedef struct {
    uint16_t code;
    const char *ascii;
} ipa_map_t;
static const ipa_map_t ipa_map[] = {
    {0x02C8, "'"},  {0x02CC, ","},  {0x02D0, ":"},  {0x02D1, ":"},
    {0x0259, "e"},  {0x025A, "er"}, {0x025B, "e"},  {0x026A, "i"},
    {0x0268, "i"},  {0x028A, "u"},  {0x028C, "u"},  {0x0254, "o"},
    {0x0252, "o"},  {0x0251, "a"},  {0x00E6, "a"},  {0x025C, "er"},
    {0x025D, "er"}, {0x0283, "sh"}, {0x0292, "zh"}, {0x03B8, "th"},
    {0x00F0, "dh"}, {0x014B, "ng"}, {0x0261, "g"},  {0x0279, "r"},
    {0x027E, "r"},  {0x0294, "?"},  {0x02A7, "ch"}, {0x02A4, "j"},
    {0x0250, "a"},  {0x028F, "u"},  {0x00F8, "o"},  {0x0153, "oe"},
    {0x0264, "a"},  {0x0289, "u"},  {0x026B, "l"},  {0x02B0, "h"},
    {0x0329, ""},   {0x033A, ""},   {0x0361, ""},
};

static size_t utf8_decode(const char *s, uint32_t *code) {
    const uint8_t *p = (const uint8_t *)s;
    if (p[0] < 0x80) { *code = p[0]; return 1; }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *code = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *code = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) |
                (p[2] & 0x3F);
        return 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 &&
        (p[3] & 0xC0) == 0x80) {
        *code = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
                ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        return 4;
    }
    *code = 0xFFFD;
    return 1;
}

void vocab_phonetic_ascii(const char *ipa, char *out, size_t cap) {
    if (!out || cap < 2) return;
    size_t n = 0;
    const char *cursor = ipa ? ipa : "";
    while (*cursor && n + 1 < cap) {
        uint32_t code;
        cursor += utf8_decode(cursor, &code);
        if (code >= 0x20 && code <= 0x7E) {          // printable ASCII passes through
            out[n++] = (char)code;
            continue;
        }
        if (code == '\n' || code == '\t') continue;
        for (unsigned i = 0; i < sizeof ipa_map / sizeof ipa_map[0]; ++i) {
            if (ipa_map[i].code != code) continue;
            size_t len = strlen(ipa_map[i].ascii);
            if (n + len + 1 > cap) len = cap - 1 - n;
            memcpy(out + n, ipa_map[i].ascii, len);
            n += len;
            break;
        }
        // Unknown code points are dropped: the retained fonts have no glyphs for
        // them and a box would be worse than a slightly shorter transcription.
    }
    out[n] = '\0';
}

size_t vocab_utf8_copy(char *out, size_t cap, const char *src, size_t max_bytes) {
    if (!out || cap == 0) return 0;
    size_t n = 0;
    const char *cursor = src ? src : "";
    while (n + 1 < cap && n < max_bytes) {
        size_t len = 1;
        const uint8_t *p = (const uint8_t *)cursor;
        if (p[0] >= 0x80) {
            if ((p[0] & 0xE0) == 0xC0) len = 2;
            else if ((p[0] & 0xF0) == 0xE0) len = 3;
            else if ((p[0] & 0xF8) == 0xF0) len = 4;
            else { ++cursor; continue; }             // stray continuation byte
        }
        if (n + len > max_bytes) break;
        for (size_t i = 0; i < len; ++i)
            if (!p[i]) { out[n] = '\0'; return n; }
        if (n + len + 1 > cap) break;
        memcpy(out + n, p, len);
        n += len;
        cursor += len;
    }
    out[n] = '\0';
    return n;
}

void vocab_ascii_copy(char *out, size_t cap, const char *src) {
    if (!out || cap == 0) return;
    size_t n = 0;
    for (const char *p = src ? src : ""; *p && n + 1 < cap; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c >= 0x20 && c <= 0x7E) out[n++] = (char)c;
    }
    out[n] = '\0';
    while (n && out[n - 1] == ' ') out[--n] = '\0';
    size_t start = 0;
    while (out[start] == ' ') ++start;
    if (start) memmove(out, out + start, n - start + 1);
}

enum { FLT_TEXT = 0, FLT_KEY, FLT_VALUE, FLT_SKIP };

static bool filter_put(vocab_json_filter_t *f, char c) {
    if (f->len + 1 >= f->cap) {
        f->overflow = true;
        return false;
    }
    f->out[f->len++] = c;
    f->out[f->len] = '\0';
    return true;
}

static void filter_trim(vocab_json_filter_t *f) {
    while (f->len) {
        char c = f->out[f->len - 1];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',')
            --f->len;
        else
            break;
    }
    if (f->out) f->out[f->len] = '\0';
}

static bool filter_in_object(const vocab_json_filter_t *f) {
    return f->depth && f->container[f->depth - 1] == 1;
}

static void filter_finish_key(vocab_json_filter_t *f) {
    f->expect_key = false;
    bool example = (f->key_len == 2 && f->key[0] == 's' && (f->key[1] == 'e' || f->key[1] == 'z'));
    if (!example) {
        f->key_len = 0;
        return;
    }
    // The page never renders se/sz. Roll the key back out of the output (the
    // preceding comma too) and swallow ':' plus the string value.
    f->len = f->key_start;
    filter_trim(f);
    f->skip_comma = f->len && f->out[f->len - 1] == '{';
    f->drop_colon = true;
    f->key_len = 0;
}

void vocab_json_filter_init(vocab_json_filter_t *f, char *out, size_t cap) {
    memset(f, 0, sizeof *f);
    f->out = out;
    f->cap = cap;
    if (out && cap) out[0] = '\0';
}

static void filter_byte(vocab_json_filter_t *f, char c) {
    if (f->failed || f->overflow) return;
    const bool ws = c == ' ' || c == '\t' || c == '\r' || c == '\n';

    if (f->mode == FLT_SKIP) {
        if (f->esc) f->esc = false;
        else if (c == '\\') f->esc = true;
        else if (c == '"') { f->mode = FLT_TEXT; f->expect_key = false; }
        return;
    }
    if (f->mode == FLT_KEY) {
        if (!filter_put(f, c)) return;
        if (f->esc) f->esc = false;
        else if (c == '\\') f->esc = true;
        else if (c == '"') { f->mode = FLT_TEXT; filter_finish_key(f); }
        else if (f->key_len < 3) f->key[f->key_len++] = c;
        return;
    }
    if (f->mode == FLT_VALUE) {
        if (!filter_put(f, c)) return;
        if (f->esc) f->esc = false;
        else if (c == '\\') f->esc = true;
        else if (c == '"') { f->mode = FLT_TEXT; f->expect_key = false; }
        return;
    }

    if (f->drop_colon) {                     // key already rolled back; eat ':' and whitespace
        if (ws) return;
        if (c != ':') { f->failed = true; return; }
        f->drop_colon = false;
        f->drop_value = true;
        return;
    }
    if (f->drop_value) {                     // only a string value can be dropped
        if (ws) return;
        if (c != '"') { f->failed = true; return; }
        f->drop_value = false;
        f->mode = FLT_SKIP;
        f->esc = false;
        return;
    }
    if (f->skip_comma) {
        if (c == ',') {
            // The first member was dropped; this comma separated it from the
            // next member, so swallow it and expect that member's key.
            f->skip_comma = false;
            f->expect_key = filter_in_object(f);
            return;
        }
        if (!ws) f->skip_comma = false;      // nothing to swallow (empty object)
    }

    switch (c) {
    case '{':
        if (f->depth >= sizeof f->container) { f->failed = true; return; }
        f->container[f->depth++] = 1;
        f->expect_key = true;
        filter_put(f, c);
        return;
    case '[':
        if (f->depth >= sizeof f->container) { f->failed = true; return; }
        f->container[f->depth++] = 0;
        f->expect_key = false;
        filter_put(f, c);
        return;
    case '}':
    case ']':
        if (!f->depth) { f->failed = true; return; }
        --f->depth;
        f->expect_key = false;
        filter_put(f, c);
        return;
    case ',':
        filter_put(f, c);
        f->expect_key = filter_in_object(f);
        return;
    case ':':
        filter_put(f, c);
        f->expect_key = false;
        return;
    case '"':
        if (f->expect_key && filter_in_object(f)) {
            f->key_start = f->len;
            f->key_len = 0;
            f->esc = false;
            f->mode = FLT_KEY;
        } else {
            f->esc = false;
            f->mode = FLT_VALUE;
        }
        filter_put(f, c);
        return;
    default:
        filter_put(f, c);
        return;
    }
}

bool vocab_json_filter_push(vocab_json_filter_t *f, const void *data, size_t len) {
    const char *p = (const char *)data;
    for (size_t i = 0; i < len; ++i) filter_byte(f, p[i]);
    return !f->failed && !f->overflow;
}

bool vocab_json_filter_complete(const vocab_json_filter_t *f) {
    return f && !f->failed && !f->overflow && f->len && f->depth == 0 &&
           f->mode == FLT_TEXT && !f->drop_colon && !f->drop_value;
}

const char *vocab_json_filter_data(const vocab_json_filter_t *f) { return f->out; }
size_t vocab_json_filter_size(const vocab_json_filter_t *f) { return f->len; }

// ---- random access into the compact /session body -------------------------
// The 20-word envelope+items body is parsed as: small envelope JSON via cJSON,
// then each item object copied out and cJSON-parsed on its own. That keeps the
// biggest transient cJSON tree at a single item (hundreds of bytes) instead of
// the whole response, which matters on a C3 without PSRAM.

static const char *json_skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    return p;
}

// p points at the opening quote; returns the position just past the closing
// quote (the NUL on an unterminated string).
static const char *json_skip_string(const char *p) {
    if (*p != '"') return p;
    ++p;
    while (*p) {
        if (*p == '\\') {
            if (!p[1]) return p + 1;
            p += 2;
            continue;
        }
        if (*p == '"') return p + 1;
        ++p;
    }
    return p;
}

static bool json_is_items_key(const char *start, const char *after) {
    return after > start && (size_t)(after - start) == 7 && !memcmp(start, "\"items\"", 7);
}

// Find the top-level "items" array of a JSON object. open points at '[', close
// at the matching ']'.
static bool json_find_items(const char *json, const char **open, const char **close) {
    if (!json || !open || !close) return false;
    const char *p = json_skip_ws(json);
    if (*p != '{') return false;
    int depth = 0;
    while (*p) {
        char c = *p;
        if (c == '"') {
            const char *after = json_skip_string(p);
            if (depth == 1 && json_is_items_key(p, after)) {
                const char *colon = json_skip_ws(after);
                if (*colon == ':') {
                    const char *array = json_skip_ws(colon + 1);
                    if (*array == '[') {
                        int nested = 0;
                        for (const char *r = array; *r;) {
                            if (*r == '"') {
                                r = json_skip_string(r);
                                continue;
                            }
                            if (*r == '[') ++nested;
                            else if (*r == ']') {
                                if (--nested == 0) {
                                    *open = array;
                                    *close = r;
                                    return true;
                                }
                            }
                            ++r;
                        }
                        return false;       // unbalanced array
                    }
                }
            }
            p = after;
            continue;
        }
        if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') {
            if (--depth <= 0) return false;
        }
        ++p;
    }
    return false;
}

bool vocab_json_items_begin(const char *json, vocab_json_items_t *items) {
    const char *open, *close;
    if (!items || !json_find_items(json, &open, &close)) return false;
    items->cursor = open + 1;
    items->end = close;
    return true;
}

bool vocab_json_items_next(vocab_json_items_t *items, char *out, size_t cap) {
    if (!items || !items->cursor || items->cursor >= items->end) return false;
    const char *p = json_skip_ws(items->cursor);
    while (p < items->end && *p == ',') p = json_skip_ws(p + 1);
    if (p >= items->end || *p == ']') {
        items->cursor = items->end;
        return false;
    }
    if (*p != '{') return false;          // contract: every item is an object
    const char *start = p;
    int depth = 0;
    while (p < items->end) {
        if (*p == '"') {
            const char *after = json_skip_string(p);
            if (after > items->end) return false;
            p = after;
            continue;
        }
        if (*p == '{') ++depth;
        else if (*p == '}') {
            if (--depth == 0) {
                ++p;
                size_t len = (size_t)(p - start);
                if (out) {
                    if (len + 1 > cap) return false;
                    memcpy(out, start, len);
                    out[len] = '\0';
                }
                items->cursor = p;
                return true;
            }
        }
        ++p;
    }
    return false;
}

unsigned vocab_json_items_count(const char *json) {
    vocab_json_items_t items;
    if (!vocab_json_items_begin(json, &items)) return 0;
    unsigned count = 0;
    while (vocab_json_items_next(&items, NULL, 0)) ++count;
    return count;
}

bool vocab_json_envelope(const char *json, char *out, size_t cap) {
    const char *open, *close;
    if (!out || !json_find_items(json, &open, &close)) return false;
    size_t head = (size_t)(open - json) + 1;      // through '['
    const char *tail = close + 1;                 // after the array's ']'
    size_t tail_len = strlen(tail);
    if (head + 1 + tail_len + 1 > cap) return false;
    memcpy(out, json, head);
    out[head] = ']';
    memcpy(out + head + 1, tail, tail_len + 1);
    return true;
}

// ---- streaming snapshot reader --------------------------------------------

static bool snapshot_put(vocab_snapshot_t *s, char c) {
    if (s->envelope_len + 1 >= sizeof s->envelope) {
        s->failed = true;
        return false;
    }
    s->envelope[s->envelope_len++] = c;
    s->envelope[s->envelope_len] = '\0';
    return true;
}

void vocab_snapshot_init(vocab_snapshot_t *s) {
    memset(s, 0, sizeof *s);
    vocab_json_filter_init(&s->filter, s->item, sizeof s->item);
}

// One byte of the item object currently being captured: filtered into item[] and
// brace-tracked so the closing '}' can be recognised. Strings/escapes are
// tracked here as well as inside the filter.
static bool snapshot_item_byte(vocab_snapshot_t *s, char c) {
    if (!vocab_json_filter_push(&s->filter, &c, 1)) {
        s->failed = true;
        return false;
    }
    if (s->in_string) {
        if (s->esc) s->esc = false;
        else if (c == '\\') s->esc = true;
        else if (c == '"') s->in_string = false;
    } else if (c == '"') {
        s->in_string = true;
        s->esc = false;
    } else if (c == '{') {
        ++s->item_depth;
    } else if (c == '}') {
        if (--s->item_depth == 0) {
            if (!vocab_json_filter_complete(&s->filter)) {
                s->failed = true;
                return false;
            }
            ++s->count;
            if (!s->on_item || !s->on_item(s->on_user, s->item)) {
                s->failed = true;
                return false;
            }
            s->in_string = false;
            s->esc = false;
        }
    }
    return true;
}

bool vocab_snapshot_feed(vocab_snapshot_t *s, const void *data, size_t len,
                         vocab_snapshot_item_fn on_item, void *user) {
    if (!s || (!data && len)) return false;
    s->on_item = on_item;
    s->on_user = user;
    const char *p = (const char *)data;
    for (size_t i = 0; i < len; ++i) {
        if (s->failed) return false;
        char c = p[i];
        if (s->in_items) {
            if (s->item_depth) {
                if (!snapshot_item_byte(s, c)) return false;
            } else if (c == '{') {
                s->item_depth = 0;
                s->in_string = false;
                s->esc = false;
                vocab_json_filter_init(&s->filter, s->item, sizeof s->item);
                if (!snapshot_item_byte(s, c)) return false;
            } else if (c == ']') {
                // Rebuild the empty array so the captured envelope stays valid
                // JSON for cJSON even when the array is the last member.
                s->in_items = false;
                s->depth = 1;
                if (!snapshot_put(s, '[') || !snapshot_put(s, ']')) return false;
            }
            continue;              // commas/whitespace between items
        }
        if (s->in_string) {
            if (!snapshot_put(s, c)) return false;
            if (s->esc) s->esc = false;
            else if (c == '\\') s->esc = true;
            else if (c == '"') s->in_string = false;
            continue;
        }
        if (s->depth == 1 && c == '[') {
            s->in_items = true;
            s->saw_items = true;
            s->depth = 2;
            s->item_depth = 0;
            continue;              // the reconstructed empty array replaces '['
        }
        if (!snapshot_put(s, c)) return false;
        if (c == '"') {
            s->in_string = true;
            s->esc = false;
        } else if (c == '{' || c == '[') {
            if (s->depth < 8) ++s->depth;
        } else if (c == '}' || c == ']') {
            if (s->depth) --s->depth;
        }
    }
    return !s->failed;
}

bool vocab_snapshot_complete(const vocab_snapshot_t *s) {
    return s && !s->failed && s->saw_items && !s->in_items && !s->item_depth && !s->depth &&
           !s->in_string && s->envelope_len > 0;
}

unsigned vocab_snapshot_count(const vocab_snapshot_t *s) { return s ? s->count : 0; }

const char *vocab_snapshot_envelope(const vocab_snapshot_t *s) {
    return s ? s->envelope : "";
}
