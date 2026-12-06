// wifi_ads.h -- self-contained "WiFi 广告机" (own-AP captive portal) engine.
//
// The engine owns the radio while it runs: caller must fully stop XiaoZhi (the
// only other Wi-Fi owner) before wifi_ads_start() and may restart it only after
// wifi_ads_stop(). The radio is brought up as WIFI_MODE_AP with SSID AD0001,
// AD0002, ... rotated on a configurable interval; a UDP/53 hijack answers every
// A query with the AP address and a minimal socket HTTP server serves the ad
// editor at http://192.168.4.1/. Nothing here touches an existing STA profile:
// the saved Wi-Fi credentials stay in NVS untouched, so XiaoZhi reconnects
// normally the next time it starts.
//
// Pure helpers (store, interval parse, SSID, DNS reply, HTML, url decode) are
// compiled for the native host test with WIFI_ADS_HOST_TEST; everything else is
// device-only.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_ADS_MAX 6
#define WIFI_ADS_NAME_CAP 32
#define WIFI_ADS_DESC_CAP 128
#define WIFI_ADS_INTERVAL_MIN 5
#define WIFI_ADS_INTERVAL_MAX 600
#define WIFI_ADS_INTERVAL_DEFAULT 60
#define WIFI_ADS_SSID_CAP 16
#define WIFI_ADS_URL "http://192.168.4.1/"

typedef struct {
  char name[WIFI_ADS_NAME_CAP];
  char desc[WIFI_ADS_DESC_CAP];
} wifi_ads_entry_t;

typedef struct {
  wifi_ads_entry_t items[WIFI_ADS_MAX];
  unsigned count;
  unsigned interval_s;  // SSID/rotation period
  bool enabled;         // rotation running; AP stays up either way
} wifi_ads_store_t;

// Snapshot for the device screen. Lock-free copy from the engine.
typedef struct {
  bool ap_on;
  bool enabled;
  char ssid[WIFI_ADS_SSID_CAP];
  unsigned current;
  unsigned count;
  unsigned interval_s;
  wifi_ads_entry_t ad;
} wifi_ads_view_t;

// ---------------------------------------------------------------- pure logic
void wifi_ads_store_defaults(wifi_ads_store_t *store);
// Adds one ad. Rejects a full store. Text is truncated on a UTF-8 boundary.
bool wifi_ads_add(wifi_ads_store_t *store, const char *name, const char *desc);
bool wifi_ads_remove(wifi_ads_store_t *store, unsigned index);
void wifi_ads_clear(wifi_ads_store_t *store);
// "5".."600" -> value. Rejects junk, out-of-range and empty values.
bool wifi_ads_parse_interval(const char *text, unsigned *seconds);
unsigned wifi_ads_next(unsigned current, unsigned count);
unsigned wifi_ads_prev(unsigned current, unsigned count);
// "AD%04u", wrapping at 9999.
void wifi_ads_ssid(char ssid[WIFI_ADS_SSID_CAP], unsigned sequence);
// Answers any A/other query with `ip`; returns the reply length or 0 to drop.
// Sent with the query buffer itself: cap must cover 16 extra bytes.
size_t wifi_ads_dns_reply(uint8_t *packet, size_t length, size_t capacity,
                          const uint8_t ip[4]);
// Renders the portal page. Returns the byte count, or 0 when it does not fit.
size_t wifi_ads_html_build(char *out, size_t capacity,
                           const wifi_ads_store_t *store, const char *ssid,
                           unsigned current);
// application/x-www-form-urlencoded: '+' -> space, %XX -> byte. Always ends out.
bool wifi_ads_urldecode(char *out, size_t capacity, const char *text);
// Finds key in "a=1&b=2" (form or query) and decodes it.
bool wifi_ads_form_value(const char *body, const char *key, char *out,
                         size_t capacity);
// Drops trailing bytes so the string is valid UTF-8 again.
void wifi_ads_utf8_trim(char *text, size_t capacity);

// ------------------------------------------------------------------- engine
// Loads the persisted store (defaults when nothing was saved yet).
bool wifi_ads_load(wifi_ads_store_t *store);
// Takes over the radio. Only call with XiaoZhi fully stopped. Blocking (<1 s).
bool wifi_ads_start(void);
// Stops the portal, restores the radio/driver teardown and wakes the caller on
// the last rotation tick. Blocking (<2 s).
void wifi_ads_stop(void);
bool wifi_ads_running(void);
void wifi_ads_view(wifi_ads_view_t *view);
// Persist + apply. Safe from the worker task only.
bool wifi_ads_set_enabled(bool enabled);
bool wifi_ads_set_interval(unsigned seconds);
// Manual ad step from the device keys (+1 next, -1 previous); also moves the
// beacon SSID so the phone sees the new slot immediately.
void wifi_ads_step(int direction);
