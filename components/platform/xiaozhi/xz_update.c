#include "xz_network.h"
#include "xz_codec_memory.h"
#include "xz_update_probe.h"
#include "xz_recovery.h"
#include "xz_vocab.h"
#include "xiaozhi.h"
#include "ota_request.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Only the Wi-Fi worker writes this state. The UI reads the bit, never a
// borrowed string or a network handle. Both values reset on boot.
static bool boot_check_done;
static atomic_bool newer_available;

bool xz_update_available(void) { return atomic_load(&newer_available); }

// The app task publishes the fuel-gauge reading; -1 means not known yet.
static atomic_int battery_percent = -1;
void xiaozhi_set_battery(int percent) {
    if (percent >= 0 && percent <= 100) atomic_store(&battery_percent, percent);
}

// The server also returns the (up to 2000-character) release notes, so the
// envelope can exceed a small control-response size.
enum { UPDATE_BODY_CAP = 8192 };
static int remaining_ms(int64_t deadline, int limit) {
    int64_t ms = (deadline - esp_timer_get_time()) / 1000;
    return ms <= 0 ? 0 : ms > limit ? limit : (int)ms;
}

// Owner service query. The service already decided whether a new build exists,
// so the device only reports the running version and reads the answer; it never
// orders version strings itself. The body is small and plain HTTP needs no
// certificate bundle or clock.
static xz_check_result_t update_query(const char *token, bool *available,
                                      char version[OTA_VERSION_BYTES],
                                      const atomic_bool *cancel, bool background) {
    *available = false;
    version[0] = '\0';
    char url[256];
    char *body = NULL;
    snprintf(url, sizeof url, "%s%s?token=%s&v=%s", OTA_API_BASE, OTA_API_UPDATE_PATH, token,
             esp_app_get_description()->version);
    int64_t deadline = esp_timer_get_time() + (background ? 8000000 : 20000000);
    esp_http_client_config_t cfg = {.url=url, .disable_auto_redirect=true, .is_async=background,
        .timeout_ms=background ? 150 : 8000, .buffer_size=2048};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return XZ_CHECK_CONNECT;
    xz_check_result_t result = XZ_CHECK_CONNECT;
    esp_err_t opened;
    do {
        if (atomic_load(cancel) || !remaining_ms(deadline, 1)) goto done;
        esp_http_client_set_timeout_ms(c, remaining_ms(deadline, background ? 150 : 8000));
        opened = esp_http_client_open(c, 0);
        if (background && opened == ESP_ERR_HTTP_EAGAIN) vTaskDelay(pdMS_TO_TICKS(20));
    } while (background && opened == ESP_ERR_HTTP_EAGAIN);
    if (opened != ESP_OK) goto done;
    int64_t length;
    do {
        if (atomic_load(cancel) || !remaining_ms(deadline, 1)) goto done;
        esp_http_client_set_timeout_ms(c, remaining_ms(deadline, background ? 150 : 8000));
        length = esp_http_client_fetch_headers(c);
    } while (background && length == -ESP_ERR_HTTP_EAGAIN);
    if (length < 0 || esp_http_client_get_status_code(c) != 200 || length > UPDATE_BODY_CAP - 1) {
        result = XZ_CHECK_HTTP;
        goto done;
    }
    body = malloc(UPDATE_BODY_CAP);
    if (!body) {
        result = XZ_CHECK_CONNECT;
        goto done;
    }
    unsigned used = 0;
    int64_t stall = esp_timer_get_time() + (background ? 2000000 : 8000000);
    while (used < UPDATE_BODY_CAP - 1) {
        if (atomic_load(cancel)) { result = XZ_CHECK_CANCEL; goto done; }
        if (esp_timer_get_time() > stall) goto done;
        int n = esp_http_client_read(c, body + used, (int)(UPDATE_BODY_CAP - 1 - used));
        if (n == -ESP_ERR_HTTP_EAGAIN) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        if (n < 0) goto done;
        if (!n) break;
        used += (unsigned)n;
        stall = esp_timer_get_time() + (background ? 2000000 : 8000000);
    }
    body[used] = '\0';
    if (length > 0 && used != (size_t)length) goto done;
    cJSON *root = cJSON_ParseWithOpts(body, NULL, true);
    if (!root) {
        result = XZ_CHECK_HTTP;
        goto done;
    }
    const cJSON *flag = cJSON_GetObjectItemCaseSensitive(root, "update_available");
    if (!cJSON_IsBool(flag)) {
        result = XZ_CHECK_HTTP;
    } else if (!cJSON_IsTrue(flag)) {
        result = XZ_CHECK_OK;
    } else {
        const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "version"));
        if (ota_version_text_valid(text)) {
            strcpy(version, text);
            *available = true;
            result = XZ_CHECK_OK;
        } else {
            result = XZ_CHECK_HTTP;
        }
    }
    cJSON_Delete(root);
done:
    free(body);
    esp_http_client_cleanup(c);
    return atomic_load(cancel) ? XZ_CHECK_CANCEL : result;
}

// Keep the installer that matches this build on the card, so the next update
// uses the single-download installer. Runs from online standby only; a key
// press cancels it and the copy is retried later.
static bool recovery_settled;
static unsigned recovery_failures;
static int64_t recovery_retry_at;
static void refresh_recovery_idle(atomic_bool *cancel) {
    if (recovery_settled || atomic_load(cancel) || esp_timer_get_time() < recovery_retry_at) return;
    if (!xz_recovery_needed()) { recovery_settled = true; return; }
    const unsigned caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    if (atomic_load(cancel) || heap_caps_get_free_size(caps) < 48 * 1024 ||
        heap_caps_get_largest_free_block(caps) < 12 * 1024 ||
        !xz_update_time_ready(cancel) || !xz_codec_memory_idle_loan_begin()) return;
    xz_check_result_t result = xz_recovery_install(cancel, true, NULL, NULL);
    if (!xz_codec_memory_loan_end()) xz_codec_memory_end();
    if (result == XZ_CHECK_OK) { recovery_settled = true; return; }
    if (result == XZ_CHECK_CANCEL) return;
    // Back off on network or site errors; stop after a few tries this boot.
    recovery_retry_at = esp_timer_get_time() + 10LL * 60 * 1000000;
    if (++recovery_failures >= 3) recovery_settled = true;
}

void xz_check_update_idle(atomic_bool *cancel) {
    if (atomic_load(cancel)) return;
    if (boot_check_done) { refresh_recovery_idle(cancel); return; }
    char token[XZ_VOCAB_TOKEN_BYTES];
    if (!xz_vocab_token(token)) { boot_check_done = true; return; }
    // The 24 KiB TLS/Opus arena is separate. Keep headroom for the HTTP
    // client, small cJSON allocations, display and Wi-Fi driver on this C3.
    const unsigned caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    if (heap_caps_get_free_size(caps) < 36 * 1024 ||
        heap_caps_get_largest_free_block(caps) < 12 * 1024 ||
        !xz_codec_memory_idle_loan_begin()) return;
    bool available = false;
    char version[OTA_VERSION_BYTES];
    xz_check_result_t result = update_query(token, &available, version, cancel, true);
    if (!xz_codec_memory_loan_end()) xz_codec_memory_end();
    if (result == XZ_CHECK_CANCEL || atomic_load(cancel)) return;
    boot_check_done = true;
    if (result == XZ_CHECK_OK) atomic_store(&newer_available, available);
}

void xz_check_update(bool *wifi_up, atomic_bool *cancel, xz_status_fn show) {
    const char *local = esp_app_get_description()->version;
    char token[XZ_VOCAB_TOKEN_BYTES], version[OTA_VERSION_BYTES], text[192];
    if (atomic_load(cancel)) return;
    // The application-layer manager may already own a live station; reuse it.
    if (!xz_wifi_online()) {
        xz_wifi_close();
        show(XZ_UPDATING, "正在连接已保存的 Wi-Fi");
        *wifi_up = xz_wifi_open(false, cancel, show, NULL, NULL);
        if (!*wifi_up) {
            xz_wifi_close(); // Release any partially initialized station before retry or Back.
            if (!atomic_load(cancel)) show(XZ_UPDATE_RESULT, "未连上已保存的 Wi-Fi\n可在菜单中重新配网");
            return;
        }
    }
    if (atomic_load(cancel)) return;
    xz_wifi_idle_power(false);
    // The update service authenticates with the same token as the vocabulary
    // page. Without one the card has no server identity, so do not arm.
    if (!xz_vocab_token(token)) {
        show(XZ_UPDATE_RESULT, "设备未注册\n请打开背单词页后重试");
        return;
    }
    show(XZ_UPDATING, "正在检查新版本");
    if (!xz_codec_memory_loan_begin()) {
        if (!atomic_load(cancel)) show(XZ_UPDATE_RESULT, "设备正忙\n请稍后重试");
        return;
    }
    bool available = false;
    xz_check_result_t check = update_query(token, &available, version, cancel, false);
    if (!xz_codec_memory_loan_end()) xz_codec_memory_end();
    if (atomic_load(cancel)) return;
    if (check != XZ_CHECK_OK) {
        const char *msg = "更新服务器返回无效数据";
        if (!xz_wifi_online()) msg = "Wi-Fi 已断开";
        else if (check == XZ_CHECK_CONNECT) msg = "更新服务器连接超时或中断";
        else if (check == XZ_CHECK_DNS) msg = "更新服务器域名未能解析";
        show(XZ_UPDATE_RESULT, msg);
        return;
    }
    if (!available) {
        snprintf(text, sizeof text, "暂无更新\n当前 %s", local);
        show(XZ_UPDATE_RESULT, text);
        return;
    }
    // Refuse to start when the download is likely to stall or the battery
    // could run out midway. The installer would recover, but slowly.
    int battery = atomic_load(&battery_percent);
    if (battery >= 0 && battery < 20) {
        snprintf(text, sizeof text, "发现 %s\n电量低于 20%%，请先充电", version);
        show(XZ_UPDATE_RESULT, text);
        return;
    }
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK && ap.rssi < -80) {
        snprintf(text, sizeof text, "发现 %s\nWi-Fi 信号弱，请靠近路由器", version);
        show(XZ_UPDATE_RESULT, text);
        return;
    }
    // The resident installer must match this build: only it knows the owner
    // token and plain-HTTP service. A mismatched slot needs the USB migration
    // package, which writes the recovery partition as a separate segment.
    if (xz_recovery_needed()) {
        snprintf(text, sizeof text, "发现 %s\n请通过 USB 安装配套更新程序", version);
        show(XZ_UPDATE_RESULT, text);
        return;
    }
    esp_err_t result = ota_arm(local, version, token, cancel);
    if (result != ESP_OK) {
        if (atomic_load(cancel)) return;
        snprintf(text, sizeof text, result == ESP_ERR_NOT_SUPPORTED ?
                 "发现 %s\n请通过 USB 安装配套更新程序" : "发现 %s\n未能启动安装，请重试", version);
        show(XZ_UPDATE_RESULT, text);
        return;
    }
    snprintf(text, sizeof text, "发现 %s\n正在进入安装，请保持开机", version);
    show(XZ_INSTALLING_UPDATE, text);
    vTaskDelay(pdMS_TO_TICKS(1200));
    esp_restart();
}
