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

// ---- streaming snapshot reader -------------------------------------------
static unsigned snapshot_items;
static char snapshot_seen[8][VOCAB_SNAPSHOT_ITEM_JSON_CAP];
static int snapshot_abort_at = -1;

static bool snapshot_item_cb(void *user, const char *json) {
    (void)user;
    if (snapshot_items < 8) snprintf(snapshot_seen[snapshot_items], VOCAB_SNAPSHOT_ITEM_JSON_CAP,
                                     "%s", json);
    ++snapshot_items;
    return snapshot_abort_at < 0 || snapshot_items < (unsigned)snapshot_abort_at;
}

// Feed in deliberately awkward chunk sizes so every state transition is also
// exercised when it straddles two HTTP data callbacks.
static bool snapshot_feed_all(vocab_snapshot_t *snapshot, const char *body, size_t len) {
    static const size_t steps[] = {1, 2, 3, 5, 7, 11, 13, 4, 6, 8};
    size_t at = 0;
    unsigned n = 0;
    while (at < len) {
        size_t step = steps[n++ % (sizeof steps / sizeof steps[0])];
        if (step > len - at) step = len - at;
        if (!vocab_snapshot_feed(snapshot, body + at, step, snapshot_item_cb, NULL)) return false;
        at += step;
    }
    return true;
}

static void check_snapshot(void) {
    char body[4096];
    size_t n = (size_t)snprintf(
        body, sizeof body,
        "{\"ok\":true,\"version\":\"2026-03-02-e8945afb\",\"date\":\"2026-03-02\","
        "\"book\":\"cet46\",\"total\":3,\"count\":3,\"truncated\":false,\"next_offset\":3,"
        "\"page\":3,\"done\":2,\"items\":["
        "{\"i\":12,\"w\":\"system\",\"p\":\"/sistem/\",\"t\":\"xi tong\","
        "\"se\":\"The system } will \\\"restart\\\" now.\",\"sz\":\"xi tong\","
        "\"pass_count\":1,\"passed\":false},"
        "{\"i\":33,\"w\":\"get\",\"p\":\"/get/\",\"t\":\"de dao\","
        "\"se\":\"get it\",\"sz\":\"de dao\",\"pass_count\":3,\"passed\":true},"
        "{\"i\":44,\"w\":\"fancy\",\"p\":\"/f/\",\"t\":\"hua li\","
        "\"se\":\"fancy\",\"sz\":\"hua li\",\"pass_count\":0,\"passed\":false}],"
        "\"tail\":7}");
    assert(n < sizeof body);
    vocab_snapshot_t snapshot;
    vocab_snapshot_init(&snapshot);
    snapshot_items = 0;
    snapshot_abort_at = -1;
    assert(snapshot_feed_all(&snapshot, body, n));
    assert(vocab_snapshot_complete(&snapshot));
    assert(vocab_snapshot_count(&snapshot) == 3 && snapshot_items == 3);
    // The rebuilt envelope is valid JSON with an empty items array, including
    // the field that followed the real array.
    const char *envelope = vocab_snapshot_envelope(&snapshot);
    assert(strstr(envelope, "\"items\":[]"));
    assert(strstr(envelope, "\"version\":\"2026-03-02-e8945afb\""));
    assert(strstr(envelope, "\"done\":2"));
    assert(strstr(envelope, "\"tail\":7"));
    char normalized[VOCAB_SNAPSHOT_ENVELOPE_CAP + 32];
    assert(vocab_json_envelope(envelope, normalized, sizeof normalized));
    assert(vocab_json_items_count(normalized) == 0);
    // Items arrive with the se/sz examples stripped; the rest of the object is
    // unchanged (so cJSON can parse it directly).
    assert(strstr(snapshot_seen[0], "\"w\":\"system\""));
    assert(strstr(snapshot_seen[0], "\"i\":12"));
    assert(strstr(snapshot_seen[0], "\"passed\":false"));
    assert(!strstr(snapshot_seen[0], "\"se\"") && !strstr(snapshot_seen[0], "\"sz\""));
    assert(strstr(snapshot_seen[1], "\"pass_count\":3"));
    // Callback abort stops the transfer immediately and fails closed.
    vocab_snapshot_init(&snapshot);
    snapshot_items = 0;
    snapshot_abort_at = 2;
    assert(!snapshot_feed_all(&snapshot, body, n));
    assert(vocab_snapshot_count(&snapshot) == 2 && !vocab_snapshot_complete(&snapshot));
    snapshot_abort_at = -1;
    // An empty day is a complete envelope with zero items.
    const char *empty = "{\"ok\":true,\"total\":0,\"done\":0,\"items\":[]}";
    vocab_snapshot_init(&snapshot);
    snapshot_items = 0;
    assert(snapshot_feed_all(&snapshot, empty, strlen(empty)));
    assert(vocab_snapshot_complete(&snapshot) && vocab_snapshot_count(&snapshot) == 0);
    // An error body without an items array is not a snapshot.
    const char *error = "{\"ok\":false,\"error\":\"bad token\"}";
    vocab_snapshot_init(&snapshot);
    assert(snapshot_feed_all(&snapshot, error, strlen(error)));
    assert(!vocab_snapshot_complete(&snapshot));
    // Truncated stream (connection dropped mid-array) is incomplete.
    vocab_snapshot_init(&snapshot);
    snapshot_items = 0;
    assert(snapshot_feed_all(&snapshot, body, n - 3));
    assert(!vocab_snapshot_complete(&snapshot));
    // A single over-long item fails closed instead of being silently dropped.
    char huge[2048];
    n = 0;
    n += (size_t)snprintf(huge + n, sizeof huge - n, "{\"items\":[{\"i\":1,\"w\":\"w\",\"t\":\"");
    for (unsigned i = 0; i < 400; ++i) huge[n++] = 'a';
    n += (size_t)snprintf(huge + n, sizeof huge - n, "\"}]}");
    vocab_snapshot_init(&snapshot);
    snapshot_items = 0;
    assert(!snapshot_feed_all(&snapshot, huge, n));
    assert(!vocab_snapshot_complete(&snapshot));
    // A very long se/sz example never reaches the item cap because the filter
    // removes it while streaming.
    char with_examples[2048];
    n = 0;
    n += (size_t)snprintf(with_examples + n, sizeof with_examples - n,
                          "{\"items\":[{\"i\":2,\"w\":\"w\",\"t\":\"t\",\"se\":\"");
    for (unsigned i = 0; i < 700; ++i) with_examples[n++] = 's';
    n += (size_t)snprintf(with_examples + n, sizeof with_examples - n, "\",\"sz\":\"");
    for (unsigned i = 0; i < 700; ++i) with_examples[n++] = 'z';
    n += (size_t)snprintf(with_examples + n, sizeof with_examples - n, "\"}]}");
    vocab_snapshot_init(&snapshot);
    snapshot_items = 0;
    assert(snapshot_feed_all(&snapshot, with_examples, n));
    assert(vocab_snapshot_complete(&snapshot) && snapshot_items == 1);
    assert(strstr(snapshot_seen[0], "\"w\":\"w\""));
    // An envelope larger than its cap fails closed.
    char big_envelope[VOCAB_SNAPSHOT_ENVELOPE_CAP + 128];
    n = (size_t)snprintf(big_envelope, sizeof big_envelope, "{\"x\":\"");
    while (n < VOCAB_SNAPSHOT_ENVELOPE_CAP + 32) big_envelope[n++] = 'e';
    n += (size_t)snprintf(big_envelope + n, sizeof big_envelope - n, "\",\"items\":[]}");
    vocab_snapshot_init(&snapshot);
    snapshot_items = 0;
    assert(!snapshot_feed_all(&snapshot, big_envelope, n));
}

static void check_paths(void) {
    char path[160];
    // Today keeps the historical request shape exactly.
    assert(vocab_session_path(path, sizeof path, "AbC0_-xyz123", 0, 25, false) > 0);
    assert(!strcmp(path, "/session?token=AbC0_-xyz123&offset=0&limit=25"));
    assert(vocab_session_path(path, sizeof path, "AbC0_-xyz123", 100, 25, false) > 0);
    assert(!strcmp(path, "/session?token=AbC0_-xyz123&offset=100&limit=25"));
    // Tomorrow's plan (day_offset=1) uses the same pagination plus the flag.
    assert(vocab_session_path(path, sizeof path, "AbC0_-xyz123", 25, 25, true) > 0);
    assert(!strcmp(path, "/session?token=AbC0_-xyz123&offset=25&limit=25&day_offset=1"));
    // Too-small buffers fail instead of truncating into an invalid URL.
    assert(vocab_session_path(path, 8, "AbC0_-xyz123", 0, 25, true) == 0);
    char grade[40];
    assert(vocab_grade_path(grade, sizeof grade, false) > 0);
    assert(!strcmp(grade, "/grade"));
    assert(vocab_grade_path(grade, sizeof grade, true) > 0);
    assert(!strcmp(grade, "/grade?day_offset=1"));
    assert(vocab_grade_path(grade, 6, true) == 0);
    char batch[48];
    assert(vocab_batch_path(batch, sizeof batch, false) > 0);
    assert(!strcmp(batch, "/grade/batch"));
    assert(vocab_batch_path(batch, sizeof batch, true) > 0);
    assert(!strcmp(batch, "/grade/batch?day_offset=1"));
    assert(vocab_batch_path(batch, 4, false) == 0);
}

int main(void) {
    check_mac();
    check_paths();
    check_token();
    check_phonetic();
    check_utf8_copy();
    check_ascii();
    check_attempt_plan();
    check_json_random_access();
    check_capacity_page_25();
    check_filter();
    check_snapshot();
    printf("vocab_wire PASS: HTTP-first attempt plan (HTTP 4s/4s then HTTPS 15s/15s, "
           "301/308 switches to HTTPS), exact /session (today + day_offset=1), /grade "
           "and /grade/batch (day_offset=1) request paths, token, phonetic, "
           "UTF-8, JSON envelope/item random access, example filter "
           "(1..64-byte chunks, separators, escapes, violations, overflow) and the "
           "streaming snapshot reader (100-word body without buffering, se/sz "
           "stripped, rebuilt envelope, item/envelope overflow and truncation fail "
           "closed)\n");
    return 0;
}
