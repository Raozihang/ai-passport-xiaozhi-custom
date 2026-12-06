// Offscreen renders of the WiFi advertisement pages for visual review: PPM
// frames are converted to PNG outside the repository.
#include "presentation/ui_ads.h"
#include "lvgl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint16_t framebuffer[240 * 320];
static uint16_t draw_buffer[240 * 20];
static const char *output_dir;

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
  const uint16_t *source = (uint16_t *)pixels;
  for (int y = area->y1; y <= area->y2; ++y)
    for (int x = area->x1; x <= area->x2; ++x) framebuffer[y * 240 + x] = *source++;
  lv_display_flush_ready(display);
}

static void settle(unsigned ms) {
  for (unsigned elapsed = 0; elapsed < ms; elapsed += 40) {
    lv_tick_inc(40);
    lv_timer_handler();
  }
  lv_refr_now(NULL);
}

static void screenshot(const char *name) {
  settle(40);
  char path[1024];
  snprintf(path, sizeof(path), "%s/%s.ppm", output_dir, name);
  FILE *file = fopen(path, "wb");
  assert(file);
  fprintf(file, "P6\n240 320\n255\n");
  for (unsigned i = 0; i < 240 * 320; ++i) {
    uint16_t c = framebuffer[i];
    uint8_t rgb[] = {((c >> 11) & 31) * 255 / 31, ((c >> 5) & 63) * 255 / 63,
                     (c & 31) * 255 / 31};
    fwrite(rgb, 1, sizeof(rgb), file);
  }
  fclose(file);
  assert(lv_mem_test() == LV_RESULT_OK);
}

static void set_view(unsigned current, bool enabled, unsigned interval) {
  ui_ads_view_t view;
  memset(&view, 0, sizeof view);
  view.ap_on = true;
  view.enabled = enabled;
  view.current = current;
  view.count = 3;
  view.interval_s = interval;
  snprintf(view.ssid, sizeof view.ssid, "AD%04u", current + 1);
  if (current == 0) {
    snprintf(view.name, sizeof view.name, "%s", "小智电台");
    snprintf(view.desc, sizeof view.desc, "%s",
             "本机热点测试 · 请用手机打开网页编辑");
  } else if (current == 1) {
    snprintf(view.name, sizeof view.name, "%s", "今日单词");
    snprintf(view.desc, sizeof view.desc, "%s",
             "连接热点后自动打开配置网页");
  } else {
    snprintf(view.name, sizeof view.name, "%s", "AI Passport");
    snprintf(view.desc, sizeof view.desc, "%s", "自有场地测试 / TEST ONLY");
  }
  ui_ads_set_view(&view);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  output_dir = argv[1];
  lv_init();
  lv_display_t *display = lv_display_create(240, 320);
  lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer),
                         LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(display, flush);

  assert(ui_ads_open());
  set_view(0, true, 30);
  screenshot("ads-main-running");

  set_view(1, false, 30);
  screenshot("ads-main-paused");

  ui_ads_key(UI_PLAY_DOWN_HOLD);
  settle(60);
  screenshot("ads-settings");

  // First entry with nothing configured yet.
  ui_ads_close();
  assert(ui_ads_open());
  screenshot("ads-main-empty");

  ui_ads_close();
  lv_mem_monitor_t memory;
  lv_mem_monitor(&memory);
  printf("ads frames written: used=%zu peak=%zu\n",
         memory.total_size - memory.free_size, memory.max_used);
  return 0;
}
