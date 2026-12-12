// Application-layer Wi-Fi owner: connect saved networks at boot, keep the
// station up across the home/voice pages, retry with backoff when it fails.
// The voice worker only borrows a live link; exclusive modes suspend this task.
#include "app/app_net.h"
#include "xiaozhi.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdatomic.h>

static const char *TAG = "app_net";
// The first failure is worth one WARN; retries reuse the same bounded cadence.
static const uint32_t k_backoff_ms[] = {5000, 15000, 60000};
static atomic_bool s_enabled, s_cancel;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_call_lock; // guards one platform call at a time

static void net_delay(uint32_t ms) {
  while (ms && !atomic_load(&s_cancel)) {
    uint32_t step = ms > 100 ? 100 : ms;
    vTaskDelay(pdMS_TO_TICKS(step));
    ms -= step;
  }
}

static void net_task(void *arg) {
  (void)arg;
  unsigned attempt = 0;
  while (!atomic_load(&s_cancel)) {
    if (!xiaozhi_wifi_saved_network()) {
      // No credentials yet: stay silently offline and let the voice page run
      // the provisioning flow. Credentials saved meanwhile are picked up by a
      // later pass or by app_net_resume() after leaving that page.
      net_delay(60000);
      continue;
    }
    if (xiaozhi_wifi_online()) {
      attempt = 0;
      net_delay(1000);
      continue;
    }
    bool ok = false;
    xSemaphoreTake(s_call_lock, portMAX_DELAY);
    if (!atomic_load(&s_cancel)) ok = xiaozhi_wifi_connect_saved(&s_cancel);
    xSemaphoreGive(s_call_lock);
    if (ok) {
      attempt = 0;
      ESP_LOGI(TAG, "background wifi online rssi=%d", xiaozhi_wifi_rssi());
      continue;
    }
    if (atomic_load(&s_cancel)) break;
    if (!attempt) ESP_LOGW(TAG, "background wifi offline, retrying");
    net_delay(k_backoff_ms[attempt]);
    if (attempt < 2) ++attempt;
  }
  s_task = NULL;
  vTaskDelete(NULL);
}

void app_net_autostart(void) {
  if (!s_call_lock) s_call_lock = xSemaphoreCreateMutex();
  if (!s_call_lock) return;
  atomic_store(&s_enabled, true);
  app_net_resume();
}

void app_net_resume(void) {
  if (!atomic_load(&s_enabled) || !s_call_lock) return;
  // The boot path and the plays worker can race here; create one task only.
  xSemaphoreTake(s_call_lock, portMAX_DELAY);
  if (!s_task) {
    atomic_store(&s_cancel, false);
    if (xTaskCreate(net_task, "app_net", 8192, NULL, 3, &s_task) != pdPASS) {
      s_task = NULL;
      ESP_LOGW(TAG, "background wifi task not started");
    }
  }
  xSemaphoreGive(s_call_lock);
}

void app_net_suspend(void) {
  if (!atomic_load(&s_enabled)) return;
  atomic_store(&s_cancel, true);
  // Wait out an in-flight connect/reconnect (the platform call polls cancel),
  // so an exclusive owner such as the advertisement AP can take the radio.
  if (s_call_lock) {
    xSemaphoreTake(s_call_lock, portMAX_DELAY);
    xSemaphoreGive(s_call_lock);
  }
  for (unsigned wait = 0; wait < 100 && s_task; ++wait) vTaskDelay(pdMS_TO_TICKS(10));
}
