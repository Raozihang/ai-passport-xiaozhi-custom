// Native checks for the vocabulary page's wire helpers and JSON pre-filter.
// The filter is the memory-critical part on a C3 without PSRAM: it has to keep
// the retained body valid JSON while removing the se/sz example sentences.
#include "services/vocab_wire.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void check_mac(void) {
    const uint8_t mac[6] = {0xAA, 0xBB, 0xCC, 0x0D, 0xEE, 0xFF};
    char out[18];
    vocab_mac_string(mac, out);
    assert(!strcmp(out, "aa:bb:cc:0d:ee:ff"));
    const uint8_t zero[6] = {0};
    vocab_mac_string(zero, out);
    assert(!strcmp(out, "00:00:00:00:00:00"));
}

static void check_token(void) {
    assert(vocab_token_valid("0123456789abcdef"));
    assert(vocab_token_valid("AB12CD34"));
    assert(!vocab_token_valid("AB12"));
    assert(!vocab_token_valid(""));
    assert(!vocab_token_valid("xyz12345"));
    assert(!vocab_token_valid("1234"));
    char long_token[70];
    memset(long_token, 'a', sizeof long_token - 1);
    long_token[sizeof long_token - 1] = '\0';
    assert(!vocab_token_valid(long_token));
    long_token[64] = '\0';
    assert(vocab_token_valid(long_token));
}

static void check_phonetic(void) {
    char out[64];
    // "/ˈsɪstəm/" (U+02C8 s U+026A s t U+0259 m)
    vocab_phonetic_ascii("/\xCB\x88s\xC9\xAAst\xC9\x99m/", out, sizeof out);
    assert(!strcmp(out, "/'sistem/"));
    // "/ʃɪt/" (U+0283 U+026A t)
    vocab_phonetic_ascii("/\xCA\x83\xC9\xAAt/", out, sizeof out);
    assert(!strcmp(out, "/shit/"));
    vocab_phonetic_ascii("", out, sizeof out);
    assert(!strcmp(out, ""));
    vocab_phonetic_ascii(NULL, out, sizeof out);
    assert(!strcmp(out, ""));
    // Unknown code points are dropped, printable ASCII is preserved.
    vocab_phonetic_ascii("a\xE2\x98\x85" "b", out, sizeof out);            // a★b
    assert(!strcmp(out, "ab"));
    char tiny[4];
    vocab_phonetic_ascii("abcdef", tiny, sizeof tiny);
    assert(strlen(tiny) == 3 && !strcmp(tiny, "abc"));
}

static void check_utf8_copy(void) {
    char out[8];
    // "系统" is 6 bytes; a 4-byte cap must keep one full code point + NUL.
    assert(vocab_utf8_copy(out, sizeof out, "\xE7\xB3\xBB\xE7\xBB\x9F", 4) == 3);
    assert(!strcmp(out, "\xE7\xB3\xBB"));
    assert(vocab_utf8_copy(out, sizeof out, "hello", 4) == 4);
    assert(!strcmp(out, "hell"));
    assert(vocab_utf8_copy(out, sizeof out, "", 10) == 0);
    assert(!strcmp(out, ""));
    assert(vocab_utf8_copy(out, sizeof out, NULL, 10) == 0);
}

static void run_filter(const char *input, char *out, size_t cap, size_t chunk) {
    vocab_json_filter_t f;
    vocab_json_filter_init(&f, out, cap);
    size_t len = strlen(input);
    for (size_t at = 0; at < len; at += chunk) {
        size_t n = len - at < chunk ? len - at : chunk;
        assert(vocab_json_filter_push(&f, input + at, n));
    }
    assert(vocab_json_filter_complete(&f));
    assert(vocab_json_filter_size(&f) == strlen(out));
}

static void check_ascii(void) {
    char out[8];
    vocab_ascii_copy(out, sizeof out, "  hello  ");
    assert(!strcmp(out, "hello"));
    // The word label font has no fallback, so non-ASCII letters are dropped.
    vocab_ascii_copy(out, sizeof out, "caf\xC3\xA9");
    assert(!strcmp(out, "caf"));
    vocab_ascii_copy(out, sizeof out, "word");
    assert(!strcmp(out, "word"));
    vocab_ascii_copy(out, sizeof out, NULL);
    assert(!strcmp(out, ""));
}

static void check_filter(void) {
    char out[VOCAB_JSON_FILTER_CAP];
    const char *expect;
    size_t chunk_sizes[] = {1, 2, 3, 7, 64};

    // Middle, first and last member removal must keep commas valid.
    for (unsigned i = 0; i < sizeof chunk_sizes / sizeof chunk_sizes[0]; ++i) {
        size_t chunk = chunk_sizes[i];
        run_filter("{\"a\":1,\"se\":\"x\",\"b\":2}", out, sizeof out, chunk);
        assert(!strcmp(out, "{\"a\":1,\"b\":2}"));
        run_filter("{\"se\":\"x\",\"a\":1}", out, sizeof out, chunk);
        assert(!strcmp(out, "{\"a\":1}"));
        run_filter("{\"a\":1,\"se\":\"x\"}", out, sizeof out, chunk);
        assert(!strcmp(out, "{\"a\":1}"));
        run_filter("{\"se\":\"x\"}", out, sizeof out, chunk);
        assert(!strcmp(out, "{}"));
        run_filter("{\"sz\":\"\\\"quoted\\\" and ,:,{}[] text\",\"a\":1}", out, sizeof out, chunk);
        assert(!strcmp(out, "{\"a\":1}"));
        // A key that merely starts with se must be preserved.
        run_filter("{\"set\":1,\"se\":\"x\",\"szz\":2}", out, sizeof out, chunk);
        assert(!strcmp(out, "{\"set\":1,\"szz\":2}"));
        // se/sz look-alikes only count where a key can appear.
        run_filter("{\"t\":\"say \\\"se\\\": \\\"no\\\"\"}", out, sizeof out, chunk);
        assert(!strcmp(out, "{\"t\":\"say \\\"se\\\": \\\"no\\\"\"}"));
        // Nested objects and arrays survive; example members inside them go too.
        run_filter("[{\"i\":1,\"se\":\"x\",\"w\":\"a\"},{\"i\":2,\"w\":\"b\"}]", out,
                   sizeof out, chunk);
        assert(!strcmp(out, "[{\"i\":1,\"w\":\"a\"},{\"i\":2,\"w\":\"b\"}]"));
        run_filter("{\"x\":{\"se\":\"drop\",\"k\":1}}", out, sizeof out, chunk);
        assert(!strcmp(out, "{\"x\":{\"k\":1}}"));
        // No examples: byte-for-byte copy.
        expect = "{\"date\":\"2026-12-06\",\"items\":[{\"i\":12,\"w\":\"system\"}]}";
        run_filter(expect, out, sizeof out, chunk);
        assert(!strcmp(out, expect));
    }

    // Empty value string.
    run_filter("{\"a\":1,\"se\":\"\",\"b\":2}", out, sizeof out, 5);
    assert(!strcmp(out, "{\"a\":1,\"b\":2}"));

    // Contract violations and truncation are reported, not silently accepted.
    vocab_json_filter_t f;
    vocab_json_filter_init(&f, out, sizeof out);
    assert(!vocab_json_filter_push(&f, "{\"se\":12}", 9));
    vocab_json_filter_init(&f, out, sizeof out);
    assert(vocab_json_filter_push(&f, "{\"a\":\"unterminated", 17));
    assert(!vocab_json_filter_complete(&f));
    // Overflow: a cap of 8 bytes cannot hold the output.
    char small[8];
    vocab_json_filter_init(&f, small, sizeof small);
    assert(!vocab_json_filter_push(&f, "{\"aaaaaaaa\":1}", 13));
    assert(f.overflow);
    // Balanced input that is not complete because a string is still open.
    vocab_json_filter_init(&f, out, sizeof out);
    assert(vocab_json_filter_push(&f, "{\"a\":\"x", 7));
    assert(!vocab_json_filter_complete(&f));

    // A realistic session body: examples are the bulk of the payload.
    char body[4096];
    size_t n = 0;
    n += (size_t)snprintf(body + n, sizeof body - n,
                          "{\"date\":\"2026-12-06\",\"book\":\"cet46\",\"total\":2,\"done\":0,"
                          "\"code\":\"ABC123\",\"items\":[");
    for (int i = 0; i < 2; ++i) {
        n += (size_t)snprintf(
            body + n, sizeof body - n,
            "%s{\"i\":%d,\"w\":\"system\",\"p\":\"/'sistem/\",\"t\":\"系统；制度\","
            "\"se\":\"The system will be ready when the network is available again.\","
            "\"sz\":\"当网络恢复可用时，系统会重新准备就绪。\"}",
            i ? "," : "", i + 12);
    }
    snprintf(body + n, sizeof body - n, "]}");
    run_filter(body, out, sizeof out, 3);
    assert(!strstr(out, "\"se\"") && !strstr(out, "\"sz\""));
    assert(strstr(out, "\"w\":\"system\"") && strstr(out, "\"t\":\"系统；制度\""));
    assert(vocab_json_filter_size(&f) < strlen(body) / 2 + 128);
}

int main(void) {
    check_mac();
    check_token();
    check_phonetic();
    check_utf8_copy();
    check_ascii();
    check_filter();
    printf("vocab_wire PASS: MAC/token/phonetic/UTF-8 and JSON example filter "
           "(1..64-byte chunks, separators, escapes, violations, overflow)\n");
    return 0;
}
