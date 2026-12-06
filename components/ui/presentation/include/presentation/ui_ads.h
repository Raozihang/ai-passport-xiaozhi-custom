// ui_ads.h -- "WiFi 热点" (own-AP captive portal) screens on the companion
// soft skin: one status page with the beacon SSID, the current ad and the
// portal URL, plus one interval page. No blocking confirmation: entering the
// mode starts the AP directly and a single hint line carries the safety note.
#pragma once
#include <stdbool.h>
#include "presentation/ui_play_key.h"

typedef struct {
  bool ap_on, enabled;
  char ssid[16];
  unsigned current, count, interval_s;
  char name[32];
  char desc[128];
} ui_ads_view_t;

typedef enum {
  UI_ADS_NONE = 0,
  UI_ADS_NEXT,      // show the next ad immediately (also rotates the SSID)
  UI_ADS_PREV,      // previous ad
  UI_ADS_TOGGLE,    // start/stop the rotation
  UI_ADS_INTERVAL,  // interval changed on the settings page
  UI_ADS_EXIT,      // leave the mode (AP is torn down by the worker)
} ui_ads_action_t;

// All calls require the LVGL lock. Builds both pages and shows the status page.
bool ui_ads_open(void);
void ui_ads_show(void);
bool ui_ads_is_active(void);
ui_ads_action_t ui_ads_key(ui_play_key_t key);
// Worker-driven refresh (~2 Hz). Keeps the page in sync with the portal engine.
void ui_ads_set_view(const ui_ads_view_t *view);
// Native-test diagnostics.
unsigned ui_ads_object_count(void);
unsigned ui_ads_page(void);  // 0 status, 1 settings
bool ui_ads_enabled(void);
unsigned ui_ads_interval(void);
void ui_ads_close(void);
