#include "services/vocab_wire.h"
#include <string.h>

void vocab_mac_string(const uint8_t mac[6], char out[18]) {
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = 0; i < 6; ++i) {
        out[i * 3] = hex[mac[i] >> 4];
        out[i * 3 + 1] = hex[mac[i] & 15];
        out[i * 3 + 2] = i == 5 ? '\0' : ':';
    }
    out[17] = '\0';
}

bool vocab_token_valid(const char *token) {
    if (!token || !token[0])
        return false;
    size_t n = 0;
    for (; token[n]; ++n) {
        char c = token[n];
        bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hex || n >= 64)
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
