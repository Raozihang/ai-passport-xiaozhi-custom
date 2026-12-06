#include "ota_http.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

// The owner update service is plain HTTP on port 8443: no certificate bundle,
// and a whole-image download over a weak link needs a much longer socket
// timeout than the TLS control requests.
static bool plain_http(const char *url) { return url && !strncmp(url, "http://", 7); }

esp_http_client_handle_t ota_http_open_sized(const char *url, int64_t *length, int buffer_size) {
    bool plain = plain_http(url);
    esp_http_client_config_t conf = {.url=url,
        .crt_bundle_attach = plain ? NULL : esp_crt_bundle_attach,
        .disable_auto_redirect=true, .timeout_ms = plain ? 60000 : 8000, .buffer_size=buffer_size};
    esp_http_client_handle_t c = esp_http_client_init(&conf);
    if (!c) return NULL;
    if (esp_http_client_open(c, 0) == ESP_OK) {
        *length = esp_http_client_fetch_headers(c);
        if (*length >= 0 && esp_http_client_get_status_code(c) == 200) return c;
    }
    esp_http_client_cleanup(c);
    return NULL;
}

esp_http_client_handle_t ota_http_open(const char *url, int64_t *length) {
    return ota_http_open_sized(url, length, 2048);
}

bool ota_http_exact(esp_http_client_handle_t c, void *data, size_t size, const atomic_bool *cancel) {
    size_t at = 0;
    // Plain-HTTP image transfers get the same 60 s allowance as the client.
    int64_t allowance = esp_http_client_get_transport_type(c) == HTTP_TRANSPORT_OVER_TCP
                        ? 60000000 : 15000000;
    int64_t deadline = esp_timer_get_time() + allowance;
    while (at < size && (!cancel || !atomic_load(cancel)) && esp_timer_get_time() < deadline) {
        int n = esp_http_client_read(c, (char *)data + at, size - at);
        if (n > 0) { at += n; continue; }
        if (n != -ESP_ERR_HTTP_EAGAIN) return false;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return at == size;
}
