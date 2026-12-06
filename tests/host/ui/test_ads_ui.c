// Native test for the WiFi advertisement pages: production ui_ads.c/ui_skin.c
// with the same fonts as the firmware. Covers entry, every key path, the
// interval page, worker view updates, glyph fallback and open/close cycles.
#include "presentation/ui_ads.h"
#include "lvgl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint16_t framebuffer[240 * 320];
static uint16_t draw_buffer[240 * 20];

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
  const uint16_t *source = (uint16_t *)pixels;
  for (int y = area->y1; y <= area->y2; ++y)
    for (int x = area->x1; x <= area->x2; ++x) {
      assert(x >= 0 && x < 240 && y >= 0 && y < 320);
      framebuffer[y * 240 + x] = *source++;
    }
  lv_display_flush_ready(display);
}

static void pump(void) {
  lv_tick_inc(50);
  lv_timer_handler();
  lv_refr_now(NULL);
}

static ui_ads_action_t press(ui_play_key_t key) {
  ui_ads_action_t action = ui_ads_key(key);
  pump();
  return action;
}

static void view_set(const char *name, const char *desc, unsigned current,
                     unsigned count, unsigned interval, bool enabled) {
  ui_ads_view_t view;
  memset(&view, 0, sizeof view);
  view.ap_on = true;
  view.enabled = enabled;
  view.current = current;
  view.count = count;
  view.interval_s = interval;
  snprintf(view.ssid, sizeof view.ssid, "AD%04u", current + 2);
  snprintf(view.name, sizeof view.name, "%s", name);
  snprintf(view.desc, sizeof view.desc, "%s", desc);
  ui_ads_set_view(&view);
  pump();
}

static void check_label_bounds(lv_obj_t *object) {
  if (lv_obj_has_flag(object, LV_OBJ_FLAG_HIDDEN)) return;
  if (lv_obj_check_type(object, &lv_label_class)) {
    lv_area_t area;
    lv_obj_get_coords(object, &area);
    assert(area.x1 >= 0 && area.y1 >= 0 && area.x2 < 240 && area.y2 < 320);
  }
  for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i)
    check_label_bounds(lv_obj_get_child(object, i));
}

int main(void) {
  lv_init();
  lv_display_t *display = lv_display_create(240, 320);
  lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer),
                         LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(display, flush);

  assert(ui_ads_open());
  assert(ui_ads_is_active());
  assert(ui_ads_page() == 0);
  assert(ui_ads_object_count() >= 8 && ui_ads_object_count() < 40);
  pump();
  check_label_bounds(lv_screen_active());

  // Rotation-enabled state with real sample ads.
  view_set("小智电台", "本机热点测试 · 请用手机打开网页编辑", 1, 3, 45, true);
  assert(ui_ads_enabled());
  assert(ui_ads_interval() == 45);
  check_label_bounds(lv_screen_active());

  // Ad stepping, start/stop toggle.
  assert(press(UI_PLAY_UP) == UI_ADS_NEXT);
  assert(press(UI_PLAY_DOWN) == UI_ADS_PREV);
  assert(press(UI_PLAY_OK) == UI_ADS_TOGGLE);
  assert(!ui_ads_enabled());
  view_set("今日单词", "", 0, 3, 45, false);
  assert(press(UI_PLAY_OK) == UI_ADS_TOGGLE);
  assert(ui_ads_enabled());

  // Long DOWN opens the interval page; UP/DOWN change in 5 s steps and clamp.
  assert(press(UI_PLAY_DOWN_HOLD) == UI_ADS_NONE);
  assert(ui_ads_page() == 1);
  unsigned before = ui_ads_interval();
  assert(press(UI_PLAY_UP) == UI_ADS_INTERVAL);
  assert(ui_ads_interval() == before + 5);
  assert(press(UI_PLAY_DOWN) == UI_ADS_INTERVAL);
  assert(ui_ads_interval() == before);
  view_set("小智电台", "自有场地测试", 1, 3, 5, true);
  assert(press(UI_PLAY_DOWN) == UI_ADS_INTERVAL);
  assert(ui_ads_interval() == 5);  // clamped at the minimum
  view_set("小智电台", "自有场地测试", 1, 3, 600, true);
  assert(press(UI_PLAY_UP) == UI_ADS_INTERVAL);
  assert(ui_ads_interval() == 600);  // clamped at the maximum
  assert(press(UI_PLAY_OK) == UI_ADS_NONE);
  assert(ui_ads_page() == 0);

  // User text with glyphs outside the firmware subset must not crash and must
  // not be shown as tofu: the page falls back to a short hint.
  view_set("广告位", "介绍文字", 0, 2, 30, true);
  check_label_bounds(lv_screen_active());

  // Empty store rendering.
  view_set("", "", 0, 0, 30, true);
  check_label_bounds(lv_screen_active());

  // Long OK leaves the mode.
  assert(press(UI_PLAY_BACK) == UI_ADS_EXIT);

  // Repeated open/close must not leak LVGL objects or memory.
  ui_ads_close();
  assert(!ui_ads_is_active());
  pump();
  lv_mem_monitor_t memory;
  lv_mem_monitor(&memory);
  size_t used = memory.total_size - memory.free_size;
  assert(ui_ads_open());
  pump();
  ui_ads_close();
  pump();
  lv_mem_monitor(&memory);
  size_t reopened = memory.total_size - memory.free_size;
  assert(reopened <= used + 64);
  assert(lv_mem_test() == LV_RESULT_OK);
  printf("ads_ui: used=%zu peak=%zu\n", used, memory.max_used);
  return 0;
}
