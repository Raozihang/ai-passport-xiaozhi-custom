// Native checks for the offline vocabulary cache module: the compact NVS
// encoding of one day's queue, the server-equal local pass rule used while
// offline, the per-word learning state blob, and the persistent answer retry
// queue (FIFO cap with oldest-drop accounting).
#include "services/vocab_cache.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static vocab_item_t make_item(uint16_t id, const char *word, const char *phonetic,
                              const char *gloss, uint8_t pass_count, bool passed) {
    vocab_item_t item;
    memset(&item, 0, sizeof item);
    item.i = id;
    snprintf(item.w, sizeof item.w, "%s", word);
    snprintf(item.p, sizeof item.p, "%s", phonetic);
    snprintf(item.t, sizeof item.t, "%s", gloss);
    item.pass_count = pass_count;
    item.passed = passed;
    return item;
}

static void check_meta(void) {
    vocab_cache_meta_t meta = {.done = 3,
                               .total = 120,
                               .count = 100,
                               .chunks = 4,
                               .phonetic_cap = 47,
                               .gloss_cap = 48,
                               .truncated = true};
    snprintf(meta.date, sizeof meta.date, "2026-03-02");
    snprintf(meta.version, sizeof meta.version, "2026-03-02-e8945afb");
    uint8_t blob[VOCAB_CACHE_META_BYTES + 8];
    size_t len = vocab_cache_encode_meta(&meta, blob, sizeof blob);
    assert(len == VOCAB_CACHE_META_BYTES);
    vocab_cache_meta_t back;
    assert(vocab_cache_decode_meta(blob, len, &back));
    assert(back.done == 3 && back.total == 120 && back.count == 100 && back.chunks == 4);
    assert(back.phonetic_cap == 47 && back.gloss_cap == 48 && back.truncated);
    assert(!strcmp(back.date, "2026-03-02"));
    assert(!strcmp(back.version, "2026-03-02-e8945afb"));
    assert(vocab_cache_stamp(&back) == vocab_cache_stamp(&meta));
    // A different day or queue version is a different cache image.
    vocab_cache_meta_t other = meta;
    snprintf(other.date, sizeof other.date, "2026-03-03");
    assert(vocab_cache_stamp(&other) != vocab_cache_stamp(&meta));
    assert(vocab_cache_same_day(meta.date, "2026-03-02"));
    assert(!vocab_cache_same_day(meta.date, "2026-03-03"));
    // Corrupt/foreign/truncated blobs fail closed rather than decode as data.
    assert(!vocab_cache_decode_meta(blob, VOCAB_CACHE_META_BYTES - 1, &back));
    blob[0] = 'X';
    assert(!vocab_cache_decode_meta(blob, len, &back));
    blob[0] = 'V';
    blob[2] = 9;
    assert(!vocab_cache_decode_meta(blob, len, &back));
    blob[2] = 1;
    blob[11] = 101;   // count above the 100-word bound
    blob[12] = 0;
    assert(!vocab_cache_decode_meta(blob, len, &back));
    blob[11] = 100;
    // Consistency: count cannot exceed the declared page blobs.
    blob[4] = 1;
    assert(!vocab_cache_decode_meta(blob, len, &back));
}

static void check_chunk(void) {
    vocab_cache_meta_t meta = {.phonetic_cap = 47, .gloss_cap = 48};
    snprintf(meta.date, sizeof meta.date, "2026-03-02");
    snprintf(meta.version, sizeof meta.version, "V1");
    vocab_item_t items[VOCAB_CACHE_CHUNK_WORDS];
    for (unsigned i = 0; i < VOCAB_CACHE_CHUNK_WORDS; ++i) {
        // Worst-case field widths for the 3200-byte page cap: 23-byte word,
        // 47-byte UTF-8 IPA, 48-byte gloss (16 three-byte Chinese characters).
        items[i] = make_item((uint16_t)(100 + i), "abcdefghijklmnopqrstuvw",
                             "/\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA"
                             "\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA"
                             "\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA\xC9\xAA"
                             "\xC9\xAA\xC9\xAA/",
                             "\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD"
                             "\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD"
                             "\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD"
                             "\xE4\xB8\xAD\xE4\xB8\xAD",
                             (uint8_t)(i % 4), (i % 4) == 3);
    }
    uint8_t blob[VOCAB_CACHE_CHUNK_BYTES];
    size_t len = 0;
    for (unsigned i = 0; i < VOCAB_CACHE_CHUNK_WORDS; ++i)
        assert(vocab_cache_chunk_append(blob, &len, sizeof blob, &meta, &items[i]));
    assert(len <= VOCAB_CACHE_CHUNK_BYTES);
    // A 26th word never fits this page encoding, and the caller learns about it.
    vocab_item_t extra = make_item(999, "x", "/x/", "x", 0, false);
    assert(!vocab_cache_chunk_append(blob, &len, sizeof blob, &meta, &extra));
    vocab_item_t decoded[VOCAB_CACHE_CHUNK_WORDS];
    int count = vocab_cache_chunk_decode(blob, len, decoded, VOCAB_CACHE_CHUNK_WORDS);
    assert(count == (int)VOCAB_CACHE_CHUNK_WORDS);
    for (unsigned i = 0; i < VOCAB_CACHE_CHUNK_WORDS; ++i) {
        assert(decoded[i].i == items[i].i);
        assert(decoded[i].pass_count == items[i].pass_count);
        assert(decoded[i].passed == items[i].passed);
        assert(!strcmp(decoded[i].w, items[i].w));
        assert(strlen(decoded[i].p) <= 47 && strlen(decoded[i].t) <= 48);
    }
    // UTF-8 truncation never splits a code point: every capped gloss still
    // decodes as complete 3-byte Chinese characters.
    for (unsigned i = 0; i < VOCAB_CACHE_CHUNK_WORDS; ++i) {
        const unsigned char *t = (const unsigned char *)decoded[i].t;
        size_t total = strlen(decoded[i].t);
        size_t at = 0;
        while (at < total) {
            size_t step = t[at] >= 0xF0 ? 4 : t[at] >= 0xE0 ? 3 : t[at] >= 0xC0 ? 2 : 1;
            assert(at + step <= total);
            at += step;
        }
        assert(at == total);
    }
    // Tighter caps shorten p/t but keep all 25 words.
    vocab_cache_meta_t tight = meta;
    tight.phonetic_cap = 24;
    tight.gloss_cap = 16;
    len = 0;
    for (unsigned i = 0; i < VOCAB_CACHE_CHUNK_WORDS; ++i)
        assert(vocab_cache_chunk_append(blob, &len, sizeof blob, &tight, &items[i]));
    count = vocab_cache_chunk_decode(blob, len, decoded, VOCAB_CACHE_CHUNK_WORDS);
    assert(count == (int)VOCAB_CACHE_CHUNK_WORDS);
    assert(strlen(decoded[0].p) <= 24 && strlen(decoded[0].t) <= 16);
    // Malformed tails are rejected, not partially trusted.
    assert(vocab_cache_chunk_decode(blob, len - 1, decoded, VOCAB_CACHE_CHUNK_WORDS) < 0);
    assert(vocab_cache_chunk_decode(blob, len, decoded, 5) < 0);
}

static void check_pass_rule(void) {
    uint8_t state = 0;
    // A fresh word: the first 认识 passes immediately (server "首认即过").
    vocab_cache_grade_result_t r = vocab_cache_grade(&state, true, false);
    assert(r.passed && !r.need_repeat && r.pass_count == 1);
    // 太熟悉了 passes an unseen word too.
    uint8_t familiar_state = 0;
    r = vocab_cache_grade(&familiar_state, true, true);
    assert(r.passed && r.pass_count == 3);
    // A missed word needs three cumulative 认识 to pass; each early retry asks
    // for another showing and reports the "已认对 N/3" count.
    uint8_t missed = 0;
    r = vocab_cache_grade(&missed, false, false);
    assert(!r.passed && r.need_repeat && r.pass_count == 0);
    assert(missed & VOCAB_CACHE_STATE_FAILED);
    r = vocab_cache_grade(&missed, true, false);
    assert(!r.passed && r.need_repeat && r.pass_count == 1);
    r = vocab_cache_grade(&missed, false, false);   // 不认识 never resets the count
    assert(!r.passed && r.pass_count == 1);
    r = vocab_cache_grade(&missed, true, false);
    assert(!r.passed && r.pass_count == 2);
    r = vocab_cache_grade(&missed, true, true);     // 太熟悉了 always passes
    assert(r.passed && r.pass_count == 3);
    // A third 认识 after a miss also passes.
    missed = VOCAB_CACHE_STATE_FAILED;
    (void)vocab_cache_grade(&missed, true, false);
    (void)vocab_cache_grade(&missed, true, false);
    r = vocab_cache_grade(&missed, true, false);
    assert(r.passed && r.pass_count == 3);
    // Seeding from the server snapshot keeps its pass_count and miss state.
    vocab_item_t server = make_item(7, "word", "/w/", "ci", 2, false);
    uint8_t seeded = 0;
    vocab_cache_seed_state(&seeded, &server);
    assert((seeded & VOCAB_CACHE_STATE_SEEDED) && (seeded & VOCAB_CACHE_STATE_FAILED));
    assert((seeded & VOCAB_CACHE_STATE_REPS) == 2);
    r = vocab_cache_grade(&seeded, true, false);
    assert(r.passed && r.pass_count == 3);
    // An already-passed server word is left alone and is not in the offline delta.
    vocab_item_t passed = make_item(8, "done", "/d/", "wan", 3, true);
    uint8_t passed_state = 0;
    vocab_cache_seed_state(&passed_state, &passed);
    assert(vocab_cache_passed_count(&passed_state, 1) == 0);
    (void)vocab_cache_grade(&passed_state, true, false);
    assert(vocab_cache_passed_count(&passed_state, 1) == 1);
}

static void check_states(void) {
    vocab_cache_meta_t meta;
    memset(&meta, 0, sizeof meta);
    snprintf(meta.date, sizeof meta.date, "2026-03-02");
    snprintf(meta.version, sizeof meta.version, "V1");
    uint8_t states[VOCAB_CACHE_MAX_WORDS];
    for (unsigned i = 0; i < sizeof states; ++i) states[i] = (uint8_t)(i & 0x1F);
    uint8_t blob[VOCAB_CACHE_STATES_BYTES];
    size_t len = vocab_cache_encode_states(&meta, states, sizeof states, blob, sizeof blob);
    assert(len == 9 + VOCAB_CACHE_MAX_WORDS);
    uint8_t back[VOCAB_CACHE_MAX_WORDS];
    assert(vocab_cache_decode_states(blob, len, &meta, back, sizeof back));
    assert(!memcmp(back, states, sizeof states));
    // A cache refresh changes the stamp and must invalidate the old progress.
    vocab_cache_meta_t next = meta;
    snprintf(next.version, sizeof next.version, "V2");
    assert(!vocab_cache_decode_states(blob, len, &next, back, sizeof back));
    // Wrong count / short blob / magic are rejected.
    assert(!vocab_cache_decode_states(blob, len, &meta, back, 50));
    assert(!vocab_cache_decode_states(blob, len - 1, &meta, back, sizeof back));
    blob[1] = 'X';
    assert(!vocab_cache_decode_states(blob, len, &meta, back, sizeof back));
}

static void check_queue(void) {
    vocab_grade_entry_t queue[VOCAB_GRADE_QUEUE_MAX];
    uint32_t dropped = 0;
    unsigned count = 0;
    for (unsigned i = 0; i < VOCAB_GRADE_QUEUE_MAX; ++i) {
        vocab_grade_entry_t entry = {.item = (uint16_t)(1000 + i),
                                     .day_offset = (uint8_t)(i & 1),
                                     .answer = VOCAB_GRADE_ANSWER_GOOD};
        count = vocab_grade_queue_append(queue, count, &dropped, &entry);
    }
    assert(count == VOCAB_GRADE_QUEUE_MAX && dropped == 0);
    // The 201st answer drops the oldest one and counts the loss.
    vocab_grade_entry_t overflow = {.item = 4242, .answer = VOCAB_GRADE_ANSWER_FAMILIAR};
    count = vocab_grade_queue_append(queue, count, &dropped, &overflow);
    assert(count == VOCAB_GRADE_QUEUE_MAX && dropped == 1);
    assert(queue[0].item == 1001 && queue[count - 1].item == 4242);
    // Round-trip through the blob form, including the dropped counter.
    uint8_t blob[VOCAB_GRADE_QUEUE_BYTES];
    size_t len = vocab_grade_queue_encode(queue, count, dropped, blob, sizeof blob);
    assert(len == 9 + VOCAB_GRADE_QUEUE_MAX * 4);
    vocab_grade_entry_t back[VOCAB_GRADE_QUEUE_MAX];
    uint32_t back_dropped = 0;
    int decoded = vocab_grade_queue_decode(blob, len, back, VOCAB_GRADE_QUEUE_MAX, &back_dropped);
    assert(decoded == (int)count && back_dropped == 1);
    assert(!memcmp(back, queue, count * sizeof queue[0]));
    // Answer encoding matches the /grade/batch contract.
    assert(vocab_grade_q(VOCAB_GRADE_ANSWER_AGAIN) == 0);
    assert(vocab_grade_q(VOCAB_GRADE_ANSWER_GOOD) == 1);
    assert(vocab_grade_q(VOCAB_GRADE_ANSWER_FAMILIAR) == 1);
    assert(!strcmp(vocab_grade_action(VOCAB_GRADE_ANSWER_AGAIN), "next"));
    assert(!strcmp(vocab_grade_action(VOCAB_GRADE_ANSWER_FAMILIAR), "familiar"));
    // Removing a successfully uploaded prefix keeps the rest in order.
    vocab_grade_queue_remove(back, &count, 20);
    assert(count == VOCAB_GRADE_QUEUE_MAX - 20);
    assert(back[0].item == 1021);
    vocab_grade_queue_remove(back, &count, VOCAB_GRADE_QUEUE_MAX);
    assert(count == 0);
    // Foreign/truncated/short blobs are rejected.
    assert(vocab_grade_queue_decode(blob, 8, back, VOCAB_GRADE_QUEUE_MAX, NULL) < 0);
    assert(vocab_grade_queue_decode(blob, len - 1, back, VOCAB_GRADE_QUEUE_MAX, NULL) < 0);
    blob[0] = 'Z';
    assert(vocab_grade_queue_decode(blob, len, back, VOCAB_GRADE_QUEUE_MAX, NULL) < 0);
    // Encoding into too small a buffer fails instead of overflowing.
    assert(vocab_grade_queue_encode(queue, 20, 0, blob, 9 + 20 * 4 - 1) == 0);
}

int main(void) {
    check_meta();
    check_chunk();
    check_pass_rule();
    check_states();
    check_queue();
    printf("vocab_cache PASS: meta/stamp/day identity, 100-word page encoding with "
           "UTF-8-safe caps, server-equal local pass rule (first 认识/familiar pass, "
           "missed needs 3), seeded server state, local progress blob and 100-entry "
           "FIFO retry queue (oldest-drop accounting, blob round-trip)\n");
    return 0;
}
