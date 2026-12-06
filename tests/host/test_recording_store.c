#include "platform/recording_store.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* RAM-backed 4 KiB store: same byte-addressable contract as the SPIFFS glue. */
#define RAM_CAP 0x1000
static uint8_t ram[RAM_CAP];
static unsigned reenter_attempts, reenter_rejected;

static bool ram_read(void *ctx, uint32_t off, void *data, uint32_t len) {
    (void)ctx;
    if (off + len > RAM_CAP) return false;
    memcpy(data, ram + off, len);
    return true;
}
static bool ram_write(void *ctx, uint32_t off, const void *data, uint32_t len) {
    (void)ctx;
    if (off + len > RAM_CAP) return false;
    memcpy(ram + off, data, len);
    /* A mutating backend callback must not be able to nest another write. */
    if (reenter_attempts < 1) {
        ++reenter_attempts;
        if (!recording_write(recording_size(), "x", 1)) ++reenter_rejected;
    }
    return true;
}
static bool ram_erase(void *ctx, uint32_t off, uint32_t len) {
    (void)ctx;
    if (off + len > RAM_CAP) return false;
    memset(ram + off, 0xff, len);
    return true;
}

static const recording_backend_t backend = {
    .ctx = NULL, .capacity = RAM_CAP, .read = ram_read, .write = ram_write, .erase = ram_erase,
};

static void reset_store(void) {
    memset(ram, 0xff, sizeof ram);
    reenter_attempts = reenter_rejected = 0;
    assert(recording_store_attach(&backend));
}

static void test_capacity_boundary(void) {
    reset_store();
    assert(recording_capacity() == RAM_CAP - RECORDING_HEADER_BYTES);
    assert(recording_state() == RECORDING_STATE_EMPTY);
    assert(!recording_begin(recording_capacity() + 1)); /* rejected, not clamped */
    assert(recording_state() == RECORDING_STATE_EMPTY);
    assert(recording_begin(recording_capacity()));
    assert(recording_write(0, "abc", 3));
    assert(!recording_write(3, "x", recording_capacity() - 2)); /* crosses the end */
    assert(recording_size() == 3);                              /* failed write invisible */
    puts("recording capacity boundary PASS");
}

static void test_write_read_finish(void) {
    reset_store();
    uint8_t pattern[1800], readback[1800];
    for (unsigned i = 0; i < sizeof pattern; ++i) pattern[i] = (uint8_t)(i * 7 + 3);
    assert(recording_begin(sizeof pattern));
    for (unsigned at = 0; at < sizeof pattern; at += 300)
        assert(recording_write(at, pattern + at, 300));
    assert(recording_finish());
    assert(recording_state() == RECORDING_STATE_COMPLETE);
    assert(recording_size() == sizeof pattern && recording_expected() == sizeof pattern);
    memset(readback, 0, sizeof readback);
    assert(recording_read(0, readback, sizeof readback));
    assert(!memcmp(pattern, readback, sizeof pattern));
    assert(!recording_read(sizeof pattern - 1, readback, 2)); /* bounded read */
    assert(!recording_write(0, "x", 1));                      /* finished: no appends */
    puts("recording write/read/finish PASS");
}

static void test_clear(void) {
    reset_store();
    assert(recording_begin(64));
    assert(recording_write(0, "hello", 5));
    assert(recording_clear());
    assert(recording_state() == RECORDING_STATE_EMPTY && recording_size() == 0);
    uint8_t b;
    assert(!recording_read(0, &b, 1));
    assert(recording_begin(10) && recording_write(0, "hi", 2)); /* reusable after clear */
    puts("recording clear PASS");
}

static void test_bad_header(void) {
    reset_store();
    assert(recording_begin(32) && recording_write(0, "12345678", 8));
    ram[0] = 'X'; /* magic damaged */
    assert(recording_store_attach(&backend));
    assert(recording_state() == RECORDING_STATE_EMPTY && recording_size() == 0);
    assert(recording_begin(32) && recording_write(0, "12345678", 8));
    ram[28] ^= 0xff; /* CRC damaged */
    assert(recording_store_attach(&backend));
    assert(recording_state() == RECORDING_STATE_EMPTY);
    puts("recording bad-header detection PASS");
}

static void test_power_loss_residual(void) {
    reset_store();
    assert(recording_begin(100));
    assert(recording_write(0, "first", 5));
    assert(recording_write(5, "chunk", 5));
    /* Simulated reset: re-attach without finish and inspect the header. */
    assert(recording_store_attach(&backend));
    assert(recording_state() == RECORDING_STATE_IN_PROGRESS);
    assert(recording_size() == 10 && recording_expected() == 100);
    char got[10];
    assert(recording_read(0, got, sizeof got) && !memcmp(got, "firstchunk", 10));
    assert(recording_finish()); /* resume and seal the residual recording */
    puts("recording power-loss residual PASS");
}

static void test_serialized_writes(void) {
    reset_store();
    assert(recording_begin(64));
    assert(recording_write(8, "x", 1) == false); /* gaps are rejected */
    assert(recording_write(0, "ab", 2));
    assert(reenter_attempts == 1 && reenter_rejected == 1); /* nested write blocked */
    puts("recording serialized writes PASS");
}

int main(void) {
    test_capacity_boundary();
    test_write_read_finish();
    test_clear();
    test_bad_header();
    test_power_loss_residual();
    test_serialized_writes();
    puts("recording_store tests PASS");
    return 0;
}
