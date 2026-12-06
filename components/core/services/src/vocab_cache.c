#include "services/vocab_cache.h"
#include <string.h>

// Blob layout (all integers little endian, one format byte so a future layout
// change fails closed instead of decoding garbage):
//   meta : 'V' 'C' fmt flags chunks pcap gcap done total count date[11] version[32] stamp
//   page : { i:u16, flags:u8, wlen:u8, w, plen:u8, p, tlen:u8, t } *
//   state: 'V' 'S' fmt count:u16 stamp:u32 state[count]
//   queue: 'V' 'Q' fmt count:u16 dropped:u32 { i:u16, day:u8, answer:u8 } *
#define VOCAB_CACHE_FORMAT 1
static const uint8_t META_MAGIC[2] = {'V', 'C'};
static const uint8_t STATE_MAGIC[2] = {'V', 'S'};
static const uint8_t QUEUE_MAGIC[2] = {'V', 'Q'};

static void put_u16(uint8_t *out, uint16_t v) {
    out[0] = (uint8_t)(v & 0xFF);
    out[1] = (uint8_t)(v >> 8);
}

static uint16_t get_u16(const uint8_t *in) {
    return (uint16_t)(in[0] | ((uint16_t)in[1] << 8));
}

static void put_u32(uint8_t *out, uint32_t v) {
    out[0] = (uint8_t)(v & 0xFF);
    out[1] = (uint8_t)((v >> 8) & 0xFF);
    out[2] = (uint8_t)((v >> 16) & 0xFF);
    out[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *in) {
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) |
           ((uint32_t)in[3] << 24);
}

uint32_t vocab_cache_stamp(const vocab_cache_meta_t *meta) {
    // FNV-1a over the identity of the cached image. A new snapshot starts a new
    // stamp, so stale local progress can never be applied to it.
    uint32_t hash = 2166136261u;
    const char *parts[2] = {meta->date, meta->version};
    for (unsigned p = 0; p < 2; ++p)
        for (const char *c = parts[p]; c && *c; ++c) {
            hash ^= (uint8_t)*c;
            hash *= 16777619u;
        }
    return hash;
}

bool vocab_cache_same_day(const char *date, const char *today) {
    if (!date || !today) return false;
    size_t n = sizeof((vocab_cache_meta_t){0}.date);
    return strncmp(date, today, n - 1) == 0;
}

size_t vocab_cache_encode_meta(const vocab_cache_meta_t *meta, uint8_t *out, size_t cap) {
    if (!meta || !out || cap < VOCAB_CACHE_META_BYTES) return 0;
    memset(out, 0, VOCAB_CACHE_META_BYTES);
    out[0] = META_MAGIC[0];
    out[1] = META_MAGIC[1];
    out[2] = VOCAB_CACHE_FORMAT;
    out[3] = meta->truncated ? 1 : 0;
    out[4] = meta->chunks;
    out[5] = meta->phonetic_cap;
    out[6] = meta->gloss_cap;
    put_u16(out + 7, meta->done);
    put_u16(out + 9, meta->total);
    put_u16(out + 11, meta->count);
    for (size_t i = 0; i < sizeof meta->date && meta->date[i]; ++i) out[13 + i] = (uint8_t)meta->date[i];
    for (size_t i = 0; i < sizeof meta->version && meta->version[i]; ++i)
        out[24 + i] = (uint8_t)meta->version[i];
    put_u32(out + 56, vocab_cache_stamp(meta));
    return VOCAB_CACHE_META_BYTES;
}

bool vocab_cache_decode_meta(const uint8_t *data, size_t len, vocab_cache_meta_t *meta) {
    if (!data || !meta || len < VOCAB_CACHE_META_BYTES) return false;
    if (data[0] != META_MAGIC[0] || data[1] != META_MAGIC[1] || data[2] != VOCAB_CACHE_FORMAT)
        return false;
    memset(meta, 0, sizeof *meta);
    meta->truncated = (data[3] & 1) != 0;
    meta->chunks = data[4];
    meta->phonetic_cap = data[5];
    meta->gloss_cap = data[6];
    meta->done = get_u16(data + 7);
    meta->total = get_u16(data + 9);
    meta->count = get_u16(data + 11);
    memcpy(meta->date, data + 13, sizeof meta->date - 1);
    memcpy(meta->version, data + 24, sizeof meta->version - 1);
    if (meta->chunks > VOCAB_CACHE_MAX_CHUNKS || meta->count > VOCAB_CACHE_MAX_WORDS) return false;
    if (meta->count > (uint16_t)(meta->chunks * VOCAB_CACHE_CHUNK_WORDS)) return false;
    if (meta->phonetic_cap > VOCAB_PHONETIC_BYTES - 1) meta->phonetic_cap = VOCAB_PHONETIC_BYTES - 1;
    if (meta->gloss_cap > VOCAB_GLOSS_BYTES - 1) meta->gloss_cap = VOCAB_GLOSS_BYTES - 1;
    return get_u32(data + 56) == vocab_cache_stamp(meta);
}

static bool chunk_put(uint8_t *out, size_t *len, size_t cap, const void *data, size_t n) {
    if (*len + n > cap) return false;
    memcpy(out + *len, data, n);
    *len += n;
    return true;
}

bool vocab_cache_chunk_append(uint8_t *out, size_t *len, size_t cap,
                              const vocab_cache_meta_t *meta, const vocab_item_t *item) {
    if (!out || !len || !meta || !item) return false;
    // Worst case keeps every field at its struct limit; caps below only shrink.
    if (*len + 126 > cap) return false;
    uint8_t w[VOCAB_WORD_BYTES];
    uint8_t p[VOCAB_PHONETIC_BYTES];
    uint8_t t[VOCAB_GLOSS_BYTES];
    vocab_ascii_copy((char *)w, sizeof w, item->w);
    uint8_t pcap = meta->phonetic_cap > VOCAB_PHONETIC_BYTES - 1 ? VOCAB_PHONETIC_BYTES - 1
                                                                 : meta->phonetic_cap;
    uint8_t gcap = meta->gloss_cap > VOCAB_GLOSS_BYTES - 1 ? VOCAB_GLOSS_BYTES - 1
                                                           : meta->gloss_cap;
    vocab_utf8_copy((char *)p, sizeof p, item->p, pcap);
    vocab_utf8_copy((char *)t, sizeof t, item->t, gcap);
    size_t wlen = strlen((const char *)w);
    size_t plen = strlen((const char *)p);
    size_t tlen = strlen((const char *)t);
    if (wlen >= sizeof w || plen >= sizeof p || tlen >= sizeof t) return false;
    uint8_t head[3];
    put_u16(head, item->i);
    head[2] = (uint8_t)((item->passed ? 1u : 0u) | ((unsigned)(item->pass_count & 3u) << 1));
    uint8_t lengths[3] = {(uint8_t)wlen, (uint8_t)plen, (uint8_t)tlen};
    if (!chunk_put(out, len, cap, head, sizeof head)) return false;
    if (!chunk_put(out, len, cap, lengths, 1)) return false;
    if (!chunk_put(out, len, cap, w, wlen)) return false;
    if (!chunk_put(out, len, cap, lengths + 1, 1)) return false;
    if (!chunk_put(out, len, cap, p, plen)) return false;
    if (!chunk_put(out, len, cap, lengths + 2, 1)) return false;
    return chunk_put(out, len, cap, t, tlen);
}

int vocab_cache_chunk_decode(const uint8_t *data, size_t len, vocab_item_t *items,
                             unsigned max_items) {
    if (!data || !items) return -1;
    size_t at = 0;
    unsigned count = 0;
    while (at < len) {
        if (count >= max_items) return -1;
        if (at + 3 > len) return -1;
        vocab_item_t *item = &items[count];
        memset(item, 0, sizeof *item);
        item->i = get_u16(data + at);
        uint8_t flags = data[at + 2];
        item->passed = (flags & 1) != 0;
        item->pass_count = (uint8_t)((flags >> 1) & 3);
        at += 3;
        static const uint8_t field_max[3] = {VOCAB_WORD_BYTES - 1, VOCAB_PHONETIC_BYTES - 1,
                                             VOCAB_GLOSS_BYTES - 1};
        char *fields[3] = {item->w, item->p, item->t};
        for (unsigned f = 0; f < 3; ++f) {
            if (at >= len) return -1;
            size_t n = data[at++];
            if (n > field_max[f] || at + n > len) return -1;
            memcpy(fields[f], data + at, n);
            fields[f][n] = '\0';
            at += n;
        }
        ++count;
    }
    return (int)count;
}

void vocab_cache_seed_state(uint8_t *state, const vocab_item_t *item) {
    if (!state || !item) return;
    uint8_t reps = item->pass_count > 3 ? 3 : item->pass_count;
    bool failed = !item->passed && reps > 0;
    *state = (uint8_t)(reps | VOCAB_CACHE_STATE_SEEDED | (failed ? VOCAB_CACHE_STATE_FAILED : 0));
}

unsigned vocab_cache_passed_count(const uint8_t *states, unsigned count) {
    if (!states) return 0;
    unsigned passed = 0;
    for (unsigned i = 0; i < count; ++i)
        if (states[i] & VOCAB_CACHE_STATE_PASSED) ++passed;
    return passed;
}

vocab_cache_grade_result_t vocab_cache_grade(uint8_t *state, bool recognised, bool familiar) {
    vocab_cache_grade_result_t result = {false, false, 0};
    if (!state) return result;
    uint8_t reps = *state & VOCAB_CACHE_STATE_REPS;
    bool failed = (*state & VOCAB_CACHE_STATE_FAILED) != 0;
    bool passed = (*state & VOCAB_CACHE_STATE_PASSED) != 0;
    if (familiar) {
        reps = 3;
        passed = true;
    } else if (recognised) {
        if (reps < 3) ++reps;
        if ((!failed && reps == 1) || reps >= 3) passed = true;
    } else {
        failed = true;
    }
    *state = (uint8_t)((reps & VOCAB_CACHE_STATE_REPS) |
                       (*state & VOCAB_CACHE_STATE_SEEDED) |
                       (failed ? VOCAB_CACHE_STATE_FAILED : 0) |
                       (passed ? VOCAB_CACHE_STATE_PASSED : 0));
    result.passed = passed;
    result.need_repeat = !passed;
    result.pass_count = reps;
    return result;
}

size_t vocab_cache_encode_states(const vocab_cache_meta_t *meta, const uint8_t *states,
                                 unsigned count, uint8_t *out, size_t cap) {
    if (!meta || !states || !out || count > VOCAB_CACHE_MAX_WORDS ||
        cap < 9 + count)
        return 0;
    out[0] = STATE_MAGIC[0];
    out[1] = STATE_MAGIC[1];
    out[2] = VOCAB_CACHE_FORMAT;
    put_u16(out + 3, (uint16_t)count);
    put_u32(out + 5, vocab_cache_stamp(meta));
    memcpy(out + 9, states, count);
    return 9 + count;
}

bool vocab_cache_decode_states(const uint8_t *data, size_t len, const vocab_cache_meta_t *meta,
                               uint8_t *states, unsigned count) {
    if (!data || !meta || !states || len < 9) return false;
    if (data[0] != STATE_MAGIC[0] || data[1] != STATE_MAGIC[1] || data[2] != VOCAB_CACHE_FORMAT)
        return false;
    if (get_u32(data + 5) != vocab_cache_stamp(meta)) return false;
    unsigned stored = get_u16(data + 3);
    if (stored != count || len < 9 + stored) return false;
    memcpy(states, data + 9, count);
    return true;
}

size_t vocab_grade_queue_encode(const vocab_grade_entry_t *entries, unsigned count,
                                uint32_t dropped, uint8_t *out, size_t cap) {
    if (!out || count > VOCAB_GRADE_QUEUE_MAX || cap < 9 + count * 4) return 0;
    out[0] = QUEUE_MAGIC[0];
    out[1] = QUEUE_MAGIC[1];
    out[2] = VOCAB_CACHE_FORMAT;
    put_u16(out + 3, (uint16_t)count);
    put_u32(out + 5, dropped);
    size_t at = 9;
    for (unsigned i = 0; i < count; ++i) {
        put_u16(out + at, entries[i].item);
        out[at + 2] = entries[i].day_offset;
        out[at + 3] = entries[i].answer;
        at += 4;
    }
    return at;
}

int vocab_grade_queue_decode(const uint8_t *data, size_t len, vocab_grade_entry_t *entries,
                             unsigned max_entries, uint32_t *dropped) {
    if (!data || !entries) return -1;
    if (len < 9 || data[0] != QUEUE_MAGIC[0] || data[1] != QUEUE_MAGIC[1] ||
        data[2] != VOCAB_CACHE_FORMAT)
        return -1;
    unsigned count = get_u16(data + 3);
    if (count > VOCAB_GRADE_QUEUE_MAX || count > max_entries || len < 9 + count * 4) return -1;
    if (dropped) *dropped = get_u32(data + 5);
    for (unsigned i = 0; i < count; ++i) {
        entries[i].item = get_u16(data + 9 + i * 4);
        entries[i].day_offset = data[9 + i * 4 + 2];
        entries[i].answer = data[9 + i * 4 + 3];
    }
    return (int)count;
}

unsigned vocab_grade_queue_append(vocab_grade_entry_t *entries, unsigned count,
                                  uint32_t *dropped, const vocab_grade_entry_t *entry) {
    if (!entries || !entry) return count;
    if (count >= VOCAB_GRADE_QUEUE_MAX) {
        memmove(entries, entries + 1, (VOCAB_GRADE_QUEUE_MAX - 1) * sizeof entries[0]);
        count = VOCAB_GRADE_QUEUE_MAX - 1;
        if (dropped) ++*dropped;
    }
    entries[count++] = *entry;
    return count;
}

void vocab_grade_queue_remove(vocab_grade_entry_t *entries, unsigned *count, unsigned remove_count) {
    if (!entries || !count) return;
    if (remove_count >= *count) {
        *count = 0;
        return;
    }
    memmove(entries, entries + remove_count, (*count - remove_count) * sizeof entries[0]);
    *count -= remove_count;
}

const char *vocab_grade_action(uint8_t answer) {
    return answer == VOCAB_GRADE_ANSWER_FAMILIAR ? "familiar" : "next";
}

uint8_t vocab_grade_q(uint8_t answer) {
    return answer == VOCAB_GRADE_ANSWER_AGAIN ? 0 : 1;
}
