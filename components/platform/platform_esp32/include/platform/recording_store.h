#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Recording store: one bounded, append-only recording kept in a dedicated
 * data partition. The 32-byte header ("RCD1") records the committed length and
 * a CRC, so a recording interrupted by power loss is still identifiable: the
 * state stays IN_PROGRESS and recording_size() reports the bytes that reached
 * the store before the reset. The store is deliberately backend-agnostic so
 * the same logic runs on the device (SPIFFS) and in host unit tests (RAM).
 *
 * Writes are serialized: the caller must pass the next contiguous offset and
 * only one mutating call may run at a time. The backend may provide lock/unlock
 * hooks to serialize callers from different tasks.
 */

enum { RECORDING_HEADER_BYTES = 32 };

typedef enum {
    RECORDING_STATE_EMPTY = 0,
    RECORDING_STATE_IN_PROGRESS = 1, /* also the recoverable power-loss state */
    RECORDING_STATE_COMPLETE = 2,
} recording_state_t;

typedef struct {
    void *ctx;
    uint32_t capacity; /* addressable bytes, header included */
    bool (*read)(void *ctx, uint32_t offset, void *data, uint32_t len);
    bool (*write)(void *ctx, uint32_t offset, const void *data, uint32_t len);
    /* Erase semantics may be flash erase or a plain 0xFF overwrite; used only
     * for the header sector. */
    bool (*erase)(void *ctx, uint32_t offset, uint32_t len);
    void (*lock)(void *ctx);   /* optional */
    void (*unlock)(void *ctx); /* optional */
} recording_backend_t;

/* Attach a backend and inspect its header. Returns false for invalid input;
 * a missing/foreign header is not an error and reports RECORDING_STATE_EMPTY. */
bool recording_store_attach(const recording_backend_t *backend);
recording_state_t recording_state(void);
uint32_t recording_capacity(void);
uint32_t recording_size(void);
uint32_t recording_expected(void);

bool recording_begin(uint32_t expected_size);
bool recording_write(uint32_t offset, const void *data, uint32_t len);
bool recording_finish(void);
bool recording_read(uint32_t offset, void *data, uint32_t len);
bool recording_clear(void);

#ifdef ESP_PLATFORM
/* Mount the SPIFFS "recording" partition and attach its backing file. Returns
 * false when the partition is absent or the filesystem cannot be mounted. */
bool recording_store_mount(void);
#endif
