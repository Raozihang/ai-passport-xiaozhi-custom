// ui_ads.c -- "WiFi 热点" pages on the companion soft skin.
//
// Status page: beacon SSID (AD0001...), portal URL, current ad and start/stop
// state. Settings page: rotation interval. Everything is drawn with the shared
// ui_skin cards/tokens so the mode matches the home grid; no extra art or font
// glyphs are added (text is limited to glyphs the firmware fonts already carry,
// and user ad text with other glyphs falls back to a short hint).
#include "presentation/ui_ads.h"
#include "presentation/ui_skin.h"
// ui_skin.h maps SKIN_FONT_* to the ui_theme.h font declarations.
#include "presentation/ui_theme.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

#define ADS_UI_NAME_CAP 32
#define ADS_UI_DESC_CAP 128

static struct {
  lv_obj_t *main_screen, *settings_screen;
  lv_obj_t *pill, *pill_lbl;
  lv_obj_t *ssid_lbl, *url_lbl;
  lv_obj_t *index_lbl, *name_lbl, *desc_lbl;
  lv_obj_t *interval_lbl;
  ui_ads_view_t view;
  unsigned page;  // 0 status, 1 settings
  bool active;
} A;

static void text_set(lv_obj_t *label, const char *text) {
  if (label && text) lv_label_set_text(label, text);
}

// True when every code point of `text` has a glyph in the body font. Ad text is
// user supplied, so the screen must not show blank tofu for glyphs the firmware
// subset does not contain.
static bool font_supports(const char *text) {
  const unsigned char *p = (const unsigned char *)text;
  lv_font_glyph_dsc_t dsc;
  while (p && *p) {
    uint32_t cp = *p++;
    if (cp >= 0x80) {
      if ((cp & 0xE0) == 0xC0 && (p[0] & 0xC0) == 0x80) {
        cp = ((cp & 0x1Fu) << 6) | (uint32_t)(*p++ & 0x3F);
      } else if ((cp & 0xF0) == 0xE0 && (p[0] & 0xC0) == 0x80 &&
                 (p[1] & 0xC0) == 0x80) {
        cp = ((cp & 0x0Fu) << 12) | (uint32_t)((p[0] & 0x3F) << 6) |
             (uint32_t)(p[1] & 0x3F);
        p += 2;
      } else {
        return false;
      }
    }
    if (cp == '\n' || cp == '\t' || cp == ' ') continue;
    if (!lv_font_get_glyph_dsc(SKIN_FONT_BODY, &dsc, cp, 0)) return false;
  }
  return true;
}

static void refresh_status(void) {
  const char *state;
  uint32_t fill, ink;
  if (!A.view.ap_on) {
    state = "启动中";
    fill = SKIN_BLUE_SOFT;
    ink = SKIN_BLUE_DEEP;
  } else if (A.view.enabled) {
    state = "已启动";
    fill = SKIN_MINT;
    ink = SKIN_MINT_DEEP;
  } else {
    state = "已暂停";
    fill = SKIN_PINK_SOFT;
    ink = SKIN_PINK_DEEP;
  }
  text_set(A.pill_lbl, state);
  if (A.pill) {
    lv_obj_set_style_bg_color(A.pill, lv_color_hex(fill), 0);
    lv_obj_set_style_border_color(A.pill, lv_color_hex(ink), 0);
  }
  if (A.pill_lbl) lv_obj_set_style_text_color(A.pill_lbl, lv_color_hex(ink), 0);
  text_set(A.ssid_lbl, A.view.ssid[0] ? A.view.ssid : "AD0001");
  if (A.view.count) {
    char index[24];
    snprintf(index, sizeof index, "当前 %u/%u", A.view.current + 1, A.view.count);
    text_set(A.index_lbl, index);
    text_set(A.name_lbl, font_supports(A.view.name) ? A.view.name : "网页查看");
    text_set(A.desc_lbl, font_supports(A.view.desc) ? A.view.desc : "");
  } else {
    text_set(A.index_lbl, "还没有添加");
    text_set(A.name_lbl, "用手机添加");
    text_set(A.desc_lbl, "连接本机热点后打开网页");
  }
}

static void refresh_interval(void) {
  char text[24];
  snprintf(text, sizeof text, "%u 秒", A.view.interval_s);
  text_set(A.interval_lbl, text);
}

// --------------------------------------------------------------- main page
static lv_obj_t *build_main(void) {
  lv_obj_t *screen = ui_skin_screen();
  if (!screen) return NULL;
  lv_obj_t *title = ui_skin_text(screen, "WiFi 热点", 16, 10, 130,
                                 SKIN_FONT_TITLE, SKIN_INK);
  lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_LEFT, 0);

  A.pill = ui_skin_card(screen, 150, 14, 76, 26, SKIN_MINT, LV_OPA_COVER, 13);
  A.pill_lbl = ui_skin_text(A.pill, "启动中", 0, 5, 76, SKIN_FONT_CAPTION,
                            SKIN_MINT_DEEP);

  lv_obj_t *beacon = ui_skin_card(screen, 8, 48, 224, 126, SKIN_CARD, LV_OPA_90,
                                  SKIN_RADIUS_CARD);
  lv_obj_t *beacon_title = ui_skin_text(beacon, "热点名称", 12, 8, 120,
                                        SKIN_FONT_CAPTION, SKIN_MUTED);
  lv_obj_set_style_text_align(beacon_title, LV_TEXT_ALIGN_LEFT, 0);
  A.ssid_lbl = ui_skin_text(beacon, "AD0001", 12, 26, 180, SKIN_FONT_TITLE,
                            SKIN_INK);
  lv_obj_set_style_text_align(A.ssid_lbl, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_t *hint = ui_skin_text(beacon, "手机连接后 打开网页", 12, 62, 200,
                                SKIN_FONT_CAPTION, SKIN_MUTED);
  lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_LEFT, 0);
  A.url_lbl = ui_skin_text(beacon, "http://192.168.4.1/", 12, 82, 204,
                           SKIN_FONT_BODY, SKIN_BLUE_DEEP);
  lv_obj_set_style_text_align(A.url_lbl, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_t *keys_hint = ui_skin_text(beacon, "长按下设置 长按确定退出", 12, 104, 204,
                                     SKIN_FONT_CAPTION, SKIN_DIM);
  lv_obj_set_style_text_align(keys_hint, LV_TEXT_ALIGN_LEFT, 0);

  lv_obj_t *ad = ui_skin_card(screen, 8, 180, 224, 96, SKIN_CARD, LV_OPA_90,
                              SKIN_RADIUS_CARD);
  A.index_lbl = ui_skin_text(ad, "还没有添加", 12, 8, 200, SKIN_FONT_CAPTION,
                             SKIN_MUTED);
  lv_obj_set_style_text_align(A.index_lbl, LV_TEXT_ALIGN_LEFT, 0);
  A.name_lbl = ui_skin_text(ad, "用手机添加", 12, 28, 200, SKIN_FONT_BODY,
                            SKIN_INK);
  lv_obj_set_style_text_align(A.name_lbl, LV_TEXT_ALIGN_LEFT, 0);
  lv_label_set_long_mode(A.name_lbl, LV_LABEL_LONG_DOT);
  A.desc_lbl = ui_skin_text(ad, "", 12, 52, 200, SKIN_FONT_CAPTION, SKIN_MUTED);
  lv_obj_set_style_text_align(A.desc_lbl, LV_TEXT_ALIGN_LEFT, 0);
  lv_label_set_long_mode(A.desc_lbl, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_line_space(A.desc_lbl, 2, 0);

  lv_obj_t *safe = ui_skin_text(screen, "自有场地测试 / TEST ONLY", 12, 282,
                                216, SKIN_FONT_CAPTION, SKIN_DIM);
  lv_obj_set_style_text_align(safe, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_t *keys = ui_skin_text(screen, "上/下切换 确定启停", 12, 302, 216,
                                SKIN_FONT_CAPTION, SKIN_DIM);
  lv_obj_set_style_text_align(keys, LV_TEXT_ALIGN_LEFT, 0);
  return screen;
}

// ------------------------------------------------------------ settings page
static lv_obj_t *build_settings(void) {
  lv_obj_t *screen = ui_skin_screen();
  if (!screen) return NULL;
  lv_obj_t *title = ui_skin_text(screen, "设置", 16, 10, 130, SKIN_FONT_TITLE,
                                 SKIN_INK);
  lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_LEFT, 0);

  lv_obj_t *card = ui_skin_card(screen, 8, 50, 224, 150, SKIN_CARD, LV_OPA_90,
                                SKIN_RADIUS_CARD);
  lv_obj_t *label = ui_skin_text(card, "轮换秒数", 12, 10, 200,
                                 SKIN_FONT_CAPTION, SKIN_MUTED);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
  A.interval_lbl = ui_skin_text(card, "30 秒", 12, 34, 200, SKIN_FONT_TITLE,
                                SKIN_INK);
  lv_obj_set_style_text_align(A.interval_lbl, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_t *note = ui_skin_text(card, "到点切换并更换热点名", 12, 82, 200,
                                SKIN_FONT_CAPTION, SKIN_MUTED);
  lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_LEFT, 0);
  lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
  // Five second steps keep the page usable with only UP/DOWN keys.
  lv_obj_t *range = ui_skin_text(card, "5 - 600 秒 · 步长 5 秒", 12, 114, 200,
                                 SKIN_FONT_CAPTION, SKIN_DIM);
  lv_obj_set_style_text_align(range, LV_TEXT_ALIGN_LEFT, 0);

  lv_obj_t *safe = ui_skin_text(screen, "自有场地测试 / TEST ONLY", 12, 240,
                                216, SKIN_FONT_CAPTION, SKIN_DIM);
  lv_obj_set_style_text_align(safe, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_t *keys = ui_skin_text(screen, "上/下调整 确定返回", 12, 302, 216,
                                SKIN_FONT_CAPTION, SKIN_DIM);
  lv_obj_set_style_text_align(keys, LV_TEXT_ALIGN_LEFT, 0);
  return screen;
}

// --------------------------------------------------------------- public API
bool ui_ads_open(void) {
  if (A.main_screen) return true;
  memset(&A, 0, sizeof A);
  A.main_screen = build_main();
  if (!A.main_screen) return false;
  A.settings_screen = build_settings();
  if (!A.settings_screen) {
    lv_obj_delete(A.main_screen);
    A.main_screen = NULL;
    return false;
  }
  A.page = 0;
  A.active = true;
  refresh_status();
  refresh_interval();
  lv_screen_load(A.main_screen);
  return true;
}

void ui_ads_show(void) {
  if (!A.main_screen) return;
  A.page = 0;
  refresh_status();
  lv_screen_load(A.main_screen);
}

bool ui_ads_is_active(void) {
  if (!A.active) return false;
  lv_obj_t *screen = lv_screen_active();
  return screen == A.main_screen || screen == A.settings_screen;
}

void ui_ads_set_view(const ui_ads_view_t *view) {
  if (!view) return;
  A.view = *view;
  refresh_status();
  refresh_interval();
}

bool ui_ads_enabled(void) { return A.view.enabled; }
unsigned ui_ads_interval(void) { return A.view.interval_s; }

ui_ads_action_t ui_ads_key(ui_play_key_t key) {
  if (!A.active) return UI_ADS_NONE;
  if (A.page == 1) {
    switch (key) {
    case UI_PLAY_UP:
      if (A.view.interval_s + 5u <= 600u) A.view.interval_s += 5u;
      refresh_interval();
      return UI_ADS_INTERVAL;
    case UI_PLAY_DOWN:
      if (A.view.interval_s > 5u)
        A.view.interval_s = A.view.interval_s > 10u ? A.view.interval_s - 5u : 5u;
      refresh_interval();
      return UI_ADS_INTERVAL;
    case UI_PLAY_OK:
    case UI_PLAY_BACK:
      A.page = 0;
      lv_screen_load(A.main_screen);
      return UI_ADS_NONE;
    default:
      return UI_ADS_NONE;
    }
  }
  switch (key) {
  case UI_PLAY_UP: return UI_ADS_NEXT;
  case UI_PLAY_DOWN: return UI_ADS_PREV;
  case UI_PLAY_DOWN_HOLD:
    A.page = 1;
    refresh_interval();
    lv_screen_load(A.settings_screen);
    return UI_ADS_NONE;
  case UI_PLAY_OK:
    A.view.enabled = !A.view.enabled;
    refresh_status();
    return UI_ADS_TOGGLE;
  case UI_PLAY_BACK: return UI_ADS_EXIT;
  default: return UI_ADS_NONE;
  }
}

void ui_ads_close(void) {
  // Never delete the active screen under a running LVGL timer: park on a blank
  // screen first, and leave it alone when the app already switched to home.
  lv_obj_t *active = lv_screen_active();
  if (active && (active == A.main_screen || active == A.settings_screen)) {
    static lv_obj_t *blank;
    if (!blank) blank = lv_obj_create(NULL);
    if (blank) lv_screen_load(blank);
  }
  if (A.settings_screen) lv_obj_delete(A.settings_screen);
  if (A.main_screen) lv_obj_delete(A.main_screen);
  memset(&A, 0, sizeof A);
}

unsigned ui_ads_object_count(void) {
  unsigned count = 0;
  if (A.main_screen) count += lv_obj_get_child_count(A.main_screen) + 1;
  if (A.settings_screen) count += lv_obj_get_child_count(A.settings_screen) + 1;
  return count;
}

unsigned ui_ads_page(void) { return A.page; }
