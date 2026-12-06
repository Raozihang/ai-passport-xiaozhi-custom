#include "xz_vocab.h"
#include "xz_network.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// Vocabulary API client. Everything that can block (NVS, DNS, TLS, cJSON) runs
// on its own task; the LVGL/voice worker only exchanges small events with it.
// A failed fetch is reported to the page. An answer always ends in a GRADED
// event too (ok=false when the POST failed): the page advances immediately and
// keeps scoring/advancement independent from the network, but it does hold the
// page transition until the pending answers are resolved so a need_repeat word
// can be re-inserted before the next /session page is fetched.
//
// Transport note: the primary channel is the direct origin IP on its dedicated
// plain-HTTP port 8443 (available regardless of Cloudflare's port-80 policy and
// fast on a weak link). The Cloudflare HTTPS domain is the only fallback. Each
// request tries 8443 twice (4 s), then HTTPS twice (15 s); a plain-HTTP 3xx is
// treated as "switch to HTTPS now" without waiting out the HTTP timeout. XiaoZhi
// keeps running; no pause/restart is involved.

#define VOCAB_API_TLS "https://socializing.rzh.email/vocab/api"
#define VOCAB_API_PLAIN "http://103.116.246.203:8443/vocab/api"
#define VOCAB_NS "vocab"
#define VOCAB_TASK_STACK 8192            // TLS handshake + cJSON need real stack
#define VOCAB_TASK_PRIORITY 4
#define VOCAB_EVENT_DEPTH 8             // one result per queued answer must land
#define VOCAB_CTRL_DEPTH 2
#define VOCAB_GRADE_DEPTH 8
#define VOCAB_RAW_BODY_CAP 512           // /device and /grade responses

typedef enum { CMD_FETCH = 0, CMD_CONTINUE, CMD_NEXT_PAGE, CMD_RETRY, CMD_STOP } vocab_cmd_kind_t;
typedef struct {
    uint8_t kind;
} vocab_cmd_t;
typedef struct {
    uint16_t item;
    uint8_t q;        // 1 = 盲判时选了“认识”, 0 = “不认识”
    bool familiar;    // 释义阶段选了“太熟悉了”
} vocab_grade_cmd_t;

typedef struct {
    char *body;                          // raw collector, or filter->out
    size_t cap, len;
    vocab_json_filter_t *filter;         // when set, se/sz are dropped in flight
    bool overflow;
    char location[160];                  // Location header, for 3xx diagnostics
} http_rx_t;

static const char *TAG = "vocab";

static QueueHandle_t s_ctrl, s_grades, s_events;
static TaskHandle_t s_task;
static atomic_bool s_cancelled;
static bool s_pair_pending;
static bool s_loaded;
static char s_token[65];
static char s_code[8];
static uint8_t s_last_error;
// Worker-owned: the 8443 plain-HTTP origin is the default channel; once a
// request confirms a channel, later requests start with it. HTTP success =>
// stay on HTTP; only if both HTTP attempts fail and HTTPS rescues the request
// does the preference flip to HTTPS for the rest of the boot.
static bool s_prefer_plain = true;
// Worker-owned paging state. The daily queue is fetched with offset/limit; after
// a page is consumed the UI asks for the next one via CMD_NEXT_PAGE and a retry
// repeats the page that failed instead of restarting from page one.
static uint16_t s_page_at, s_page_next, s_page_total;
static uint16_t s_request_offset;
// Cancel/retire signalling. s_busy is true while the worker is inside a network
// operation; cancel() asks it to retire when idle so its 8 KiB stack and queue
// buffers go back to the voice side as soon as possible.
static atomic_bool s_busy;
static atomic_bool s_retire;
// A network-only first failure is retried once internally (1.5 s later) before
// the page is told to show the error, so the user does not have to press 确定.
// VOCAB_ERROR_NETWORK is enum value 0, so a separate "valid" flag is required:
// comparing the stored value alone would treat "no error" as a network failure.
static bool s_defer_network_error;
static bool s_deferred_error_valid;
static bool s_request_ok;               // a fetch/continue actually succeeded
static uint8_t s_deferred_error;
#define VOCAB_WIFI_WAIT_MS 200
#define VOCAB_WIFI_WAIT_TRIES 25        // 5 s total
#define VOCAB_RETRY_DELAY_MS 1500

void xz_vocab_items_free(vocab_item_t *items) { free(items); }

static uint8_t vocab_error_for(int status) {
    if (status == -2) return VOCAB_ERROR_SERVICE;    // response larger than buffer
    if (status <= 0) return VOCAB_ERROR_NETWORK;     // connect/TLS/DNS/redirect failure
    return VOCAB_ERROR_SERVICE;                      // any HTTP 4xx/5xx
}

// Allocation/parse failures are logged explicitly so a field log can tell
// "内存不足" apart from a real service error; the page shows a matching hint.
static uint8_t vocab_memory_error(const char *what) {
    ESP_LOGW(TAG, "内存不足 %s heap=%u largest=%u", what, (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    return VOCAB_ERROR_MEMORY;
}

static uint8_t vocab_parse_error(const char *what) {
    size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    if (largest < 4096) return vocab_memory_error(what);   // cJSON had no room
    ESP_LOGW(TAG, "JSON 解析失败 %s heap=%u largest=%u", what, (unsigned)esp_get_free_heap_size(),
             (unsigned)largest);
    return VOCAB_ERROR_SERVICE;
}

static void post_event(xz_vocab_event_t *event) {
    if (atomic_load(&s_cancelled)) {
        if (event->kind == XZ_VOCAB_EVENT_READY) free(event->items);
        return;
    }
    if (!s_events || xQueueSend(s_events, event, 0) != pdTRUE) {
        ESP_LOGW(TAG, "结果队列已满，丢弃事件 %u", event->kind);
        if (event->kind == XZ_VOCAB_EVENT_READY) free(event->items);
    }
}

static void post_error(uint8_t error) {
    if (s_defer_network_error && error == VOCAB_ERROR_NETWORK) {
        s_deferred_error = error;        // the fetch wrapper retries once
        s_deferred_error_valid = true;
        return;
    }
    xz_vocab_event_t event = {.kind = XZ_VOCAB_EVENT_ERROR, .error = error};
    post_event(&event);
}

// Wait (up to 5 s, 200 ms poll) for an association plus an IPv4 address. Opening
// the page right after wake or during a reconnect must not fail with
// "需要 Wi-Fi" before the station is actually online.
static void vocab_wait_network(void) {
    for (unsigned i = 0; i < VOCAB_WIFI_WAIT_TRIES; ++i) {
        if (xz_wifi_online() || atomic_load(&s_cancelled)) return;
        vTaskDelay(pdMS_TO_TICKS(VOCAB_WIFI_WAIT_MS));
    }
    ESP_LOGW(TAG, "Wi-Fi 未就绪（等待 %u ms）", (unsigned)(VOCAB_WIFI_WAIT_TRIES * VOCAB_WIFI_WAIT_MS));
}

static void post_pairing(void) {
    s_request_ok = true;
    xz_vocab_event_t event = {.kind = XZ_VOCAB_EVENT_PAIRING};
    memcpy(event.code, s_code, sizeof event.code);
    post_event(&event);
}

static void post_ready(vocab_item_t *items, uint16_t count, uint16_t total, uint16_t done,
                       const char *date, uint16_t offset, uint16_t next_offset) {
    s_request_ok = true;
    s_page_at = offset;
    s_page_next = next_offset;
    s_page_total = total;
    xz_vocab_event_t event = {.kind = XZ_VOCAB_EVENT_READY, .items = items, .count = count,
                              .total = total, .done = done, .offset = offset,
                              .next_offset = next_offset};
    if (date) {
        size_t n = strlen(date);
        if (n >= sizeof event.date) n = sizeof event.date - 1;
        memcpy(event.date, date, n);
        event.date[n] = '\0';
    }
    post_event(&event);
}

// Every answer resolves here, success or not: the page keeps a "waiting for
// results" counter so it can finish a page only after the outstanding answers
// are known (a need_repeat word must be re-shown before the next page).
static void post_graded(uint16_t item, bool ok, uint16_t pass_count, bool passed,
                        bool need_repeat, uint16_t done, uint16_t total) {
    xz_vocab_event_t event = {.kind = XZ_VOCAB_EVENT_GRADED,
                              .ok = ok ? 1 : 0,
                              .item = item,
                              .pass_count = pass_count,
                              .passed = passed ? 1 : 0,
                              .need_repeat = need_repeat ? 1 : 0,
                              .done = done,
                              .total = total};
    post_event(&event);
}

// ---- identity (default "nvs" partition) -----------------------------------

static void identity_load(void) {
    if (s_loaded) return;
    s_loaded = true;
    s_token[0] = s_code[0] = '\0';
    nvs_handle_t handle;
    if (nvs_open(VOCAB_NS, NVS_READONLY, &handle) != ESP_OK) return;
    size_t len = sizeof s_token;
    if (nvs_get_str(handle, "token", s_token, &len) != ESP_OK || !vocab_token_valid(s_token))
        s_token[0] = '\0';
    len = sizeof s_code;
    if (nvs_get_str(handle, "code", s_code, &len) != ESP_OK || !s_code[0]) s_code[0] = '\0';
    uint8_t pair = 0;
    if (nvs_get_u8(handle, "pair", &pair) == ESP_OK && s_token[0]) s_pair_pending = pair != 0;
    nvs_close(handle);
}

// Read-only NVS access is safe from the XiaoZhi worker while the vocabulary
// worker owns registration; only the persisted token is needed here.
bool xz_vocab_token(char token[XZ_VOCAB_TOKEN_BYTES]) {
    if (!token) return false;
    token[0] = '\0';
    nvs_handle_t handle;
    if (nvs_open(VOCAB_NS, NVS_READONLY, &handle) != ESP_OK) return false;
    size_t length = XZ_VOCAB_TOKEN_BYTES;
    esp_err_t err = nvs_get_str(handle, "token", token, &length);
    nvs_close(handle);
    if (err != ESP_OK || !vocab_token_valid(token)) {
        token[0] = '\0';
        return false;
    }
    return true;
}

static bool identity_save(void) {
    nvs_handle_t handle;
    if (nvs_open(VOCAB_NS, NVS_READWRITE, &handle) != ESP_OK) return false;
    bool ok = nvs_set_str(handle, "token", s_token) == ESP_OK &&
              nvs_set_str(handle, "code", s_code) == ESP_OK &&
              nvs_set_u8(handle, "pair", s_pair_pending ? 1 : 0) == ESP_OK;
    ok = ok && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return ok;
}

static void identity_clear(void) {
    s_token[0] = s_code[0] = '\0';
    s_pair_pending = false;
    nvs_handle_t handle;
    if (nvs_open(VOCAB_NS, NVS_READWRITE, &handle) != ESP_OK) return;
    (void)nvs_erase_key(handle, "token");
    (void)nvs_erase_key(handle, "pair");
    (void)nvs_commit(handle);
    nvs_close(handle);
}

// ---- HTTPS ----------------------------------------------------------------

static esp_err_t http_event(esp_http_client_event_t *event) {
    http_rx_t *rx = event->user_data;
    if (!rx) return ESP_OK;
    if (event->event_id == HTTP_EVENT_ON_HEADER && event->header_key && event->header_value &&
        !strcasecmp(event->header_key, "Location")) {
        snprintf(rx->location, sizeof rx->location, "%s", event->header_value);
        return ESP_OK;
    }
    if (event->event_id != HTTP_EVENT_ON_DATA || event->data_len <= 0) return ESP_OK;
    if (rx->filter) {
        if (!vocab_json_filter_push(rx->filter, event->data, (size_t)event->data_len)) {
            rx->overflow = true;
            return ESP_FAIL;             // aborts the transfer early
        }
        return ESP_OK;
    }
    if (rx->len + (size_t)event->data_len >= rx->cap) {
        rx->overflow = true;
        return ESP_FAIL;
    }
    memcpy(rx->body + rx->len, event->data, (size_t)event->data_len);
    rx->len += (size_t)event->data_len;
    rx->body[rx->len] = '\0';
    return ESP_OK;
}

static void rx_reset(http_rx_t *rx) {
    rx->len = 0;
    rx->overflow = false;
    rx->location[0] = '\0';
    if (rx->filter) vocab_json_filter_init(rx->filter, rx->filter->out, rx->filter->cap);
    else if (rx->body && rx->cap) rx->body[0] = '\0';
}

// One connection attempt. Returns the HTTP status, or a negative
// transport/configuration code: -1 connect/send/read failure, -2 response larger
// than the buffer, -3 redirect (auto redirect is disabled on purpose).
static int http_attempt(const char *url, const char *post, int timeout_ms, bool tls,
                        http_rx_t *rx) {
    rx_reset(rx);
    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = timeout_ms,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
        .crt_bundle_attach = tls ? esp_crt_bundle_attach : NULL,
        .disable_auto_redirect = true,
        .event_handler = http_event,
        .user_data = rx,
        .user_agent = "FoloToy-AI-Passport/2.1",
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        ESP_LOGW(TAG, "HTTP 客户端分配失败");
        return -1;
    }
    esp_http_client_set_header(client, "Accept", "application/json");
    if (post) {
        esp_http_client_set_method(client, HTTP_METHOD_POST);
        esp_http_client_set_header(client, "Content-Type", "application/json");
        esp_http_client_set_post_field(client, post, (int)strlen(post));
    }
    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    int err_no = esp_http_client_get_errno(client);
    int tls_error = 0, tls_flags = 0;
    if (tls) esp_http_client_get_and_clear_last_tls_error(client, &tls_error, &tls_flags);
    esp_http_client_cleanup(client);
    if (rx->overflow) {
        ESP_LOGW(TAG, "响应超出缓冲 (%u 字节上限)", (unsigned)rx->cap);
        return -2;
    }
    // Auto redirect is disabled so the caller can treat a plain-HTTP 3xx as
    // "switch to the HTTPS attempts now" instead of as an error.
    if (status >= 300 && status < 400) return status;
    if (err == ESP_ERR_HTTP_MAX_REDIRECT) return -3;
    if (err != ESP_OK && status < 400) {
        // Keep the low-level cause visible in the serial log: the second TLS
        // handshake fails for heap reasons and looks like a plain timeout.
        if (tls)
            ESP_LOGW(TAG, "HTTPS 连接失败 err=%s errno=%d tls=0x%x flags=0x%x",
                     esp_err_to_name(err), err_no, tls_error, tls_flags);
        else
            ESP_LOGW(TAG, "HTTP(8443) 连接失败 err=%s errno=%d", esp_err_to_name(err), err_no);
        return -1;
    }
    return status;
}

// Runs one API request through the attempt plan and returns the first HTTP
// status received, or the last transport error when every attempt failed.
// A plain-HTTP 3xx (Cloudflare "Always Use HTTPS") skips the remaining HTTP
// timeouts and jumps directly to the HTTPS attempts.
static int vocab_request(const char *path, const char *post, http_rx_t *rx) {
    vocab_attempt_t plan[VOCAB_ATTEMPT_COUNT];
    vocab_attempt_plan(plan);
    // A confirmed channel is tried first; the other scheme stays as fallback.
    // Plan indices are HTTP,HTTP,HTTPS,HTTPS.
    unsigned order[VOCAB_ATTEMPT_COUNT];
    if (s_prefer_plain) {
        unsigned plain[VOCAB_ATTEMPT_COUNT] = {0, 1, 2, 3};
        memcpy(order, plain, sizeof order);
    } else {
        unsigned tls[VOCAB_ATTEMPT_COUNT] = {2, 3, 0, 1};
        memcpy(order, tls, sizeof order);
    }
    char url[192];
    int status = -1;
    for (unsigned n = 0; n < VOCAB_ATTEMPT_COUNT; ++n) {
        unsigned i = order[n];
        const char *base = plan[i].tls ? VOCAB_API_TLS : VOCAB_API_PLAIN;
        if (snprintf(url, sizeof url, "%s%s", base, path) >= (int)sizeof url) return -1;
        ESP_LOGI(TAG, "%s%s heap=%u largest=%u rssi=%d", plan[i].tls ? "尝试 HTTPS " : "尝试 HTTP ",
                 path, (unsigned)esp_get_free_heap_size(),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), xz_wifi_rssi());
        int64_t started = esp_timer_get_time();
        status = http_attempt(url, post, plan[i].timeout_ms, plan[i].tls, rx);
        if (status >= 100) {
            if (!plan[i].tls && status >= 300 && status < 400) {
                // Cloudflare-style redirect to HTTPS: information, not an error.
                // Log where it points and jump straight to the TLS attempts.
                ESP_LOGW(TAG, "HTTP 被重定向到 %s", rx->location[0] ? rx->location : "(无 Location 头)");
                while (n + 1 < VOCAB_ATTEMPT_COUNT && !plan[order[n + 1]].tls) ++n;
                continue;
            }
            if (status >= 400)
                ESP_LOGW(TAG, "通道 %s HTTP %d", plan[i].tls ? "HTTPS" : "HTTP(8443)", status);
            s_prefer_plain = !plan[i].tls;
            ESP_LOGI(TAG, "通道 %s 响应 status=%d %lld ms",
                     plan[i].tls ? "HTTPS" : "HTTP(8443)", status,
                     (long long)((esp_timer_get_time() - started) / 1000));
            return status;
        }
        // Oversized body is scheme independent, do not spend more timeouts.
        if (status == -2) return status;
    }
    return status;
}

static const cJSON *json_object(const cJSON *root, const char *key) {
    return cJSON_GetObjectItemCaseSensitive(root, key);
}

static int json_int(const cJSON *root, const char *key, int fallback) {
    const cJSON *item = json_object(root, key);
    return cJSON_IsNumber(item) ? item->valueint : fallback;
}

// Flags arrive as JSON booleans; older/newer servers may encode them as 0/1
// integers, and a missing key must not read as a hard failure.
static bool json_flag(const cJSON *root, const char *key, bool fallback) {
    const cJSON *item = json_object(root, key);
    if (cJSON_IsBool(item)) return cJSON_IsTrue(item);
    if (cJSON_IsNumber(item)) return item->valueint != 0;
    return fallback;
}

static const char *json_string(const cJSON *root, const char *key) {
    const cJSON *item = json_object(root, key);
    return cJSON_IsString(item) && item->valuestring ? item->valuestring : NULL;
}

// ---- requests -------------------------------------------------------------

static bool register_device(void) {
    s_last_error = VOCAB_ERROR_SERVICE;
    uint8_t mac[6];
    if (esp_efuse_mac_get_default(mac) != ESP_OK) return false;
    char device[18];
    vocab_mac_string(mac, device);
    char request[160];
    // The server stores the firmware version so the app can offer "update
    // available" to phones and report statistics per release.
    snprintf(request, sizeof request, "{\"device_id\":\"%s\",\"fw\":\"%s\"}", device,
             esp_app_get_description()->version);
    char body[VOCAB_RAW_BODY_CAP];
    http_rx_t rx = {.body = body, .cap = sizeof body};
    int status = vocab_request("/device", request, &rx);
    if (status != 200) {
        s_last_error = vocab_error_for(status);
        ESP_LOGW(TAG, "设备注册失败 HTTP %d", status);
        return false;
    }
    cJSON *root = cJSON_Parse(body);
    if (!root) {
        s_last_error = vocab_parse_error("device 响应");
        return false;
    }
    const char *token = json_string(root, "token");
    const char *code = json_string(root, "code");
    bool ok = token && vocab_token_valid(token);
    if (ok) {
        snprintf(s_token, sizeof s_token, "%s", token);
        vocab_ascii_copy(s_code, sizeof s_code, code);
        // A returned code is required to pair; without one the page still works
        // when the account already owns this device.
        if (!s_code[0]) snprintf(s_code, sizeof s_code, "------");
        s_pair_pending = true;
        if (!identity_save()) ESP_LOGW(TAG, "配对信息写入 NVS 失败");
        ESP_LOGI(TAG, "设备注册成功，配对码 %s", s_code);
    }
    cJSON_Delete(root);
    if (!ok) {
        s_last_error = VOCAB_ERROR_SERVICE;
        ESP_LOGW(TAG, "设备注册响应缺少有效 token");
        return false;
    }
    return true;
}

// Streaming parse of the compact (se/sz-filtered) /session body: cJSON only
// sees the small envelope and then one item object at a time, so a 20-word day
// costs a few hundred bytes of transient tree instead of a full copy of the
// response. Returns 0 on success, -1 on a service/format error and -2 when an
// allocation failed (the page shows a distinct 内存不足 hint for -2).
#define VOCAB_ENVELOPE_CAP 512
#define VOCAB_ITEM_JSON_CAP 640
static int parse_session(const char *body, uint16_t request_offset, vocab_item_t **out_items,
                         uint16_t *out_count, uint16_t *out_total, uint16_t *out_done,
                         uint16_t *out_offset, uint16_t *out_next, char *out_date,
                         size_t date_cap) {
    char envelope[VOCAB_ENVELOPE_CAP];
    if (!vocab_json_envelope(body, envelope, sizeof envelope)) {
        ESP_LOGW(TAG, "session 响应格式异常（缺少 items 数组或 envelope 过大）");
        return -1;
    }
    cJSON *root = cJSON_Parse(envelope);
    if (!root) return heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < 4096 ? -2 : -1;
    int total = json_int(root, "total", 0);
    int done = json_int(root, "done", 0);
    int offset = json_int(root, "offset", request_offset);
    int next = json_int(root, "next_offset", -1);
    const char *date = json_string(root, "date");
    if (out_date && date_cap) {
        size_t n = 0;
        if (date) {
            n = strlen(date);
            if (n >= date_cap) n = date_cap - 1;
            memcpy(out_date, date, n);
        }
        out_date[n] = '\0';
    }
    cJSON_Delete(root);

    unsigned reported = vocab_json_items_count(body);
    unsigned count = reported > XZ_VOCAB_MAX_ITEMS ? XZ_VOCAB_MAX_ITEMS : reported;
    vocab_item_t *items = count ? calloc(count, sizeof *items) : NULL;
    if (count && !items) return -2;
    vocab_json_items_t iter;
    if (!vocab_json_items_begin(body, &iter)) {
        free(items);
        return -1;
    }
    char element[VOCAB_ITEM_JSON_CAP];
    uint16_t used = 0;
    for (unsigned parsed_items = 0; parsed_items < count; ++parsed_items) {
        if (!vocab_json_items_next(&iter, element, sizeof element)) {
            free(items);
            return -1;                 // truncated/unbalanced items array
        }
        cJSON *item = cJSON_Parse(element);
        if (!item) {
            free(items);
            return heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < 2048 ? -2 : -1;
        }
        int id = json_int(item, "i", -1);
        const char *word = id >= 0 && id <= 0xFFFF ? json_string(item, "w") : NULL;
        if (word) {
            vocab_item_t *dst = &items[used];
            vocab_ascii_copy(dst->w, sizeof dst->w, word);
            if (dst->w[0]) {
                dst->i = (uint16_t)id;
                // Real IPA as served: the page renders it through the 16px
                // ui_font_ipa fallback face, so keep the UTF-8 bytes intact
                // instead of transliterating to ASCII.
                vocab_utf8_copy(dst->p, sizeof dst->p, json_string(item, "p"),
                                sizeof dst->p - 1);
                vocab_utf8_copy(dst->t, sizeof dst->t, json_string(item, "t"),
                                sizeof dst->t - 1);
                int passes = json_int(item, "pass_count", 0);
                dst->pass_count = (uint8_t)(passes < 0 ? 0 : passes > 3 ? 3 : passes);
                dst->passed = json_flag(item, "passed", false);
                ++used;
            }
        }
        cJSON_Delete(item);
    }
    if (count && !used) {
        free(items);
        return -1;                     // server items unusable: treat as failure
    }
    *out_items = used ? items : NULL;
    *out_count = used;
    // Pagination: the server reports the whole day's queue in "total" and the
    // offset of the next page in "next_offset". Keep total independent of the
    // page size so progress can show e.g. 26/100 while only 25 items are held.
    if (offset < 0 || offset > 0xFFFF) offset = request_offset;
    if (total < 0 || total > 0xFFFF) total = offset + used;
    uint16_t page_at = (uint16_t)offset;
    uint16_t total_u = (uint16_t)total;
    if (total_u < page_at + used) total_u = (uint16_t)(page_at + used);
    uint16_t next_u;
    if (next < 0 || next > 0xFFFF) next_u = (uint16_t)(page_at + used);
    else next_u = (uint16_t)next;
    if (next_u < page_at + used) next_u = (uint16_t)(page_at + used);
    if (next_u > total_u) next_u = total_u;
    *out_total = total_u;
    *out_done = (uint16_t)(done > 0 && done <= 0xFFFF ? done : 0);
    *out_offset = page_at;
    *out_next = next_u;
    return 0;
}

static void fetch_session(uint16_t offset) {
    identity_load();
    if (!s_token[0]) {
        post_error(VOCAB_ERROR_SERVICE);
        return;
    }
    char *body = malloc(VOCAB_JSON_FILTER_CAP);
    if (!body) {
        post_error(vocab_memory_error("session 缓冲"));
        return;
    }
    vocab_json_filter_t filter;
    vocab_json_filter_init(&filter, body, VOCAB_JSON_FILTER_CAP);
    char path[128];
    snprintf(path, sizeof path, "/session?token=%s&offset=%u&limit=%u", s_token,
             (unsigned)offset, (unsigned)XZ_VOCAB_PAGE_LIMIT);
    http_rx_t rx = {.filter = &filter};
    int status = vocab_request(path, NULL, &rx);
    bool complete = vocab_json_filter_complete(&filter);
    if (status == 401 || status == 403) {
        free(body);
        // The account no longer knows this device: register again so the page can
        // show a fresh pairing code instead of an endless auth error.
        ESP_LOGW(TAG, "token 失效，重新注册");
        identity_clear();
        if (register_device()) post_pairing();
        else post_error(s_last_error);
        return;
    }
    if (status != 200 || !complete) {
        free(body);
        if (status == 200) {
            ESP_LOGW(TAG, "session 响应不完整/超出缓冲");
            post_error(VOCAB_ERROR_SERVICE);
        } else {
            ESP_LOGW(TAG, "取词失败 status=%d", status);
            post_error(vocab_error_for(status));
        }
        return;
    }
    vocab_item_t *items = NULL;
    uint16_t count = 0, total = 0, done = 0, page_at = offset, next = offset;
    char date[12] = {0};
    int parsed = parse_session(body, offset, &items, &count, &total, &done, &page_at, &next, date,
                               sizeof date);
    free(body);
    if (parsed == -2) {
        post_error(VOCAB_ERROR_MEMORY);
        return;
    }
    if (parsed != 0) {
        post_error(VOCAB_ERROR_SERVICE);
        return;
    }
    ESP_LOGI(TAG, "取词成功 offset=%u 本页 %u 词，已学 %u/%u，下一页 offset=%u", page_at, count,
             done, total, next);
    post_ready(items, count, total, done, date, page_at, next);
}

// The two-stage answer. The server derives the final rating from q + a:
// q=1&next => Good, q=0&next => Again, familiar => Easy. The 200 body also
// carries the per-word learning state (pass_count/passed/need_repeat) and the
// day's passed count, which the page uses for progress and repeat re-insertion.
// Every outcome is reported as a GRADED event (ok=false included) so the page's
// pending-answer counter always drains.
static void submit_grade(uint16_t item, uint8_t q, bool familiar) {
    identity_load();
    if (!s_token[0]) {
        ESP_LOGW(TAG, "无 token，无法提交作答 i=%u", item);
        post_graded(item, false, 0, false, false, 0, 0);
        return;
    }
    char request[176];
    snprintf(request, sizeof request, "{\"token\":\"%s\",\"i\":%u,\"q\":%u,\"a\":\"%s\"}",
             s_token, (unsigned)item, (unsigned)q, familiar ? "familiar" : "next");
    // The attempt plan already retries both schemes, so no extra outer retry is
    // needed. A 4xx is the server rejecting the answer and is not retried.
    char body[VOCAB_RAW_BODY_CAP];
    http_rx_t rx = {.body = body, .cap = sizeof body};
    int status = vocab_request("/grade", request, &rx);
    if (status == 200) {
        cJSON *root = cJSON_Parse(body);
        if (!root) {
            (void)vocab_parse_error("grade 响应");   // page resolves without repeat
            post_graded(item, false, 0, false, false, 0, 0);
            return;
        }
        bool ok = json_flag(root, "ok", true);
        int pass_count = json_int(root, "pass_count", 0);
        int done = json_int(root, "done", 0);
        int total = json_int(root, "total", 0);
        bool passed = json_flag(root, "passed", false);
        bool need_repeat = json_flag(root, "need_repeat", false);
        cJSON_Delete(root);
        if (pass_count < 0) pass_count = 0;
        if (pass_count > 0xFFFF) pass_count = 0xFFFF;
        if (done < 0) done = 0;
        if (done > 0xFFFF) done = 0xFFFF;
        if (total < 0) total = 0;
        if (total > 0xFFFF) total = 0xFFFF;
        ESP_LOGI(TAG, "作答 i=%u q=%u fam=%d pass=%d passed=%d repeat=%d done=%d/%d", item,
                 (unsigned)q, familiar, pass_count, passed, need_repeat, done, total);
        post_graded(item, ok, (uint16_t)pass_count, passed, need_repeat, (uint16_t)done,
                    (uint16_t)total);
        return;
    }
    if (status >= 400 && status < 500) {
        ESP_LOGW(TAG, "作答被拒绝 i=%u q=%u fam=%d HTTP %d", item, (unsigned)q, familiar, status);
        post_graded(item, false, 0, false, false, 0, 0);
        return;
    }
    // The word will be offered again on a later session; the page advances and
    // must not wait for this POST.
    ESP_LOGW(TAG, "作答提交失败 i=%u q=%u fam=%d", item, (unsigned)q, familiar);
    post_graded(item, false, 0, false, false, 0, 0);
}

// ---- worker ---------------------------------------------------------------

static void worker_fetch(uint16_t offset) {
    identity_load();
    if (!s_token[0]) {
        if (!register_device()) {
            post_error(s_last_error);
            return;
        }
        post_pairing();
        return;                          // wait for CMD_CONTINUE after the code is read
    }
    if (s_pair_pending) {
        post_pairing();
        return;
    }
    s_request_offset = offset;
    fetch_session(offset);
}

static void worker_continue(void) {
    identity_load();
    if (!s_token[0]) {
        worker_fetch(0);
        return;
    }
    if (s_pair_pending) {
        s_pair_pending = false;
        (void)identity_save();
    }
    s_request_offset = 0;
    fetch_session(0);
}

static void run_fetch_command(uint8_t kind) {
    vocab_wait_network();
    s_request_ok = false;
    s_deferred_error_valid = false;
    s_defer_network_error = true;
    uint16_t offset = 0;
    if (kind == CMD_NEXT_PAGE) offset = s_page_next;
    else if (kind == CMD_RETRY) offset = s_request_offset;
    if (kind == CMD_CONTINUE) worker_continue();
    else worker_fetch(offset);
    s_defer_network_error = false;
    // One internal retry for a *complete* network-class failure. A request that
    // already produced a pairing code / word queue is never retried: the enum
    // value 0 is NETWORK, hence the explicit "valid" and "request_ok" flags.
    if (s_deferred_error_valid && !s_request_ok && !atomic_load(&s_cancelled)) {
        s_deferred_error_valid = false;
        ESP_LOGW(TAG, "网络失败，%u ms 后自动重试一次", (unsigned)VOCAB_RETRY_DELAY_MS);
        vTaskDelay(pdMS_TO_TICKS(VOCAB_RETRY_DELAY_MS));
        if (!atomic_load(&s_cancelled)) {
            vocab_wait_network();
            s_request_ok = false;
            s_defer_network_error = true;
            // Same page: CMD_NEXT_PAGE/CMD_RETRY offsets are still in the state.
            if (kind == CMD_CONTINUE) worker_continue();
            else worker_fetch(offset);
            s_defer_network_error = false;
        }
    }
    if (s_request_ok) s_deferred_error_valid = false;   // success always wins
    if (s_deferred_error_valid) {
        uint8_t error = s_deferred_error;
        s_deferred_error_valid = false;
        post_error(error);
    }
    if (atomic_load(&s_cancelled)) atomic_store(&s_retire, true);
}

static void vocab_task(void *arg) {
    (void)arg;
    vocab_cmd_t command;
    vocab_grade_cmd_t grade;
    for (;;) {
        // After the page closed, retire so the task stack goes back to the voice
        // side. A command that arrived meanwhile (page reopened) keeps it alive.
        if (atomic_load(&s_retire)) {
            vocab_cmd_t pending;
            if (xQueuePeek(s_ctrl, &pending, 0) == pdTRUE && pending.kind != CMD_STOP) {
                atomic_store(&s_retire, false);
            } else {
                s_task = NULL;
                vTaskDelete(NULL);
            }
        }
        if (xQueueReceive(s_ctrl, &command, 0) == pdTRUE) {
            if (command.kind == CMD_STOP) continue;
            if (atomic_load(&s_cancelled)) continue;
            atomic_store(&s_busy, true);
            run_fetch_command(command.kind);
            atomic_store(&s_busy, false);
            continue;
        }
        if (xQueueReceive(s_grades, &grade, pdMS_TO_TICKS(50)) == pdTRUE) {
            atomic_store(&s_busy, true);
            submit_grade(grade.item, grade.q, grade.familiar);
            atomic_store(&s_busy, false);
            if (atomic_load(&s_cancelled)) atomic_store(&s_retire, true);
            continue;
        }
    }
}

static bool ensure_worker(void) {
    if (s_task) return true;
    // Queues survive a retired worker; only the task/stack is recreated.
    if (!s_ctrl) {
        s_ctrl = xQueueCreate(VOCAB_CTRL_DEPTH, sizeof(vocab_cmd_t));
        s_grades = xQueueCreate(VOCAB_GRADE_DEPTH, sizeof(vocab_grade_cmd_t));
        s_events = xQueueCreate(VOCAB_EVENT_DEPTH, sizeof(xz_vocab_event_t));
        if (!s_ctrl || !s_grades || !s_events) goto failed;
    }
    if (xTaskCreate(vocab_task, "vocab", VOCAB_TASK_STACK, NULL, VOCAB_TASK_PRIORITY, &s_task) !=
        pdPASS) {
        s_task = NULL;
        goto failed;
    }
    return true;
failed:
    if (s_ctrl) vQueueDelete(s_ctrl);
    if (s_grades) vQueueDelete(s_grades);
    if (s_events) vQueueDelete(s_events);
    s_ctrl = s_grades = s_events = NULL;
    return false;
}

static bool vocab_send_command(uint8_t kind) {
    if (!ensure_worker()) return false;
    atomic_store(&s_cancelled, false);
    vocab_cmd_t command = {.kind = kind};
    if (xQueueSend(s_ctrl, &command, 0) != pdTRUE) return false;
    // The worker may have decided to retire just as the command was queued; a
    // fresh worker then drains the still-pending command, so let it settle and
    // recreate the task if it is gone.
    vTaskDelay(1);
    if (!s_task) (void)ensure_worker();
    return true;
}

bool xz_vocab_fetch(void) { return vocab_send_command(CMD_FETCH); }

bool xz_vocab_continue(void) { return vocab_send_command(CMD_CONTINUE); }

bool xz_vocab_next_page(void) {
    if (s_page_next >= s_page_total) return false;
    return vocab_send_command(CMD_NEXT_PAGE);
}

bool xz_vocab_retry(void) { return vocab_send_command(CMD_RETRY); }

bool xz_vocab_grade(uint16_t item, uint8_t q, bool familiar) {
    if (!s_task || !s_grades) return false;
    vocab_grade_cmd_t command = {.item = item, .q = q, .familiar = familiar};
    return xQueueSend(s_grades, &command, 0) == pdTRUE;
}

bool xz_vocab_poll(xz_vocab_event_t *event) {
    if (!s_events || !event) return false;
    return xQueueReceive(s_events, event, 0) == pdTRUE;
}

void xz_vocab_cancel(void) {
    atomic_store(&s_cancelled, true);
    // Drop not-yet-sent ratings: the page is gone, the words will be offered
    // again, and the worker must be able to retire immediately.
    if (s_grades) xQueueReset(s_grades);
    xz_vocab_event_t event;
    while (s_events && xQueueReceive(s_events, &event, 0) == pdTRUE)
        if (event.kind == XZ_VOCAB_EVENT_READY) free(event.items);
    // Ask the worker to retire as soon as it is idle (no-op if absent). If a
    // request is in flight it finishes, then the own-loop retire check frees the
    // task stack; the STOP command wakes an idle worker blocked in the queue.
    atomic_store(&s_retire, true);
    if (s_ctrl) {
        vocab_cmd_t stop = {.kind = CMD_STOP};
        (void)xQueueSend(s_ctrl, &stop, 0);
    }
}
