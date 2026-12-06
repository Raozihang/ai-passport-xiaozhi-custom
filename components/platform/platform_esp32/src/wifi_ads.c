// wifi_ads.c -- own-AP captive portal for the "WiFi 广告机" test mode.
//
// Structure: pure text/DNS/HTML helpers first (native-testable with
// WIFI_ADS_HOST_TEST), then the device engine (AP + UDP/53 + socket HTTP).
// No esp_http_server here on purpose: the portal is three tiny routes and a
// hand-rolled server keeps the flash increment small.
#include "platform/wifi_ads.h"
#include <stdio.h>
#include <string.h>

// ------------------------------------------------------------- text helpers
static void copy_text(char *dst, size_t capacity, const char *src) {
  if (!dst || !capacity) return;
  size_t i = 0;
  if (src)
    for (; i + 1 < capacity && src[i]; ++i) dst[i] = src[i];
  dst[i] = 0;
}

static void append_text(char *out, size_t capacity, size_t *used, const char *text) {
  size_t i = 0;
  while (text && text[i] && *used + 1 < capacity) out[(*used)++] = text[i++];
  out[*used] = 0;
}

static void append_uint(char *out, size_t capacity, size_t *used, unsigned value) {
  char digits[12];
  snprintf(digits, sizeof digits, "%u", value);
  append_text(out, capacity, used, digits);
}

// Small unsigned parser for query indices (0..max), digits only.
static bool parse_index(const char *text, unsigned max, unsigned *out) {
  if (!text || !*text) return false;
  unsigned value = 0;
  for (; *text; ++text) {
    if (*text < '0' || *text > '9') return false;
    value = value * 10 + (unsigned)(*text - '0');
    if (value > max) return false;
  }
  if (out) *out = value;
  return true;
}

static int hex_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// --------------------------------------------------------------- pure logic
void wifi_ads_store_defaults(wifi_ads_store_t *store) {
  if (!store) return;
  memset(store, 0, sizeof *store);
  store->interval_s = WIFI_ADS_INTERVAL_DEFAULT;
  store->enabled = true;
}

void wifi_ads_utf8_trim(char *text, size_t capacity) {
  if (!text || !capacity) return;
  size_t length = 0;
  while (length < capacity && text[length]) ++length;
  size_t i = 0, valid = 0, cut = length;
  while (i < length) {
    unsigned char lead = (unsigned char)text[i];
    size_t width = lead < 0x80 ? 1
        : (lead & 0xE0) == 0xC0 ? 2
        : (lead & 0xF0) == 0xE0 ? 3
        : (lead & 0xF8) == 0xF0 ? 4 : 0;
    if (!width || i + width > length) { cut = i; break; }
    bool ok = true;
    for (size_t k = i + 1; k < i + width; ++k)
      if (((unsigned char)text[k] & 0xC0) != 0x80) ok = false;
    if (!ok) { cut = i; break; }
    i += width;
    valid = i;
  }
  if (cut < length || valid < length) text[cut < length ? cut : valid] = 0;
}

bool wifi_ads_add(wifi_ads_store_t *store, const char *name, const char *desc) {
  if (!store || store->count >= WIFI_ADS_MAX || !name || !name[0]) return false;
  wifi_ads_entry_t *entry = &store->items[store->count];
  memset(entry, 0, sizeof *entry);
  copy_text(entry->name, sizeof entry->name, name);
  copy_text(entry->desc, sizeof entry->desc, desc ? desc : "");
  wifi_ads_utf8_trim(entry->name, sizeof entry->name);
  wifi_ads_utf8_trim(entry->desc, sizeof entry->desc);
  store->count++;
  return true;
}

bool wifi_ads_remove(wifi_ads_store_t *store, unsigned index) {
  if (!store || index >= store->count) return false;
  for (unsigned i = index; i + 1 < store->count; ++i) store->items[i] = store->items[i + 1];
  memset(&store->items[store->count - 1], 0, sizeof store->items[0]);
  store->count--;
  return true;
}

void wifi_ads_clear(wifi_ads_store_t *store) {
  if (store) memset(store->items, 0, sizeof store->items), store->count = 0;
}

bool wifi_ads_parse_interval(const char *text, unsigned *seconds) {
  if (!text) return false;
  while (*text == ' ') ++text;
  unsigned value = 0;
  bool digit = false;
  while (*text >= '0' && *text <= '9') {
    value = value * 10 + (unsigned)(*text - '0');
    if (value > 100000) return false;
    digit = true;
    ++text;
  }
  while (*text == ' ') ++text;
  if (*text || !digit) return false;
  if (value < WIFI_ADS_INTERVAL_MIN || value > WIFI_ADS_INTERVAL_MAX) return false;
  if (seconds) *seconds = value;
  return true;
}

unsigned wifi_ads_next(unsigned current, unsigned count) {
  return count ? (current + 1) % count : 0;
}

unsigned wifi_ads_prev(unsigned current, unsigned count) {
  return count ? (current + count - 1) % count : 0;
}

void wifi_ads_ssid(char ssid[WIFI_ADS_SSID_CAP], unsigned sequence) {
  if (!ssid) return;
  snprintf(ssid, WIFI_ADS_SSID_CAP, "AD%04u", sequence % 10000u);
}

size_t wifi_ads_dns_reply(uint8_t *packet, size_t length, size_t capacity,
                          const uint8_t ip[4]) {
  if (!packet || !ip || length < 12 || capacity < 12 + 4 + 16) return 0;
  if (packet[2] & 0x80) return 0;  // a response, never answer it again
  size_t offset = 12;
  while (offset < length) {
    uint8_t label = packet[offset];
    if (label == 0) { offset++; break; }
    if ((label & 0xC0) == 0xC0) { offset += 2; break; }  // compression pointer
    offset += 1u + label;
  }
  if (offset + 4 > length) return 0;  // no complete question section
  size_t end = offset + 4;
  if (end + 16 > capacity) return 0;
  static const uint8_t answer[12] = {0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01,
                                     0x00, 0x00, 0x00, 0x3C, 0x00, 0x04};
  memcpy(packet + end, answer, sizeof answer);
  memcpy(packet + end + sizeof answer, ip, 4);
  packet[2] = (uint8_t)(packet[2] | 0x84);  // QR=1 AA=1, keep RD
  packet[3] &= 0x0F;                        // no RA: any name resolves here
  packet[6] = 0; packet[7] = 1;             // ANCOUNT = 1
  packet[8] = packet[9] = packet[10] = packet[11] = 0;
  return end + 16;
}

bool wifi_ads_urldecode(char *out, size_t capacity, const char *text) {
  if (!out || !capacity) return false;
  size_t used = 0;
  out[0] = 0;
  while (text && *text && used + 1 < capacity) {
    char c = *text++;
    if (c == '+') { out[used++] = ' '; continue; }
    if (c == '%' && text[0] && text[1]) {
      int high = hex_value(text[0]), low = hex_value(text[1]);
      if (high < 0 || low < 0) return false;
      out[used++] = (char)((high << 4) | low);
      text += 2;
      continue;
    }
    out[used++] = c;
  }
  out[used] = 0;
  wifi_ads_utf8_trim(out, capacity);
  return true;
}

bool wifi_ads_form_value(const char *body, const char *key, char *out,
                         size_t capacity) {
  if (out && capacity) out[0] = 0;
  if (!body || !key || !out || !capacity) return false;
  size_t key_length = strlen(key);
  while (*body) {
    const char *amp = strchr(body, '&');
    size_t field = amp ? (size_t)(amp - body) : strlen(body);
    const char *equal = memchr(body, '=', field);
    if (equal && (size_t)(equal - body) == key_length &&
        !memcmp(body, key, key_length)) {
      size_t value = field - key_length - (equal ? 1u : 0u);
      char raw[WIFI_ADS_DESC_CAP + 1];
      if (value > sizeof raw - 1) value = sizeof raw - 1;
      memcpy(raw, equal + 1, value);
      raw[value] = 0;
      return wifi_ads_urldecode(out, capacity, raw);
    }
    if (!amp) break;
    body = amp + 1;
  }
  return false;
}

// -------------------------------------------------------------------- HTML
typedef struct {
  char *out;
  size_t capacity, used;
} html_writer_t;

static void html_put(html_writer_t *writer, const char *text) {
  append_text(writer->out, writer->capacity, &writer->used, text);
}

static void html_escape(html_writer_t *writer, const char *text) {
  for (const char *p = text; p && *p; ++p) {
    switch (*p) {
    case '&': html_put(writer, "&amp;"); break;
    case '<': html_put(writer, "&lt;"); break;
    case '>': html_put(writer, "&gt;"); break;
    case '"': html_put(writer, "&quot;"); break;
    case '\'': html_put(writer, "&#39;"); break;
    default: {
      char one[2] = {*p, 0};
      html_put(writer, one);
    }
    }
  }
}

static void html_uint(html_writer_t *writer, unsigned value) {
  append_uint(writer->out, writer->capacity, &writer->used, value);
}

// Light "soft skin" card page: mirrors the device palette, one column, 16 px
// margins and 44 px touch targets so it stays usable on a phone.
static const char PAGE_HEAD[] =
    "<!doctype html><html lang=zh><meta charset=utf-8>"
    "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
    "<title>WiFi 热点</title><style>"
    ":root{--ink:#4b4a66;--muted:#6e6c8a;--card:#fffbf5;--line:#f6d7e3;"
    "--pink:#e88aa2;--mint:#7fc4a6;--bg1:#fff6ea;--bg2:#f9e3ec}"
    "*{box-sizing:border-box}body{margin:0;min-height:100vh;color:var(--ink);"
    "background:linear-gradient(180deg,var(--bg1),var(--bg2));"
    "font:15px/1.5 -apple-system,'PingFang SC','Microsoft YaHei',sans-serif;"
    "padding:16px 14px 36px}h1{font-size:21px;margin:0 0 2px}"
    ".sub{color:var(--muted);font-size:13px;margin:0 0 14px}"
    ".card{background:var(--card);border:1px solid var(--line);border-radius:16px;"
    "padding:14px;margin:0 0 12px;box-shadow:0 2px 10px rgba(75,74,102,.08)}"
    ".ssid{font:600 19px/1.3 ui-monospace,Menlo,Consolas,monospace;color:var(--mint);"
    "letter-spacing:.5px}.tag{display:inline-block;font-size:12px;padding:3px 9px;"
    "border-radius:9px;margin-left:6px}.on{background:#e4f6ec;color:#3f8f6b}"
    ".off{background:#fde7ed;color:#b05a72}"
    ".row{display:flex;gap:10px}.row>*{flex:1;min-width:0}"
    ".ad{border:1px dashed var(--line);border-radius:12px;padding:11px 12px;margin-top:10px}"
    ".ad.cur{border:1px solid var(--pink);background:#fff4f7}"
    ".n{font-size:12px;color:var(--muted)}.name{font-size:16px;font-weight:600;margin:2px 0}"
    ".desc{font-size:13px;color:var(--muted);white-space:pre-wrap;word-break:break-word}"
    ".hint{font-size:12px;color:var(--muted);margin:10px 0 0}"
    "input,button{width:100%;font:inherit;border-radius:12px;padding:11px 12px}"
    "input{border:1px solid var(--line);background:#fff;color:var(--ink);margin:0 0 8px}"
    "button{border:0;color:#fff;font-weight:600;padding:12px}"
    ".btn-pink{background:var(--pink)}.btn-mint{background:var(--mint)}"
    ".btn-soft{background:#fff;color:var(--ink);border:1px solid var(--line)}"
    "a.act{display:inline-block;padding:9px 12px;border-radius:12px;background:#fff;"
    "border:1px solid var(--line);color:var(--ink);text-decoration:none;font-size:13px;"
    "margin:4px 6px 0 0}.del{float:right;color:var(--pink);text-decoration:none;"
    "font-size:13px;padding:2px 6px}"
    "</style><body><h1>WiFi 热点</h1>"
    "<p class=sub>仅限自有 / 许可场地测试 · 本热点为开放网络，请勿在公共场所长时间开启</p>"
    "<div class=card><span class=ssid>";
static const char PAGE_SSID_END[] = "</span>";
static const char PAGE_STATE_ON[] = "<span class='tag on'>轮换中</span>";
static const char PAGE_STATE_OFF[] = "<span class='tag off'>已暂停</span>";
static const char PAGE_AFTER_STATE[] =
    "<p class=hint>手机连接该热点后会自动打开本页；也可直接访问 "
    "<b>" WIFI_ADS_URL "</b></p></div>";

static void html_page_body(html_writer_t *writer, const wifi_ads_store_t *store,
                           const char *ssid, unsigned current) {
  html_put(writer, PAGE_HEAD);
  html_escape(writer, ssid);
  html_put(writer, PAGE_SSID_END);
  html_put(writer, store->enabled ? PAGE_STATE_ON : PAGE_STATE_OFF);
  html_put(writer, PAGE_AFTER_STATE);

  html_put(writer, "<div class=card><div class=n>当前展示</div>");
  if (store->count) {
    const wifi_ads_entry_t *ad = &store->items[current < store->count ? current : 0];
    html_put(writer, "<div class=name>");
    html_escape(writer, ad->name);
    html_put(writer, "</div><div class=desc>");
    html_escape(writer, ad->desc);
    html_put(writer, "</div>");
  } else {
    html_put(writer, "<div class=name>还没有广告</div>"
                     "<div class=desc>在下方添加第一条，手机连接后即可轮换展示。</div>");
  }
  html_put(writer, "</div>");

  html_put(writer, "<div class=card><div class=n>广告列表（最多 6 条，当前 ");
  html_uint(writer, store->count);
  html_put(writer, " 条）</div>");
  for (unsigned i = 0; i < store->count; ++i) {
    html_put(writer, i == current ? "<div class='ad cur'>" : "<div class=ad>");
    html_put(writer, "<a class=del href='/remove?i=");
    html_uint(writer, i);
    html_put(writer, "'>删除</a><div class=n>第 ");
    html_uint(writer, i + 1);
    html_put(writer, " 条</div><div class=name>");
    html_escape(writer, store->items[i].name);
    html_put(writer, "</div><div class=desc>");
    html_escape(writer, store->items[i].desc);
    html_put(writer, "</div></div>");
  }
  html_put(writer, "</div>");

  html_put(writer, "<div class=card><div class=n>添加广告</div>"
                   "<form method=post action=/add>"
                   "<input name=name maxlength=31 placeholder='名称（必填，最多 31 字）' required>"
                   "<input name=desc maxlength=127 placeholder='介绍（可选，最多 127 字）'>"
                   "<button class=btn-pink>添加</button></form></div>");

  html_put(writer, "<div class=card><div class=n>轮换间隔</div>"
                   "<form method=get action=/interval class=row>"
                   "<input name=v type=number min=");
  char bounds[40];
  snprintf(bounds, sizeof bounds, "%d max=%d value=%u", WIFI_ADS_INTERVAL_MIN,
           WIFI_ADS_INTERVAL_MAX, store->interval_s);
  html_put(writer, bounds);
  html_put(writer, "><button class=btn-mint>保存</button></form>"
                   "<p class=hint>到点后依次切换广告，并同步更换热点名 "
                   "AD0001 → AD0002 …</p></div>");

  html_put(writer, "<div class=card><div class=n>启停</div><div class=row>");
  html_put(writer, store->enabled ? "<a class=act href=/stop>暂停轮换</a>"
                                  : "<a class=act href=/start>开始轮换</a>");
  html_put(writer, "<a class=act href=/clear onclick=\"return confirm('清空全部广告？')\">"
                   "清空列表</a></div>"
                   "<p class=hint>暂停只停止轮换，热点仍保持开启；退出广告机后热点关闭。"
                   "本固件只开启本机热点，不连接、不干扰任何他人网络。</p></div>");
  html_put(writer, "</body></html>");
}

size_t wifi_ads_html_build(char *out, size_t capacity,
                           const wifi_ads_store_t *store, const char *ssid,
                           unsigned current) {
  if (!out || !capacity || !store) return 0;
  html_writer_t writer = {.out = out, .capacity = capacity, .used = 0};
  out[0] = 0;
  html_page_body(&writer, store, ssid ? ssid : "", current);
  // reserve room for the NUL: append_text already keeps one byte, but a page
  // that exactly filled the buffer without terminating must be rejected.
  if (writer.used + 1 >= capacity) { out[0] = 0; return 0; }
  return writer.used;
}

// ---------------------------------------------------------------- device
#ifndef WIFI_ADS_HOST_TEST

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include <stdatomic.h>

static const char *TAG = "wifi_ads";
#define ADS_NS "wifi_ads"
#define ADS_KEY "store"

static wifi_ads_store_t g_store;
static portMUX_TYPE g_lock = portMUX_INITIALIZER_UNLOCKED;
static esp_netif_t *g_ap;
static bool g_wifi_inited;
static int g_listen = -1, g_dns = -1;
static TaskHandle_t g_task;
static atomic_bool g_quit, g_done;
static bool g_running;
static char g_ssid[WIFI_ADS_SSID_CAP];
static unsigned g_sequence, g_current;
static uint8_t g_ip[4];
static char g_request[2048];
static char g_html[4608];
static char g_reply[512];

static bool store_save(const wifi_ads_store_t *store) {
  nvs_handle_t handle;
  if (nvs_open(ADS_NS, NVS_READWRITE, &handle) != ESP_OK) return false;
  esp_err_t error = nvs_set_blob(handle, ADS_KEY, store, sizeof *store);
  if (error == ESP_OK) error = nvs_commit(handle);
  nvs_close(handle);
  return error == ESP_OK;
}

bool wifi_ads_load(wifi_ads_store_t *store) {
  if (!store) return false;
  wifi_ads_store_defaults(store);
  nvs_handle_t handle;
  if (nvs_open(ADS_NS, NVS_READONLY, &handle) != ESP_OK) return false;
  wifi_ads_store_t saved;
  size_t size = sizeof saved;
  esp_err_t error = nvs_get_blob(handle, ADS_KEY, &saved, &size);
  nvs_close(handle);
  if (error != ESP_OK || size != sizeof saved) return false;
  if (saved.count > WIFI_ADS_MAX) return false;
  if (saved.interval_s < WIFI_ADS_INTERVAL_MIN ||
      saved.interval_s > WIFI_ADS_INTERVAL_MAX) return false;
  for (unsigned i = 0; i < WIFI_ADS_MAX; ++i) {
    saved.items[i].name[WIFI_ADS_NAME_CAP - 1] = 0;
    saved.items[i].desc[WIFI_ADS_DESC_CAP - 1] = 0;
  }
  *store = saved;
  return true;
}

void wifi_ads_view(wifi_ads_view_t *view) {
  if (!view) return;
  memset(view, 0, sizeof *view);
  taskENTER_CRITICAL(&g_lock);
  view->enabled = g_store.enabled;
  view->count = g_store.count;
  view->interval_s = g_store.interval_s;
  view->current = g_current;
  copy_text(view->ssid, sizeof view->ssid, g_ssid);
  if (g_current < g_store.count) view->ad = g_store.items[g_current];
  taskEXIT_CRITICAL(&g_lock);
  view->ap_on = g_running;
}

bool wifi_ads_set_enabled(bool enabled) {
  wifi_ads_store_t copy;
  taskENTER_CRITICAL(&g_lock);
  g_store.enabled = enabled;
  copy = g_store;
  taskEXIT_CRITICAL(&g_lock);
  return store_save(&copy);
}

bool wifi_ads_set_interval(unsigned seconds) {
  if (seconds < WIFI_ADS_INTERVAL_MIN || seconds > WIFI_ADS_INTERVAL_MAX) return false;
  wifi_ads_store_t copy;
  taskENTER_CRITICAL(&g_lock);
  g_store.interval_s = seconds;
  copy = g_store;
  taskEXIT_CRITICAL(&g_lock);
  return store_save(&copy);
}

static bool store_add(const char *name, const char *desc) {
  wifi_ads_store_t copy;
  bool added;
  taskENTER_CRITICAL(&g_lock);
  added = wifi_ads_add(&g_store, name, desc);
  copy = g_store;
  taskEXIT_CRITICAL(&g_lock);
  if (added) store_save(&copy);
  return added;
}

static bool store_remove(unsigned index) {
  wifi_ads_store_t copy;
  bool removed;
  taskENTER_CRITICAL(&g_lock);
  removed = wifi_ads_remove(&g_store, index);
  copy = g_store;
  taskEXIT_CRITICAL(&g_lock);
  if (removed) store_save(&copy);
  return removed;
}

static bool store_clear(void) {
  wifi_ads_store_t copy;
  taskENTER_CRITICAL(&g_lock);
  wifi_ads_clear(&g_store);
  copy = g_store;
  taskEXIT_CRITICAL(&g_lock);
  return store_save(&copy);
}

static void send_all(int fd, const char *data, size_t length) {
  size_t sent = 0;
  while (sent < length) {
    int written = send(fd, data + sent, length - sent, 0);
    if (written <= 0) break;
    sent += (size_t)written;
  }
}

static void respond_redirect(int fd) {
  static const char head[] =
      "HTTP/1.1 303 See Other\r\nLocation: /\r\nContent-Length: 0\r\n"
      "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
  send_all(fd, head, sizeof head - 1);
}

static void respond_error(int fd) {
  static const char head[] =
      "HTTP/1.1 500 Internal Server Error\r\nContent-Type: text/plain\r\n"
      "Content-Length: 4\r\nConnection: close\r\n\r\nERR\n";
  send_all(fd, head, sizeof head - 1);
}

static void respond_page(int fd) {
  wifi_ads_store_t snapshot;
  char ssid[WIFI_ADS_SSID_CAP];
  unsigned current;
  taskENTER_CRITICAL(&g_lock);
  snapshot = g_store;
  current = g_current;
  copy_text(ssid, sizeof ssid, g_ssid);
  taskEXIT_CRITICAL(&g_lock);
  size_t length = wifi_ads_html_build(g_html, sizeof g_html, &snapshot, ssid, current);
  if (!length) { respond_error(fd); return; }
  int head = snprintf(g_reply, sizeof g_reply,
                      "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                      "Content-Length: %u\r\nCache-Control: no-store\r\n"
                      "Connection: close\r\n\r\n", (unsigned)length);
  if (head <= 0) { respond_error(fd); return; }
  send_all(fd, g_reply, (size_t)head);
  send_all(fd, g_html, length);
}

// Reads one request (headers + form body) and returns its byte count, or <= 0.
static int read_request(int fd, size_t *body_at, size_t *body_length) {
  struct timeval timeout = {.tv_sec = 2, .tv_usec = 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
  size_t used = 0;
  *body_at = *body_length = 0;
  for (;;) {
    int got = recv(fd, g_request + used, sizeof g_request - 1 - used, 0);
    if (got <= 0) break;
    used += (size_t)got;
    g_request[used] = 0;
    char *end = strstr(g_request, "\r\n\r\n");
    if (!end) continue;
    *body_at = (size_t)(end + 4 - g_request);
    size_t length = 0;
    for (char *line = g_request; line < end; ++line) {
      if (line != g_request && line[-1] != '\n') continue;
      static const char key[] = "content-length:";
      size_t i = 0;
      while (key[i] && line[i] &&
             (line[i] | 0x20) == (char)(key[i] | 0x20)) ++i;
      if (!key[i]) {
        const char *value = line + i;
        while (*value == ' ') ++value;
        length = 0;
        while (*value >= '0' && *value <= '9' && value < g_request + used)
          length = length * 10 + (size_t)(*value++ - '0');
        break;
      }
    }
    if (length > sizeof g_request - 1 - *body_at) length = sizeof g_request - 1 - *body_at;
    while (used - *body_at < length) {
      int more = recv(fd, g_request + used, sizeof g_request - 1 - used, 0);
      if (more <= 0) break;
      used += (size_t)more;
      g_request[used] = 0;
    }
    *body_length = used - *body_at;
    break;
  }
  return (int)used;
}

static void handle_client(int fd) {
  size_t body_at = 0, body_length = 0;
  if (read_request(fd, &body_at, &body_length) <= 0) return;
  char *line_end = strstr(g_request, "\r\n");
  if (!line_end) return;
  *line_end = 0;
  char *method = g_request;
  char *target = strchr(method, ' ');
  if (!target) return;
  *target++ = 0;
  char *version = strchr(target, ' ');
  if (version) *version = 0;
  char *query = strchr(target, '?');
  if (query) *query++ = 0;
  const char *body = g_request + body_at;
  bool post = !strcmp(method, "POST");

  if (!strcmp(target, "/add")) {
    if (post && body_length) {
      char name[WIFI_ADS_NAME_CAP], desc[WIFI_ADS_DESC_CAP];
      name[0] = desc[0] = 0;
      wifi_ads_form_value(body, "name", name, sizeof name);
      wifi_ads_form_value(body, "desc", desc, sizeof desc);
      (void)store_add(name, desc);
    }
    respond_redirect(fd);
    return;
  }
  if (!strcmp(target, "/remove")) {
    char value[12];
    unsigned index = 0;
    if (wifi_ads_form_value(query, "i", value, sizeof value) &&
        parse_index(value, WIFI_ADS_MAX - 1, &index))
      (void)store_remove(index);
    respond_redirect(fd);
    return;
  }
  if (!strcmp(target, "/clear")) { (void)store_clear(); respond_redirect(fd); return; }
  if (!strcmp(target, "/interval")) {
    char value[12];
    unsigned seconds = 0;
    const char *source = (post && body_length) ? body : query;
    if (wifi_ads_form_value(source, "v", value, sizeof value) &&
        wifi_ads_parse_interval(value, &seconds))
      (void)wifi_ads_set_interval(seconds);
    respond_redirect(fd);
    return;
  }
  if (!strcmp(target, "/start")) { (void)wifi_ads_set_enabled(true); respond_redirect(fd); return; }
  if (!strcmp(target, "/stop")) { (void)wifi_ads_set_enabled(false); respond_redirect(fd); return; }
  if (post) { respond_redirect(fd); return; }
  // Any GET (including /generate_204 and other captive-portal probes) shows the
  // portal page, which is what makes a phone announce the captive network.
  respond_page(fd);
}

// Pushes `ssid` to the live AP beacon. Caller holds no lock.
static void apply_ssid(const char *ssid) {
  wifi_config_t config = {0};
  if (esp_wifi_get_config(WIFI_IF_AP, &config) != ESP_OK) return;
  memset(config.ap.ssid, 0, sizeof config.ap.ssid);
  copy_text((char *)config.ap.ssid, sizeof config.ap.ssid, ssid);
  config.ap.ssid_len = (uint8_t)strlen(ssid);
  (void)esp_wifi_set_config(WIFI_IF_AP, &config);
}

// Advances the ad + beacon SSID once per configured interval.
static void rotate_tick(uint64_t now_us) {
  static uint64_t anchor_us;
  wifi_ads_store_t snapshot;
  unsigned current;
  taskENTER_CRITICAL(&g_lock);
  snapshot = g_store;
  current = g_current;
  taskEXIT_CRITICAL(&g_lock);
  if (!snapshot.enabled) { anchor_us = now_us; return; }
  if (!anchor_us) { anchor_us = now_us; return; }  // first tick only anchors
  // Never rotate while a phone is associated: changing the beacon SSID would
  // drop it, and a phone that is still scanning could never join. Freeze the
  // timer so one full interval passes after the last client leaves.
  wifi_sta_list_t stations;
  if (esp_wifi_ap_get_sta_list(&stations) == ESP_OK && stations.num > 0) {
    anchor_us = now_us;
    return;
  }
  if (now_us - anchor_us < (uint64_t)snapshot.interval_s * 1000000ULL)
    return;
  anchor_us = now_us;
  unsigned next = snapshot.count ? wifi_ads_next(current, snapshot.count) : 0;
  char ssid[WIFI_ADS_SSID_CAP];
  wifi_ads_ssid(ssid, ++g_sequence);
  taskENTER_CRITICAL(&g_lock);
  g_current = next;
  copy_text(g_ssid, sizeof g_ssid, ssid);
  taskEXIT_CRITICAL(&g_lock);
  apply_ssid(ssid);
}

void wifi_ads_step(int direction) {
  wifi_ads_store_t snapshot;
  unsigned next;
  taskENTER_CRITICAL(&g_lock);
  snapshot = g_store;
  next = direction >= 0 ? wifi_ads_next(g_current, snapshot.count)
                        : wifi_ads_prev(g_current, snapshot.count);
  taskEXIT_CRITICAL(&g_lock);
  char ssid[WIFI_ADS_SSID_CAP];
  wifi_ads_ssid(ssid, ++g_sequence);
  taskENTER_CRITICAL(&g_lock);
  g_current = next;
  copy_text(g_ssid, sizeof g_ssid, ssid);
  taskEXIT_CRITICAL(&g_lock);
  if (g_running) apply_ssid(ssid);
}

static void ads_task(void *argument) {
  (void)argument;
  unsigned char dns_packet[512];
  while (!atomic_load(&g_quit)) {
    fd_set set;
    FD_ZERO(&set);
    int max_fd = -1;
    if (g_listen >= 0) { FD_SET(g_listen, &set); max_fd = g_listen; }
    if (g_dns >= 0) { FD_SET(g_dns, &set); if (g_dns > max_fd) max_fd = g_dns; }
    struct timeval wait = {.tv_sec = 0, .tv_usec = 250000};
    int ready = select(max_fd + 1, &set, NULL, NULL, &wait);
    rotate_tick(esp_timer_get_time());
    if (ready <= 0) continue;
    if (g_dns >= 0 && FD_ISSET(g_dns, &set)) {
      for (unsigned burst = 0; burst < 4; ++burst) {
        struct sockaddr_in peer;
        socklen_t peer_length = sizeof peer;
        int got = recvfrom(g_dns, dns_packet, sizeof dns_packet, MSG_DONTWAIT,
                           (struct sockaddr *)&peer, &peer_length);
        if (got <= 0) break;
        size_t reply = wifi_ads_dns_reply(dns_packet, (size_t)got,
                                          sizeof dns_packet, g_ip);
        if (reply)
          sendto(g_dns, dns_packet, reply, 0, (struct sockaddr *)&peer, peer_length);
      }
    }
    if (g_listen >= 0 && FD_ISSET(g_listen, &set)) {
      struct sockaddr_in peer;
      socklen_t peer_length = sizeof peer;
      int fd = accept(g_listen, (struct sockaddr *)&peer, &peer_length);
      if (fd >= 0) {
        handle_client(fd);
        close(fd);
      }
    }
  }
  if (g_dns >= 0) { close(g_dns); g_dns = -1; }
  if (g_listen >= 0) { close(g_listen); g_listen = -1; }
  g_task = NULL;
  atomic_store(&g_done, true);
  vTaskDelete(NULL);
}

static bool netif_ready(void) {
  esp_err_t error = esp_netif_init();
  if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) return false;
  error = esp_event_loop_create_default();
  return error == ESP_OK || error == ESP_ERR_INVALID_STATE;
}

static bool dns_hijack_start(void) {
  esp_netif_ip_info_t info;
  if (esp_netif_get_ip_info(g_ap, &info) != ESP_OK) return false;
  memcpy(g_ip, &info.ip.addr, 4);
  esp_netif_dns_info_t dns = {.ip = {.type = ESP_IPADDR_TYPE_V4}};
  dns.ip.u_addr.ip4 = info.ip;
  uint8_t offer = 2;  // DHCP option 6: advertise the DNS server offered below
  esp_err_t error = esp_netif_dhcps_stop(g_ap);
  if (error != ESP_OK && error != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) return false;
  if (esp_netif_dhcps_option(g_ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                             &offer, sizeof offer) != ESP_OK ||
      esp_netif_set_dns_info(g_ap, ESP_NETIF_DNS_MAIN, &dns) != ESP_OK ||
      esp_netif_dhcps_start(g_ap) != ESP_OK)
    return false;
  g_dns = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (g_dns < 0) return false;
  struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(53),
                                .sin_addr = {.s_addr = htonl(INADDR_ANY)}};
  if (bind(g_dns, (struct sockaddr *)&address, sizeof address) != 0) {
    close(g_dns);
    g_dns = -1;
    return false;
  }
  return true;
}

static bool http_portal_start(void) {
  g_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (g_listen < 0) return false;
  int yes = 1;
  setsockopt(g_listen, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
  struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(80),
                                .sin_addr = {.s_addr = htonl(INADDR_ANY)}};
  if (bind(g_listen, (struct sockaddr *)&address, sizeof address) != 0 ||
      listen(g_listen, 2) != 0) {
    close(g_listen);
    g_listen = -1;
    return false;
  }
  return true;
}

bool wifi_ads_running(void) { return g_running; }

bool wifi_ads_start(void) {
  if (g_running) return true;
  if (g_task) return false;
  wifi_ads_store_t persisted;
  (void)wifi_ads_load(&persisted);
  taskENTER_CRITICAL(&g_lock);
  g_store = persisted;
  g_current = 0;
  g_sequence = 1;
  wifi_ads_ssid(g_ssid, g_sequence);
  taskEXIT_CRITICAL(&g_lock);
  if (!netif_ready()) return false;
  g_ap = esp_netif_create_default_wifi_ap();
  if (!g_ap) { ESP_LOGE(TAG, "AP netif"); return false; }
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  init.static_rx_buf_num = 4;
  init.dynamic_rx_buf_num = 6;
  if (esp_wifi_init(&init) != ESP_OK) { ESP_LOGE(TAG, "wifi init"); goto fail; }
  g_wifi_inited = true;
  if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK) goto fail;
  wifi_config_t config = {0};
  copy_text((char *)config.ap.ssid, sizeof config.ap.ssid, g_ssid);
  config.ap.ssid_len = (uint8_t)strlen(g_ssid);
  config.ap.authmode = WIFI_AUTH_OPEN;
  config.ap.max_connection = 4;
  config.ap.channel = 1;
  if (esp_wifi_set_mode(WIFI_MODE_AP) != ESP_OK ||
      esp_wifi_set_config(WIFI_IF_AP, &config) != ESP_OK ||
      esp_wifi_start() != ESP_OK) {
    ESP_LOGE(TAG, "AP start");
    goto fail;
  }
  g_running = true;
  if (!dns_hijack_start()) { ESP_LOGE(TAG, "DNS"); goto fail; }
  if (!http_portal_start()) { ESP_LOGE(TAG, "HTTP"); goto fail; }
  atomic_store(&g_quit, false);
  atomic_store(&g_done, false);
  if (xTaskCreate(ads_task, "wifi_ads", 4608, NULL, 4, &g_task) != pdPASS) goto fail;
  ESP_LOGI(TAG, "portal %s up", g_ssid);
  return true;
fail:
  wifi_ads_stop();
  return false;
}

void wifi_ads_stop(void) {
  if (g_task) {
    atomic_store(&g_quit, true);
    for (unsigned wait = 0; wait < 300 && !atomic_load(&g_done); ++wait)
      vTaskDelay(pdMS_TO_TICKS(10));
    g_task = NULL;
  }
  if (g_dns >= 0) { close(g_dns); g_dns = -1; }
  if (g_listen >= 0) { close(g_listen); g_listen = -1; }
  if (g_running) { esp_wifi_stop(); g_running = false; }
  if (g_wifi_inited) { esp_wifi_deinit(); g_wifi_inited = false; }
  if (g_ap) { esp_netif_destroy_default_wifi(g_ap); g_ap = NULL; }
  taskENTER_CRITICAL(&g_lock);
  g_current = 0;
  g_ssid[0] = 0;
  taskEXIT_CRITICAL(&g_lock);
}

#endif  // WIFI_ADS_HOST_TEST
