// Native unit tests for the WiFi advertisement engine's device-independent
// logic: store editing, interval parsing, SSID numbering, DNS hijack replies,
// portal HTML and form decoding. The device half of wifi_ads.c is excluded by
// WIFI_ADS_HOST_TEST, so this links without ESP-IDF.
#include "platform/wifi_ads.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_store(void) {
  wifi_ads_store_t store;
  wifi_ads_store_defaults(&store);
  assert(store.count == 0);
  assert(store.interval_s == WIFI_ADS_INTERVAL_DEFAULT);
  assert(store.enabled);
  assert(!wifi_ads_add(&store, "", "x"));        // empty name
  assert(!wifi_ads_add(&store, NULL, "x"));
  assert(wifi_ads_add(&store, "ad-1", "first"));
  assert(wifi_ads_add(&store, "ad-2", "second"));
  assert(store.count == 2);
  assert(!strcmp(store.items[0].name, "ad-1"));
  for (unsigned i = store.count; i < WIFI_ADS_MAX; ++i)
    assert(wifi_ads_add(&store, "filler", "body"));
  assert(store.count == WIFI_ADS_MAX);
  assert(!wifi_ads_add(&store, "overflow", "x"));  // store is full
  assert(!wifi_ads_remove(&store, WIFI_ADS_MAX));
  assert(wifi_ads_remove(&store, 1));
  assert(store.count == WIFI_ADS_MAX - 1);
  assert(!strcmp(store.items[1].name, "filler"));
  wifi_ads_clear(&store);
  assert(store.count == 0);
  assert(!strcmp(store.items[0].name, ""));
}

static void test_truncation(void) {
  wifi_ads_store_t store;
  wifi_ads_store_defaults(&store);
  char name[80];
  memset(name, 'n', sizeof name - 1);
  name[sizeof name - 1] = 0;
  // A 3-byte UTF-8 glyph cut by the 128-byte description cap must be dropped
  // whole, never left as a partial sequence.
  char desc[200];
  size_t used = 0;
  while (used + 3 <= sizeof desc - 1) {
    memcpy(desc + used, "\xE5\xB9\xBF", 3);
    used += 3;
  }
  desc[used] = 0;
  assert(wifi_ads_add(&store, name, desc));
  assert(strlen(store.items[0].name) == WIFI_ADS_NAME_CAP - 1);
  assert(strlen(store.items[0].desc) <= WIFI_ADS_DESC_CAP - 1);
  // Validate the trimmed description is still well-formed UTF-8.
  const unsigned char *p = (const unsigned char *)store.items[0].desc;
  size_t size = strlen((const char *)p);
  for (size_t i = 0; i < size;) {
    unsigned char lead = p[i];
    size_t width = lead < 0x80 ? 1 : (lead & 0xE0) == 0xC0 ? 2 : (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xF8) == 0xF0 ? 4 : 0;
    assert(width && i + width <= size);
    i += width;
  }
}

static void test_interval(void) {
  unsigned seconds = 0;
  assert(wifi_ads_parse_interval("5", &seconds) && seconds == 5);
  assert(wifi_ads_parse_interval("30", &seconds) && seconds == 30);
  assert(wifi_ads_parse_interval("600", &seconds) && seconds == 600);
  assert(wifi_ads_parse_interval(" 45 ", &seconds) && seconds == 45);
  assert(!wifi_ads_parse_interval("4", &seconds));
  assert(!wifi_ads_parse_interval("0", &seconds));
  assert(!wifi_ads_parse_interval("601", &seconds));
  assert(!wifi_ads_parse_interval("abc", &seconds));
  assert(!wifi_ads_parse_interval("", &seconds));
  assert(!wifi_ads_parse_interval(NULL, &seconds));
}

static void test_rotation(void) {
  assert(wifi_ads_next(0, 3) == 1);
  assert(wifi_ads_next(2, 3) == 0);
  assert(wifi_ads_prev(0, 3) == 2);
  assert(wifi_ads_prev(1, 3) == 0);
  assert(wifi_ads_next(0, 0) == 0);
  char ssid[WIFI_ADS_SSID_CAP];
  wifi_ads_ssid(ssid, 1);
  assert(!strcmp(ssid, "AD0001"));
  wifi_ads_ssid(ssid, 42);
  assert(!strcmp(ssid, "AD0042"));
  wifi_ads_ssid(ssid, 10000);
  assert(!strcmp(ssid, "AD0000"));
}

static void test_dns(void) {
  // Minimal query for example.com A.
  static const unsigned char query[] = {
      0x12, 0x34, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x07, 'e',  'x',  'a',  'm',  'p',  'l',  'e',  0x03, 'c',  'o',  'm',
      0x00, 0x00, 0x01, 0x00, 0x01};
  static const uint8_t ip[4] = {192, 168, 4, 1};
  unsigned char packet[512];
  memcpy(packet, query, sizeof query);
  size_t reply = wifi_ads_dns_reply(packet, sizeof query, sizeof packet, ip);
  assert(reply == sizeof query + 16);  // header + question + one A answer
  assert(packet[2] & 0x80);               // response
  assert((packet[6] << 8 | packet[7]) == 1);
  assert(!memcmp(packet + reply - 4, ip, 4));
  assert(packet[12] == 0x07);  // question preserved
  // A response packet must never be answered again.
  packet[2] = (unsigned char)(query[2] | 0x80);
  assert(wifi_ads_dns_reply(packet, sizeof query, sizeof packet, ip) == 0);
  // Truncated question is dropped instead of reading out of bounds.
  memcpy(packet, query, sizeof query);
  assert(wifi_ads_dns_reply(packet, 14, sizeof packet, ip) == 0);
  assert(wifi_ads_dns_reply(packet, 20, 20, ip) == 0);
}

static void test_form(void) {
  char out[64];
  assert(wifi_ads_urldecode(out, sizeof out, "a+b%21c"));
  assert(!strcmp(out, "a b!c"));
  assert(wifi_ads_urldecode(out, sizeof out, "%E5%B9%BF"));
  assert(!strcmp(out, "\xE5\xB9\xBF"));
  assert(wifi_ads_form_value("name=Hi+there&desc=%E5%B9%BF", "name", out, sizeof out));
  assert(!strcmp(out, "Hi there"));
  assert(wifi_ads_form_value("name=Hi+there&desc=%E5%B9%BF", "desc", out, sizeof out));
  assert(!strcmp(out, "\xE5\xB9\xBF"));
  assert(!wifi_ads_form_value("name=Hi", "desc", out, sizeof out));
  assert(!wifi_ads_form_value("", "name", out, sizeof out));
}

static void test_html(void) {
  wifi_ads_store_t store;
  wifi_ads_store_defaults(&store);
  assert(wifi_ads_add(&store, "first <b>&", "line one & <two>"));
  assert(wifi_ads_add(&store, "second", "body"));
  static char page[8192];
  size_t length = wifi_ads_html_build(page, sizeof page, &store, "AD0007", 1);
  assert(length > 200 && length < sizeof page);
  assert(strlen(page) == length);
  assert(strstr(page, "AD0007"));
  assert(strstr(page, "first &lt;b&gt;&amp;"));  // no raw user HTML
  assert(strstr(page, "line one &amp; &lt;two&gt;"));
  assert(!strstr(page, "first <b>"));
  assert(strstr(page, "/remove?i=0"));
  assert(strstr(page, "/remove?i=1"));
  assert(strstr(page, "action=/add"));
  assert(strstr(page, "action=/interval"));
  assert(strstr(page, "/stop"));  // running store advertises the pause link
  store.enabled = false;
  length = wifi_ads_html_build(page, sizeof page, &store, "AD0007", 1);
  assert(length > 200);
  assert(strstr(page, "/start"));  // paused store advertises the resume link
  assert(strstr(page, WIFI_ADS_URL));
  assert(strstr(page, "TEST ONLY") || strstr(page, "自有"));
  assert(strstr(page, "30"));  // default interval rendered
  // An empty store still renders a usable page.
  wifi_ads_clear(&store);
  length = wifi_ads_html_build(page, sizeof page, &store, "AD0001", 0);
  assert(length > 100);
  assert(strstr(page, "还没有广告"));
  // Too small a buffer is rejected instead of returning a chopped page.
  char small[96];
  assert(wifi_ads_html_build(small, sizeof small, &store, "AD0001", 0) == 0);
}

int main(void) {
  test_store();
  test_truncation();
  test_interval();
  test_rotation();
  test_dns();
  test_form();
  test_html();
  printf("wifi_ads logic tests passed\n");
  return 0;
}
