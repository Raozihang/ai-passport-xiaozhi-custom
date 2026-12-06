#include "xz_vocab.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Vocabulary API client. Everything that can block (NVS, DNS, TLS, cJSON) runs
// on its own task; the LVGL/voice worker only exchanges small events with it.
// A failed fetch is reported to the page, while a failed rating is retried once
// in the background and then only logged: the page has already advanced and
// must stay responsive.

#define VOCAB_API "https://socializing.rzh.email/vocab/api"
#define VOCAB_NS "vocab"
#define VOCAB_TIMEOUT_MS 8000
#define VOCAB_TASK_STACK 8192            // TLS handshake + cJSON need real stack
#define VOCAB_TASK_PRIORITY 4
#define VOCAB_EVENT_DEPTH 4
#define VOCAB_CTRL_DEPTH 2
#define VOCAB_GRADE_DEPTH 8
#define VOCAB_RAW_BODY_CAP 512           // /device and /grade responses

typedef enum { CMD_FETCH = 0, CMD_CONTINUE } vocab_cmd_kind_t;
typedef struct {
    uint8_t kind;
} vocab_cmd_t;
typedef struct {
    uint16_t item;
    uint8_t grade;
} vocab_grade_cmd_t;

typedef struct {
    char *body;                          // raw collector, or filter->out
    size_t cap, len;
    vocab_json_filter_t *filter;         // when set, se/sz are dropped in flight
    bool overflow;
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

void xz_vocab_items_free(vocab_item_t *items) { free(items); }

static uint8_t vocab_error_for(int status) {
    if (status <= 0 || status == 408 || status == 425 || status == 429 || status >= 500)
        return VOCAB_ERROR_NETWORK;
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
    xz_vocab_event_t event = {.kind = XZ_VOCAB_EVENT_ERROR, .error = error};
    post_event(&event);
}

static void post_pairing(void) {
    xz_vocab_event_t event = {.kind = XZ_VOCAB_EVENT_PAIRING};
    memcpy(event.code, s_code, sizeof event.code);
    post_event(&event);
}

static void post_ready(vocab_item_t *items, uint16_t count, uint16_t total, uint16_t done,
                       const char *date) {
    xz_vocab_event_t event = {.kind = XZ_VOCAB_EVENT_READY, .items = items, .count = count,
                              .total = total, .done = done};
    if (date) {
        size_t n = strlen(date);
        if (n >= sizeof event.date) n = sizeof event.date - 1;
        memcpy(event.date, date, n);
        event.date[n] = '\0';
    }
    post_event(&event);
}

static void post_graded(uint16_t done, uint16_t total) {
    xz_vocab_event_t event = {.kind = XZ_VOCAB_EVENT_GRADED, .done = done, .total = total};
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
    if (event->event_id != HTTP_EVENT_ON_DATA || event->data_len <= 0 || !rx) return ESP_OK;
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

// Returns the HTTP status, or a negative transport/configuration code.
// -1: connect/send/read failure, -2: response larger than the buffer,
// -3: redirect (auto redirect is disabled on purpose).
static int https_request(const char *url, const char *post, http_rx_t *rx) {
    rx->len = 0;
    rx->overflow = false;
    if (rx->body && rx->cap) rx->body[0] = '\0';
    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = VOCAB_TIMEOUT_MS,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true,
        .event_handler = http_event,
        .user_data = rx,
        .user_agent = "FoloToy-AI-Passport/2.1",
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return -1;
    esp_http_client_set_header(client, "Accept", "application/json");
    if (post) {
        esp_http_client_set_method(client, HTTP_METHOD_POST);
        esp_http_client_set_header(client, "Content-Type", "application/json");
        esp_http_client_set_post_field(client, post, (int)strlen(post));
    }
    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (rx->overflow) return -2;
    if (err == ESP_ERR_HTTP_MAX_REDIRECT) return -3;
    if (err != ESP_OK && status < 400) return -1;
    return status;
}

static const cJSON *json_object(const cJSON *root, const char *key) {
    return cJSON_GetObjectItemCaseSensitive(root, key);
}

static int json_int(const cJSON *root, const char *key, int fallback) {
    const cJSON *item = json_object(root, key);
    return cJSON_IsNumber(item) ? item->valueint : fallback;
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
    char request[64];
    snprintf(request, sizeof request, "{\"device_id\":\"%s\"}", device);
    char body[VOCAB_RAW_BODY_CAP];
    http_rx_t rx = {.body = body, .cap = sizeof body};
    int status = https_request(VOCAB_API "/device", request, &rx);
    if (status != 200) {
        s_last_error = vocab_error_for(status);
        ESP_LOGW(TAG, "设备注册失败 HTTP %d", status);
        return false;
    }
    cJSON *root = cJSON_Parse(body);
    if (!root) return false;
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
    if (!ok) return false;
    return true;
}

static int parse_session(const char *body, vocab_item_t **out_items, uint16_t *out_count,
                         uint16_t *out_total, uint16_t *out_done, char *out_date,
                         size_t date_cap) {
    cJSON *root = cJSON_Parse(body);
    if (!root) return -1;
    int total = json_int(root, "total", 0);
    int done = json_int(root, "done", 0);
    const char *date = json_string(root, "date");
    const cJSON *array = json_object(root, "items");
    if (!cJSON_IsArray(array)) {
        cJSON_Delete(root);
        return -1;
    }
    int reported = cJSON_GetArraySize(array);
    int count = reported > XZ_VOCAB_MAX_ITEMS ? XZ_VOCAB_MAX_ITEMS : reported;
    vocab_item_t *items = count > 0 ? calloc((size_t)count, sizeof *items) : NULL;
    if (count > 0 && !items) {
        cJSON_Delete(root);
        return -1;
    }
    uint16_t used = 0;
    for (int i = 0; i < count; ++i) {
        const cJSON *element = cJSON_GetArrayItem(array, i);
        if (!cJSON_IsObject(element)) continue;
        vocab_item_t *item = &items[used];
        int id = json_int(element, "i", -1);
        if (id < 0 || id > 0xFFFF) continue;
        const char *word = json_string(element, "w");
        if (!word) continue;
        vocab_ascii_copy(item->w, sizeof item->w, word);
        if (!item->w[0]) continue;
        item->i = (uint16_t)id;
        vocab_phonetic_ascii(json_string(element, "p"), item->p, sizeof item->p);
        vocab_utf8_copy(item->t, sizeof item->t, json_string(element, "t"), sizeof item->t - 1);
        ++used;
    }
    if (date && date_cap) {
        size_t n = strlen(date);
        if (n >= date_cap) n = date_cap - 1;
        memcpy(out_date, date, n);
        out_date[n] = '\0';
    }
    cJSON_Delete(root);
    if (count > 0 && used == 0) {
        free(items);
        return -1;                       // server items unusable: treat as failure
    }
    *out_items = used ? items : NULL;
    *out_count = used;
    *out_total = (uint16_t)(total > 0 && total <= 0xFFFF ? total : used);
    *out_done = (uint16_t)(done > 0 && done <= 0xFFFF ? done : 0);
    return 0;
}

static void fetch_session(void) {
    identity_load();
    if (!s_token[0]) {
        post_error(VOCAB_ERROR_SERVICE);
        return;
    }
    char *body = malloc(VOCAB_JSON_FILTER_CAP);
    if (!body) {
        ESP_LOGW(TAG, "单词数据缓冲分配失败");
        post_error(VOCAB_ERROR_SERVICE);
        return;
    }
    vocab_json_filter_t filter;
    vocab_json_filter_init(&filter, body, VOCAB_JSON_FILTER_CAP);
    char url[160];
    snprintf(url, sizeof url, VOCAB_API "/session?token=%s", s_token);
    http_rx_t rx = {.filter = &filter};
    int status = https_request(url, NULL, &rx);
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
        ESP_LOGW(TAG, "取词失败 HTTP %d", status);
        post_error(vocab_error_for(status));
        return;
    }
    vocab_item_t *items = NULL;
    uint16_t count = 0, total = 0, done = 0;
    char date[12] = {0};
    int parsed = parse_session(body, &items, &count, &total, &done, date, sizeof date);
    free(body);
    if (parsed != 0) {
        post_error(VOCAB_ERROR_SERVICE);
        return;
    }
    ESP_LOGI(TAG, "取词成功 %u 词，已学 %u/%u", count, done, total);
    post_ready(items, count, total, done, date);
}

static void submit_grade(uint16_t item, uint8_t grade) {
    identity_load();
    if (!s_token[0]) return;
    char request[144];
    snprintf(request, sizeof request, "{\"token\":\"%s\",\"i\":%u,\"g\":%u}", s_token,
             (unsigned)item, (unsigned)grade);
    // One retry covers a transient TLS/socket error. A 4xx is the server
    // rejecting the rating, so it is not repeated.
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        char body[VOCAB_RAW_BODY_CAP];
        http_rx_t rx = {.body = body, .cap = sizeof body};
        int status = https_request(VOCAB_API "/grade", request, &rx);
        if (status == 200) {
            cJSON *root = cJSON_Parse(body);
            if (root) {
                int done = json_int(root, "done", -1);
                int total = json_int(root, "total", -1);
                cJSON_Delete(root);
                if (done >= 0 && total >= 0)
                    post_graded((uint16_t)(done > 0xFFFF ? 0xFFFF : done),
                                (uint16_t)(total > 0xFFFF ? 0xFFFF : total));
            }
            return;
        }
        if (status >= 400 && status < 500) {
            ESP_LOGW(TAG, "评分被拒绝 i=%u g=%u HTTP %d", item, grade, status);
            return;
        }
        if (attempt == 0) vTaskDelay(pdMS_TO_TICKS(300));
    }
    // The word was already shown as learned locally; the server will offer it
    // again on a later session. Nothing on the page depends on this POST.
    ESP_LOGW(TAG, "评分提交失败 i=%u g=%u", item, grade);
}

// ---- worker ---------------------------------------------------------------

static void worker_fetch(void) {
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
    fetch_session();
}

static void worker_continue(void) {
    identity_load();
    if (!s_token[0]) {
        worker_fetch();
        return;
    }
    if (s_pair_pending) {
        s_pair_pending = false;
        (void)identity_save();
    }
    fetch_session();
}

static void vocab_task(void *arg) {
    (void)arg;
    vocab_cmd_t command;
    vocab_grade_cmd_t grade;
    for (;;) {
        if (xQueueReceive(s_ctrl, &command, 0) == pdTRUE) {
            if (atomic_load(&s_cancelled)) continue;
            if (command.kind == CMD_CONTINUE) worker_continue();
            else worker_fetch();
            continue;
        }
        if (xQueueReceive(s_grades, &grade, pdMS_TO_TICKS(50)) == pdTRUE) {
            submit_grade(grade.item, grade.grade);
            continue;
        }
    }
}

static bool ensure_worker(void) {
    if (s_task) return true;
    s_ctrl = xQueueCreate(VOCAB_CTRL_DEPTH, sizeof(vocab_cmd_t));
    s_grades = xQueueCreate(VOCAB_GRADE_DEPTH, sizeof(vocab_grade_cmd_t));
    s_events = xQueueCreate(VOCAB_EVENT_DEPTH, sizeof(xz_vocab_event_t));
    if (!s_ctrl || !s_grades || !s_events) goto failed;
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

bool xz_vocab_fetch(void) {
    if (!ensure_worker()) return false;
    atomic_store(&s_cancelled, false);
    vocab_cmd_t command = {.kind = CMD_FETCH};
    return xQueueSend(s_ctrl, &command, 0) == pdTRUE;
}

bool xz_vocab_continue(void) {
    if (!ensure_worker()) return false;
    atomic_store(&s_cancelled, false);
    vocab_cmd_t command = {.kind = CMD_CONTINUE};
    return xQueueSend(s_ctrl, &command, 0) == pdTRUE;
}

bool xz_vocab_grade(uint16_t item, uint8_t grade) {
    if (!s_task) return false;
    vocab_grade_cmd_t command = {.item = item, .grade = grade};
    return xQueueSend(s_grades, &command, 0) == pdTRUE;
}

bool xz_vocab_poll(xz_vocab_event_t *event) {
    if (!s_events || !event) return false;
    return xQueueReceive(s_events, event, 0) == pdTRUE;
}

void xz_vocab_cancel(void) {
    atomic_store(&s_cancelled, true);
    xz_vocab_event_t event;
    while (s_events && xQueueReceive(s_events, &event, 0) == pdTRUE)
        if (event.kind == XZ_VOCAB_EVENT_READY) free(event.items);
}
