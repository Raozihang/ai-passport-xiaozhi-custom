#include "platform/recording_store.h"
#include <string.h>

#define RECORDING_MAGIC "RCD1"
#define RECORDING_VERSION 1u

static recording_backend_t store;
static bool attached;
static bool busy;
static recording_state_t state;
static uint32_t size;
static uint32_t expected;

static uint32_t crc32(const uint8_t *p, size_t n) {
    uint32_t crc = UINT32_MAX;
    while (n--) {
        crc ^= *p++;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static void header_encode(uint8_t out[RECORDING_HEADER_BYTES]) {
    memset(out, 0, RECORDING_HEADER_BYTES);
    memcpy(out, RECORDING_MAGIC, 4);
    out[4] = RECORDING_VERSION & 0xff;
    out[5] = RECORDING_VERSION >> 8;
    out[6] = (uint8_t)state;
    out[7] = 0;
    out[8] = size & 0xff;
    out[9] = (size >> 8) & 0xff;
    out[10] = (size >> 16) & 0xff;
    out[11] = (size >> 24) & 0xff;
    out[12] = expected & 0xff;
    out[13] = (expected >> 8) & 0xff;
    out[14] = (expected >> 16) & 0xff;
    out[15] = (expected >> 24) & 0xff;
    uint32_t sum = crc32(out, 28);
    out[28] = sum & 0xff;
    out[29] = (sum >> 8) & 0xff;
    out[30] = (sum >> 16) & 0xff;
    out[31] = (sum >> 24) & 0xff;
}

static bool header_write(void) {
    uint8_t h[RECORDING_HEADER_BYTES];
    header_encode(h);
    return store.write(store.ctx, 0, h, sizeof h);
}

static uint32_t get32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void enter(void) { if (store.lock) store.lock(store.ctx); }
static void leave(void) { if (store.unlock) store.unlock(store.ctx); }

bool recording_store_attach(const recording_backend_t *backend) {
    if (!backend || !backend->read || !backend->write || !backend->erase ||
        backend->capacity <= RECORDING_HEADER_BYTES)
        return false;
    store = *backend;
    attached = true;
    busy = false;
    state = RECORDING_STATE_EMPTY;
    size = expected = 0;
    uint8_t h[RECORDING_HEADER_BYTES];
    if (!store.read(store.ctx, 0, h, sizeof h) || memcmp(h, RECORDING_MAGIC, 4) ||
        (h[4] | h[5] << 8) != RECORDING_VERSION ||
        crc32(h, 28) != get32(h + 28))
        return true; /* empty or foreign store: recognizable as no recording */
    unsigned raw_state = h[6];
    uint32_t len = get32(h + 8), want = get32(h + 12);
    if (raw_state < RECORDING_STATE_IN_PROGRESS || raw_state > RECORDING_STATE_COMPLETE ||
        len > store.capacity - RECORDING_HEADER_BYTES || want > store.capacity - RECORDING_HEADER_BYTES) {
        return true;
    }
    state = (recording_state_t)raw_state;
    size = len;
    expected = want;
    return true;
}

recording_state_t recording_state(void) { return attached ? state : RECORDING_STATE_EMPTY; }

uint32_t recording_capacity(void) {
    return attached ? store.capacity - RECORDING_HEADER_BYTES : 0;
}

uint32_t recording_size(void) { return attached ? size : 0; }

uint32_t recording_expected(void) { return attached ? expected : 0; }

bool recording_begin(uint32_t expected_size) {
    if (!attached) return false;
    enter();
    bool ok = false;
    if (!busy && expected_size <= recording_capacity()) {
        busy = true;
        state = RECORDING_STATE_EMPTY;
        size = 0;
        expected = expected_size;
        if (store.erase(store.ctx, 0, RECORDING_HEADER_BYTES)) {
            state = RECORDING_STATE_IN_PROGRESS;
            ok = header_write();
            if (!ok) state = RECORDING_STATE_EMPTY;
        }
        busy = false;
    }
    leave();
    return ok;
}

bool recording_write(uint32_t offset, const void *data, uint32_t len) {
    if (!attached || !data || !len) return false;
    enter();
    bool ok = false;
    if (!busy && state == RECORDING_STATE_IN_PROGRESS && offset == size &&
        len <= recording_capacity() - size) {
        busy = true;
        if (store.write(store.ctx, RECORDING_HEADER_BYTES + offset, data, len)) {
            uint32_t previous = size;
            size = offset + len;
            if (header_write()) {
                ok = true;
            } else {
                size = previous; /* uncommitted tail stays invisible after reset */
            }
        }
        busy = false;
    }
    leave();
    return ok;
}

bool recording_finish(void) {
    if (!attached) return false;
    enter();
    bool ok = false;
    if (!busy && state == RECORDING_STATE_IN_PROGRESS) {
        busy = true;
        recording_state_t previous = state;
        state = RECORDING_STATE_COMPLETE;
        ok = header_write();
        if (!ok) state = previous;
        busy = false;
    }
    leave();
    return ok;
}

bool recording_read(uint32_t offset, void *data, uint32_t len) {
    if (!attached || !data || !len) return false;
    enter();
    bool ok = false;
    if (offset <= size && len <= size - offset)
        ok = store.read(store.ctx, RECORDING_HEADER_BYTES + offset, data, len);
    leave();
    return ok;
}

bool recording_clear(void) {
    if (!attached) return false;
    enter();
    bool ok = false;
    if (!busy) {
        busy = true;
        state = RECORDING_STATE_EMPTY;
        size = expected = 0;
        ok = store.erase(store.ctx, 0, RECORDING_HEADER_BYTES);
        busy = false;
    }
    leave();
    return ok;
}

#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "esp_spiffs.h"
#include <fcntl.h>
#include <unistd.h>

static const char *TAG = "recording";
static int file_fd = -1;

static bool file_read(void *ctx, uint32_t offset, void *data, uint32_t len) {
    (void)ctx;
    return file_fd >= 0 && pread(file_fd, data, len, (off_t)offset) == (ssize_t)len;
}

static bool file_write(void *ctx, uint32_t offset, const void *data, uint32_t len) {
    (void)ctx;
    return file_fd >= 0 && pwrite(file_fd, data, len, (off_t)offset) == (ssize_t)len;
}

static bool file_erase(void *ctx, uint32_t offset, uint32_t len) {
    (void)ctx;
    uint8_t blank[64];
    memset(blank, 0xff, sizeof blank);
    while (len) {
        uint32_t chunk = len < sizeof blank ? len : sizeof blank;
        if (!file_write(ctx, offset, blank, chunk)) return false;
        offset += chunk;
        len -= chunk;
    }
    return true;
}

bool recording_store_mount(void) {
    if (file_fd >= 0) return true;
    static bool mounted;
    if (!mounted) {
        const esp_vfs_spiffs_conf_t conf = {
            .base_path = "/recording",
            .partition_label = "recording",
            .max_files = 2,
            .format_if_mount_failed = true,
        };
        if (esp_vfs_spiffs_register(&conf) != ESP_OK) {
            ESP_LOGW(TAG, "recording partition unavailable; recording disabled");
            return false;
        }
        mounted = true;
    }
    size_t total = 0, used = 0;
    if (esp_spiffs_info("recording", &total, &used) != ESP_OK || total <= 8192) {
        ESP_LOGW(TAG, "recording filesystem unusable (%u bytes)", (unsigned)total);
        return false;
    }
    file_fd = open("/recording/recording.bin", O_RDWR | O_CREAT, 0666);
    if (file_fd < 0) {
        ESP_LOGW(TAG, "Cannot open recording file");
        return false;
    }
    const recording_backend_t backend = {
        .ctx = NULL,
        .capacity = (uint32_t)(total - 8192), /* keep SPIFFS page overhead free */
        .read = file_read,
        .write = file_write,
        .erase = file_erase,
    };
    if (!recording_store_attach(&backend)) {
        close(file_fd);
        file_fd = -1;
        return false;
    }
    if (recording_state() == RECORDING_STATE_IN_PROGRESS)
        ESP_LOGW(TAG, "Recovered interrupted recording: %u bytes", (unsigned)recording_size());
    return true;
}
#endif
