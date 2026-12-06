// Native checks for the vocabulary page's wire helpers and JSON pre-filter.
// The filter is the memory-critical part on a C3 without PSRAM: it has to keep
// the retained body valid JSON while removing the se/sz example sentences.
#include "services/vocab_wire.h"
#include "xz_vocab.h"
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
    // Current server tokens are 48-char hex (secrets.token_hex(24)).
    assert(vocab_token_valid("8b85bb5fa89d272c5e0e5f12768fc67c69385b8acd6d9250"));
    // The previous deployment returned 43-char unpadded base64url; the firmware
    // must accept both so a rolling server change cannot loop /device forever.
    assert(vocab_token_valid("WCqj5s5Gjb-vY59yrzN5sJjVzEGrUBpkpsRckcHrsVQ"));
    assert(vocab_token_valid("AbC0_-xyz"));           // URL-safe '-' and '_'
    assert(vocab_token_valid("AB12CD34"));             // 8 is the minimum
    assert(!vocab_token_valid("AB12"));                // too short
    assert(!vocab_token_valid("1234"));
    assert(!vocab_token_valid(""));
    assert(!vocab_token_valid(NULL));
    // Characters that are not URL-safe must be rejected before the URL is built.
    assert(!vocab_token_valid("abc defgh"));           // space
    assert(!vocab_token_valid("abc+defgh"));           // '+'
    assert(!vocab_token_valid("abc/defgh"));           // '/'
    assert(!vocab_token_valid("abc=defgh"));           // '=' padding
    assert(!vocab_token_valid("abc.defgh"));           // '.'
    assert(!vocab_token_valid("abc!defgh"));           // '!'
    assert(!vocab_token_valid("abc\tdefgh"));          // control byte
    assert(!vocab_token_valid("abc\xFF" "defgh"));     // non-ASCII byte
    char long_token[70];
    memset(long_token, 'a', sizeof long_token - 1);
    long_token[sizeof long_token - 1] = '\0';
    assert(!vocab_token_valid(long_token));            // 69 chars
    long_token[65] = '\0';
    assert(!vocab_token_valid(long_token));            // 65 chars
    long_token[64] = '\0';
    assert(vocab_token_valid(long_token));             // 64 chars is the maximum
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

    // The firmware keeps the server's real UTF-8 IPA (no ASCII transliteration);
    // this is the exact copy xz_vocab.c applies to the "p" field.
    char ipa[VOCAB_PHONETIC_BYTES];
    const char *system_ipa = "/ˈsɪstəm/";
    assert(vocab_utf8_copy(ipa, sizeof ipa, system_ipa, sizeof ipa - 1) == strlen(system_ipa));
    assert(!strcmp(ipa, system_ipa));
    // A too-small cap truncates on a code-point boundary, never mid-sequence.
    char cut[7];
    assert(vocab_utf8_copy(cut, sizeof cut, "/ˈsɪstəm/", sizeof cut - 1) == 6);
    assert(!strcmp(cut, "/ˈsɪ"));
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

static void check_attempt_plan(void) {
    vocab_attempt_t plan[VOCAB_ATTEMPT_COUNT];
    vocab_attempt_plan(plan);
    assert(VOCAB_ATTEMPT_COUNT == 4);
    // Primary 8443 plain-HTTP origin first (4 s each); a 3xx is handled as
    // "switch to HTTPS now" and does not wait out the second HTTP timeout.
    // HTTPS domain is the only fallback, 15 s per attempt for weak Wi-Fi.
    assert(!plan[0].tls && plan[0].timeout_ms == 4000);
    assert(!plan[1].tls && plan[1].timeout_ms == 4000);
    assert(plan[2].tls && plan[2].timeout_ms == 15000);
    assert(plan[3].tls && plan[3].timeout_ms == 15000);
    // The plan is a copy: the caller cannot change the shared order.
    plan[0].tls = true;
    plan[3].timeout_ms = 1;
    vocab_attempt_plan(plan);
    assert(!plan[0].tls && plan[0].timeout_ms == 4000);
    assert(plan[3].tls && plan[3].timeout_ms == 15000);
}

static void check_json_random_access(void) {
    // The compact (se/sz-filtered) /session body is parsed envelope-first and
    // then one item at a time, so cJSON never copies the whole response.
    const char *body =
        "{\"date\":\"2026-12-06\",\"book\":\"cet46\",\"total\":2,\"done\":0,"
        "\"code\":\"ABC123\",\"items\":["
        "{\"i\":12,\"w\":\"system\",\"p\":\"/ˈsɪstəm/\",\"t\":\"系统；制度\"},"
        "{\"i\":13,\"w\":\"get\",\"p\":\"/get/\",\"t\":\"得到\\\"引用\\\"{x}\"}"
        "]}";
    char element[256];
    vocab_json_items_t it;
    assert(vocab_json_items_begin(body, &it));
    assert(vocab_json_items_count(body) == 2);
    assert(vocab_json_items_next(&it, element, sizeof element));
    assert(!strcmp(element,
                   "{\"i\":12,\"w\":\"system\",\"p\":\"/ˈsɪstəm/\",\"t\":\"系统；制度\"}"));
    assert(vocab_json_items_next(&it, element, sizeof element));
    assert(!strcmp(element, "{\"i\":13,\"w\":\"get\",\"p\":\"/get/\",\"t\":\"得到\\\"引用\\\"{x}\"}"));
    assert(!vocab_json_items_next(&it, element, sizeof element));

    // Envelope keeps the small fields and empties the array for cJSON.
    char envelope[128];
    assert(vocab_json_envelope(body, envelope, sizeof envelope));
    assert(!strcmp(envelope,
                   "{\"date\":\"2026-12-06\",\"book\":\"cet46\",\"total\":2,\"done\":0,"
                   "\"code\":\"ABC123\",\"items\":[]}"));
    // Too-small buffers are refused instead of truncating.
    char tiny[8];
    assert(!vocab_json_envelope(body, tiny, sizeof tiny));
    vocab_json_items_begin(body, &it);
    assert(!vocab_json_items_next(&it, tiny, sizeof tiny));
    // Missing/empty items arrays are reported, not guessed.
    assert(!vocab_json_items_begin("{\"total\":0}", &it));
    assert(vocab_json_items_count("{\"total\":0}") == 0);
    assert(vocab_json_items_begin("{\"items\":[]}", &it));
    assert(!vocab_json_items_next(&it, element, sizeof element));
    // Nested object inside an item must not end the element early.
    const char *nested = "{\"items\":[{\"i\":1,\"x\":{\"a\":2},\"w\":\"a\"}]}";
    vocab_json_items_begin(nested, &it);
    assert(vocab_json_items_next(&it, element, sizeof element));
    assert(!strcmp(element, "{\"i\":1,\"x\":{\"a\":2},\"w\":\"a\"}"));
    // Escaped quote containing ']' inside a string must not confuse the scan.
    const char *tricky = "{\"items\":[{\"t\":\"a\\\"]b\",\"i\":5}]}";
    vocab_json_items_begin(tricky, &it);
    assert(vocab_json_items_next(&it, element, sizeof element));
    assert(!strcmp(element, "{\"t\":\"a\\\"]b\",\"i\":5}"));
}

static void check_capacity_page_25(void) {
    // The daily queue can exceed 100 words; the client fetches 25 per page.
    assert(VOCAB_JSON_FILTER_CAP == 6144);
    assert(XZ_VOCAB_MAX_ITEMS == 25);
    assert(XZ_VOCAB_PAGE_LIMIT == 25);
    assert((size_t)XZ_VOCAB_MAX_ITEMS * sizeof(vocab_item_t) < VOCAB_JSON_FILTER_CAP);

    // Realistic one-page server body (offset/limit paging fields included) with
    // the se/sz examples the page strips in flight.
    static char body[16000];
    size_t n = 0;
    n += (size_t)snprintf(
        body + n, sizeof body - n,
        "{\"date\":\"2026-12-06\",\"book\":\"cet46\",\"total\":100,\"done\":25,"
        "\"offset\":25,\"next_offset\":50,\"page\":25,\"code\":\"ABC123\",\"items\":[");
    for (unsigned i = 0; i < 25; ++i) {
        n += (size_t)snprintf(
            body + n, sizeof body - n,
            "%s{\"i\":%u,\"w\":\"system\",\"p\":\"/ˈsɪstəm/\","
            "\"t\":\"系统；制度；体系；方法；组织；装置；网络\","
            "\"se\":\"The system will be ready when the network is available again.\","
            "\"sz\":\"当网络恢复可用时，系统会重新准备就绪并同步学习记录。\"}",
            i ? "," : "", i + 1);
    }
    n += (size_t)snprintf(body + n, sizeof body - n, "]}");
    assert(n < sizeof body);

    static char out[VOCAB_JSON_FILTER_CAP];
    vocab_json_filter_t filter;
    vocab_json_filter_init(&filter, out, sizeof out);
    assert(vocab_json_filter_push(&filter, body, n));
    assert(vocab_json_filter_complete(&filter));
    assert(vocab_json_filter_size(&filter) < VOCAB_JSON_FILTER_CAP);
    assert(!strstr(out, "\"se\"") && !strstr(out, "\"sz\""));
    assert(strstr(out, "\"total\":100"));
    assert(vocab_json_items_count(out) == 25);

    char envelope[256];
    assert(vocab_json_envelope(out, envelope, sizeof envelope));
    // The paging fields stay in the envelope; only the items array is emptied.
    assert(strstr(envelope, "\"total\":100"));
    assert(strstr(envelope, "\"offset\":25"));
    assert(strstr(envelope, "\"next_offset\":50"));
    assert(strstr(envelope, "\"items\":[]"));
    vocab_json_items_t it;
    assert(vocab_json_items_begin(out, &it));
    char element[512];
    unsigned seen = 0;
    while (vocab_json_items_next(&it, element, sizeof element)) ++seen;
    assert(seen == 25);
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
            "%s{\"i\":%d,\"w\":\"system\",\"p\":\"/ˈsɪstəm/\",\"t\":\"系统；制度\","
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
    check_attempt_plan();
    check_json_random_access();
    check_capacity_page_25();
    check_filter();
    printf("vocab_wire PASS: HTTP-first attempt plan (HTTP 4s/4s then HTTPS 15s/15s, "
           "301/308 switches to HTTPS), token, phonetic, "
           "UTF-8, JSON envelope/item random access and example filter "
           "(1..64-byte chunks, separators, escapes, violations, overflow)\n");
    return 0;
}
