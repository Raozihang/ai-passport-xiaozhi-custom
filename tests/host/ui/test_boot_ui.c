#include "presentation/ui_boot.h"
#include "presentation/ui_xiaozhi.h"
#include "lvgl.h"
#include "boot_nokia_art.inc"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define W 240
#define H 320

static uint16_t buffer[W * 20], screen[W * H], expected[W * H];
static unsigned home_draws;

static void count_home_draw(lv_event_t *event) {
  (void)event;
  home_draws++;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
  (void)display;
  const uint16_t *src = (const uint16_t *)pixels;
  for (int y = area->y1; y <= area->y2; y++)
    for (int x = area->x1; x <= area->x2; x++) screen[y * W + x] = *src++;
  lv_display_flush_ready(display);
}

static void step(unsigned ms) {
  lv_tick_inc(ms);
  lv_timer_handler();
  lv_refr_now(NULL);
}

static void memlog(const char *tag) {
  lv_mem_monitor_t m;
  lv_mem_monitor(&m);
  printf("MEM %-16s used=%u free=%u max=%u\n", tag, (unsigned)m.total_size - (unsigned)m.free_size,
         (unsigned)m.free_size, (unsigned)m.max_used);
}

static bool hidden(lv_obj_t *object) { return lv_obj_has_flag(object, LV_OBJ_FLAG_HIDDEN); }

/* Write the current RGB565 frame as PPM for the offscreen acceptance renders. */
static void ppm(const char *dir, unsigned frame, unsigned age) {
  char name[1024];
  snprintf(name, sizeof name, "%s/frame-%02u-%04u.ppm", dir, frame, age);
  FILE *file = fopen(name, "wb");
  assert(file);
  fprintf(file, "P6\n%d %d\n255\n", W, H);
  for (unsigned i = 0; i < W * H; i++) {
    uint16_t pixel = screen[i];
    unsigned char rgb[3] = {(pixel >> 11) * 255 / 31, ((pixel >> 5) & 63) * 255 / 63,
                            (pixel & 31) * 255 / 31};
    assert(fwrite(rgb, 1, 3, file) == 3);
  }
  fclose(file);
}

static void white_corners(void) {
  const unsigned corners[] = {0, W - 1, W * (H - 1), W * H - 1};
  for (unsigned i = 0; i < 4; i++) assert(screen[corners[i]] == 0xFFFF);
}

static void all_white(void) {
  for (unsigned i = 0; i < W * H; i++) assert(screen[i] == 0xFFFF);
}

/* Exact decoded masks from the generated include: high nibble is the left pixel. */
typedef struct {
  const char *name;
  const lv_image_dsc_t *dsc;
  int w, h, x, y;
} mask_t;

static const mask_t MASKS[] = {
    {"hand_l", &boot_hand_l, BOOT_HAND_L_W, BOOT_HAND_L_H, BOOT_HAND_L_X, BOOT_HAND_L_Y},
    {"hand_l_shadow", &boot_hand_l_shadow, BOOT_HAND_L_SHADOW_W, BOOT_HAND_L_SHADOW_H,
     BOOT_HAND_L_SHADOW_X, BOOT_HAND_L_SHADOW_Y},
    {"hand_r", &boot_hand_r, BOOT_HAND_R_W, BOOT_HAND_R_H, BOOT_HAND_R_X, BOOT_HAND_R_Y},
    {"hand_r_shadow", &boot_hand_r_shadow, BOOT_HAND_R_SHADOW_W, BOOT_HAND_R_SHADOW_H,
     BOOT_HAND_R_SHADOW_X, BOOT_HAND_R_SHADOW_Y},
    {"clasp", &boot_clasp, BOOT_CLASP_W, BOOT_CLASP_H, BOOT_CLASP_X, BOOT_CLASP_Y},
    {"clasp_shadow", &boot_clasp_shadow, BOOT_CLASP_SHADOW_W, BOOT_CLASP_SHADOW_H,
     BOOT_CLASP_SHADOW_X, BOOT_CLASP_SHADOW_Y},
    {"logo", &boot_logo, BOOT_LOGO_W, BOOT_LOGO_H, BOOT_LOGO_X, BOOT_LOGO_Y},
    {"tagline", &boot_tagline, BOOT_TAGLINE_W, BOOT_TAGLINE_H, BOOT_TAGLINE_X, BOOT_TAGLINE_Y},
};

static uint8_t extend4(uint8_t value) {
  return value ? (uint8_t)(value | (uint8_t)(value << 4)) : 0;
}

static void check_descriptors(void) {
  assert(BOOT_CANVAS_W == W && BOOT_CANVAS_H == H);
  /* Design box is the preview composition; the Flash mask trims fully
   * transparent top rows, so mask height + crop must equal the design height. */
  assert(BOOT_HAND_L_DESIGN_W == 152 && BOOT_HAND_L_DESIGN_H == 131 && BOOT_HAND_L_DESIGN_X == -2 &&
         BOOT_HAND_L_DESIGN_Y == 34);
  assert(BOOT_HAND_L_W == BOOT_HAND_L_DESIGN_W && BOOT_HAND_L_H + BOOT_HAND_L_CROP_TOP <= BOOT_HAND_L_DESIGN_H &&
         BOOT_HAND_L_X == BOOT_HAND_L_DESIGN_X && BOOT_HAND_L_Y == BOOT_HAND_L_DESIGN_Y + BOOT_HAND_L_CROP_TOP);
  /* The shadow sprite covers the same design box as its base; only the
   * transparent top trim differs, so the design origin must match. */
  assert(BOOT_HAND_L_SHADOW_DESIGN_W == BOOT_HAND_L_DESIGN_W &&
         BOOT_HAND_L_SHADOW_DESIGN_H == BOOT_HAND_L_DESIGN_H);
  assert(BOOT_HAND_L_SHADOW_X == BOOT_HAND_L_DESIGN_X &&
         BOOT_HAND_L_SHADOW_Y == BOOT_HAND_L_DESIGN_Y + BOOT_HAND_L_SHADOW_CROP_TOP);
  assert(BOOT_HAND_R_DESIGN_W == 122 && BOOT_HAND_R_DESIGN_H == 63 && BOOT_HAND_R_DESIGN_X == 122 &&
         BOOT_HAND_R_DESIGN_Y == 60);
  assert(BOOT_HAND_R_W == BOOT_HAND_R_DESIGN_W && BOOT_HAND_R_H + BOOT_HAND_R_CROP_TOP <= BOOT_HAND_R_DESIGN_H &&
         BOOT_HAND_R_X == BOOT_HAND_R_DESIGN_X && BOOT_HAND_R_Y == BOOT_HAND_R_DESIGN_Y + BOOT_HAND_R_CROP_TOP);
  assert(BOOT_HAND_R_SHADOW_DESIGN_W == BOOT_HAND_R_DESIGN_W &&
         BOOT_HAND_R_SHADOW_DESIGN_H == BOOT_HAND_R_DESIGN_H);
  assert(BOOT_HAND_R_SHADOW_X == BOOT_HAND_R_DESIGN_X &&
         BOOT_HAND_R_SHADOW_Y == BOOT_HAND_R_DESIGN_Y + BOOT_HAND_R_SHADOW_CROP_TOP);
  assert(BOOT_CLASP_DESIGN_W == 246 && BOOT_CLASP_DESIGN_H == 124 && BOOT_CLASP_DESIGN_X == -2 &&
         BOOT_CLASP_DESIGN_Y == 56);
  assert(BOOT_CLASP_W == BOOT_CLASP_DESIGN_W && BOOT_CLASP_H + BOOT_CLASP_CROP_TOP <= BOOT_CLASP_DESIGN_H &&
         BOOT_CLASP_X == BOOT_CLASP_DESIGN_X && BOOT_CLASP_Y == BOOT_CLASP_DESIGN_Y + BOOT_CLASP_CROP_TOP);
  assert(BOOT_CLASP_SHADOW_W == BOOT_CLASP_SHADOW_DESIGN_W &&
         BOOT_CLASP_SHADOW_H + BOOT_CLASP_SHADOW_CROP_TOP <= BOOT_CLASP_SHADOW_DESIGN_H);
  assert(BOOT_CLASP_SHADOW_X == BOOT_CLASP_SHADOW_DESIGN_X &&
         BOOT_CLASP_SHADOW_Y == BOOT_CLASP_SHADOW_DESIGN_Y + BOOT_CLASP_SHADOW_CROP_TOP);
  assert(BOOT_LOGO_W == 164 && BOOT_LOGO_H == 27 && BOOT_LOGO_X == 38 && BOOT_LOGO_Y == 206);
  assert(BOOT_TAGLINE_W == 158 && BOOT_TAGLINE_H == 13 && BOOT_TAGLINE_X == 41 && BOOT_TAGLINE_Y == 245);
  assert(BOOT_SKIN_COLOR == 0xE8C1B0);
  assert(BOOT_SHADOW_COLOR == 0x8C5340);
  assert(BOOT_LOGO_COLOR == 0x124191);
  assert(BOOT_TAGLINE_COLOR == 0x555555);
  for (unsigned i = 0; i < sizeof MASKS / sizeof MASKS[0]; i++) {
    const lv_image_dsc_t *dsc = MASKS[i].dsc;
    assert(dsc->header.magic == LV_IMAGE_HEADER_MAGIC);
    assert(dsc->header.cf == LV_COLOR_FORMAT_A4);
    assert((int)dsc->header.w == MASKS[i].w && (int)dsc->header.h == MASKS[i].h);
    assert((int)dsc->header.stride == MASKS[i].w / 2);
    assert(dsc->data_size == dsc->header.stride * dsc->header.h);
    assert(dsc->data != NULL);
    // The real LVGL decoder must accept the descriptor as a Flash A4 mask.
    lv_image_header_t header;
    assert(lv_image_decoder_get_info(dsc, &header) == LV_RESULT_OK);
    assert(header.cf == LV_COLOR_FORMAT_A4);
    assert(header.w == dsc->header.w && header.h == dsc->header.h && header.stride == dsc->header.stride);
  }
}

/* Model one tinted A4 layer exactly like the SW renderer: A8 mask expanded from
 * the A4 nibbles, solid recolor, normal alpha blend onto the RGB565 canvas. */
static void expect_layer(const lv_image_dsc_t *dsc, int px, int py, uint32_t color) {
  uint16_t tint = lv_color_to_u16(lv_color_hex(color));
  for (int y = 0; y < (int)dsc->header.h; y++) {
    int dy = py + y;
    if (dy < 0 || dy >= H) continue;
    for (int x = 0; x < (int)dsc->header.w; x++) {
      int dx = px + x;
      if (dx < 0 || dx >= W) continue;
      uint8_t packed = dsc->data[y * dsc->header.stride + x / 2];
      uint8_t nibble = (uint8_t)((x & 1) ? (packed & 0x0F) : (packed >> 4));
      if (!nibble) continue;
      expected[dy * W + dx] = lv_color_16_16_mix(tint, expected[dy * W + dx], extend4(nibble));
    }
  }
}

static void expect_reset(void) {
  uint16_t white = lv_color_to_u16(lv_color_white());
  for (unsigned i = 0; i < W * H; i++) expected[i] = white;
}

static void check_screen(const char *what) {
  for (unsigned i = 0; i < W * H; i++) {
    if (screen[i] != expected[i]) {
      printf("mismatch in %s at (%u,%u): screen=0x%04X expected=0x%04X\n", what, i % W, i / W,
             (unsigned)screen[i], (unsigned)expected[i]);
      assert(0);
    }
  }
}

int main(int argc, char **argv) {
  assert(argc == 1 || argc == 2);
  lv_init();
  lv_display_t *display = lv_display_create(W, H);
  lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(display, buffer, NULL, sizeof buffer, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(display, flush);
  lv_obj_t *home = lv_screen_active();
  unsigned before = lv_obj_get_child_count(lv_layer_top());
  lv_obj_add_event_cb(home, count_home_draw, LV_EVENT_DRAW_POST, NULL);
  step(33);
  unsigned home_before = home_draws;

  check_descriptors();
  assert(lv_mem_test() == LV_RESULT_OK);
  memlog("display+home");

  assert(ui_boot_open() && ui_boot_open());
  assert(!ui_boot_drawn());
  assert(lv_obj_get_style_opa_layered(home, 0) == LV_OPA_TRANSP);
  lv_obj_t *overlay = lv_obj_get_child(lv_layer_top(), -1);
  assert(overlay && lv_obj_get_child_count(overlay) == 8);
  lv_obj_t *hand_l = lv_obj_get_child(overlay, 0), *hand_l_shadow = lv_obj_get_child(overlay, 1);
  lv_obj_t *hand_r = lv_obj_get_child(overlay, 2), *hand_r_shadow = lv_obj_get_child(overlay, 3);
  lv_obj_t *clasp = lv_obj_get_child(overlay, 4), *clasp_shadow = lv_obj_get_child(overlay, 5);
  lv_obj_t *logo = lv_obj_get_child(overlay, 6), *tagline = lv_obj_get_child(overlay, 7);
  lv_obj_t *hands[] = {hand_l, hand_l_shadow, hand_r, hand_r_shadow, clasp, clasp_shadow, logo, tagline};
  for (unsigned i = 0; i < 8; i++) lv_obj_check_type(hands[i], &lv_image_class);
  // Every shadow sits directly above its base, and the clasp layers are the
  // topmost hand children so they cover the cross-fade.
  assert(lv_obj_get_index(hand_l_shadow) == lv_obj_get_index(hand_l) + 1);
  assert(lv_obj_get_index(hand_r_shadow) == lv_obj_get_index(hand_r) + 1);
  assert(lv_obj_get_index(clasp) > lv_obj_get_index(hand_r_shadow));
  assert(lv_obj_get_index(clasp_shadow) > lv_obj_get_index(clasp));
  assert(lv_color_eq(lv_obj_get_style_image_recolor(hand_l, 0), lv_color_hex(BOOT_SKIN_COLOR)));
  assert(lv_color_eq(lv_obj_get_style_image_recolor(hand_l_shadow, 0), lv_color_hex(BOOT_SHADOW_COLOR)));
  assert(lv_color_eq(lv_obj_get_style_image_recolor(hand_r, 0), lv_color_hex(BOOT_SKIN_COLOR)));
  assert(lv_color_eq(lv_obj_get_style_image_recolor(hand_r_shadow, 0), lv_color_hex(BOOT_SHADOW_COLOR)));
  assert(lv_color_eq(lv_obj_get_style_image_recolor(clasp, 0), lv_color_hex(BOOT_SKIN_COLOR)));
  assert(lv_color_eq(lv_obj_get_style_image_recolor(clasp_shadow, 0), lv_color_hex(BOOT_SHADOW_COLOR)));
  assert(lv_color_eq(lv_obj_get_style_image_recolor(logo, 0), lv_color_hex(BOOT_LOGO_COLOR)));
  assert(lv_color_eq(lv_obj_get_style_image_recolor(tagline, 0), lv_color_hex(BOOT_TAGLINE_COLOR)));

  // The first frame is drawn after a slow flush; the storyboard starts there.
  step(33);
  assert(ui_boot_drawn());
  memlog("boot+1frame");
  unsigned age = 0, shot = 0;
  /* Twelve storyboard frames captured for review: slide-in, contact, cross-fade,
   * skin/shadow clasp, wordmark, tagline and the settled 3.2 s frame. */
#define SHOT_AT(target) do { \
    assert((target) >= age); \
    if ((target) > age) { step((target) - age); age = (target); } \
    unsigned frame = shot++; \
    if (argc == 2) ppm(argv[1], frame, age); \
  } while (0)

  SHOT_AT(0);
  all_white();
  assert(lv_obj_get_x(hand_l) == -(int)BOOT_HAND_L_W + BOOT_HAND_L_X && lv_obj_get_x(hand_r) == W + 2);
  assert(lv_obj_get_y(hand_l) == BOOT_HAND_L_Y && lv_obj_get_y(hand_r) == BOOT_HAND_R_Y);
  assert(lv_obj_get_x(hand_l_shadow) == lv_obj_get_x(hand_l) &&
         lv_obj_get_x(hand_r_shadow) == lv_obj_get_x(hand_r));
  assert(lv_obj_get_y(hand_l_shadow) == BOOT_HAND_L_SHADOW_Y &&
         lv_obj_get_y(hand_r_shadow) == BOOT_HAND_R_SHADOW_Y);
  assert(hidden(clasp) && hidden(clasp_shadow) && hidden(logo) && hidden(tagline));
  assert(lv_obj_get_style_opa(hand_l, 0) == LV_OPA_COVER);
  assert(lv_obj_get_style_opa(hand_l_shadow, 0) == LV_OPA_COVER);

  SHOT_AT(300);
  assert(lv_obj_get_x(hand_l) > -(int)BOOT_HAND_L_W + BOOT_HAND_L_X && lv_obj_get_x(hand_l) < BOOT_HAND_L_X);
  assert(lv_obj_get_x(hand_r) > BOOT_HAND_R_X && lv_obj_get_x(hand_r) < W + 2);
  // The shadow is glued to its base every frame, so the hand stays coloured.
  assert(lv_obj_get_x(hand_l_shadow) == lv_obj_get_x(hand_l) &&
         lv_obj_get_x(hand_r_shadow) == lv_obj_get_x(hand_r));
  assert(hidden(clasp) && hidden(clasp_shadow));
  int left_early = lv_obj_get_x(hand_l), right_early = lv_obj_get_x(hand_r);
  white_corners();

  SHOT_AT(650);
  assert(lv_obj_get_x(hand_l) > left_early && lv_obj_get_x(hand_r) < right_early);
  assert(lv_obj_get_x(hand_l_shadow) == lv_obj_get_x(hand_l) &&
         lv_obj_get_x(hand_r_shadow) == lv_obj_get_x(hand_r));
  assert(hidden(clasp) && hidden(clasp_shadow) && hidden(logo) && hidden(tagline));

  SHOT_AT(1000);
  // Both hands are nearly home before the last frame of the ease-out.
  assert(lv_obj_get_x(hand_l) <= BOOT_HAND_L_X && lv_obj_get_x(hand_l) >= BOOT_HAND_L_X - 5);
  assert(lv_obj_get_x(hand_r) >= BOOT_HAND_R_X && lv_obj_get_x(hand_r) <= BOOT_HAND_R_X + 5);
  assert(lv_obj_get_x(hand_l_shadow) == lv_obj_get_x(hand_l) &&
         lv_obj_get_x(hand_r_shadow) == lv_obj_get_x(hand_r));
  assert(hidden(clasp) && hidden(clasp_shadow));

  SHOT_AT(1150);
  assert(lv_obj_get_x(hand_l) == BOOT_HAND_L_X && lv_obj_get_y(hand_l) == BOOT_HAND_L_Y);
  assert(lv_obj_get_x(hand_r) == BOOT_HAND_R_X && lv_obj_get_y(hand_r) == BOOT_HAND_R_Y);
  assert(lv_obj_get_x(hand_l_shadow) == BOOT_HAND_L_X && lv_obj_get_y(hand_l_shadow) == BOOT_HAND_L_SHADOW_Y);
  assert(lv_obj_get_x(hand_r_shadow) == BOOT_HAND_R_X && lv_obj_get_y(hand_r_shadow) == BOOT_HAND_R_SHADOW_Y);
  assert(!hidden(hand_l) && !hidden(hand_l_shadow) && !hidden(hand_r) && !hidden(hand_r_shadow));
  assert(lv_obj_get_style_opa(hand_l, 0) == LV_OPA_COVER);
  assert(lv_obj_get_style_opa(hand_l_shadow, 0) == LV_OPA_COVER);
  assert(hidden(clasp) && hidden(clasp_shadow) && hidden(logo) && hidden(tagline));
  expect_reset();
  // Draw order is base then shadow for each hand, both already in colour.
  expect_layer(&boot_hand_l, BOOT_HAND_L_X, BOOT_HAND_L_Y, BOOT_SKIN_COLOR);
  expect_layer(&boot_hand_l_shadow, BOOT_HAND_L_SHADOW_X, BOOT_HAND_L_SHADOW_Y, BOOT_SHADOW_COLOR);
  expect_layer(&boot_hand_r, BOOT_HAND_R_X, BOOT_HAND_R_Y, BOOT_SKIN_COLOR);
  expect_layer(&boot_hand_r_shadow, BOOT_HAND_R_SHADOW_X, BOOT_HAND_R_SHADOW_Y, BOOT_SHADOW_COLOR);
  check_screen("colour hands");
  memlog("t1150 hands");

  SHOT_AT(1200);
  // 40 ms into the 60 ms cross-fade: hands 85/255, clasp 170/255, both visible.
  assert(!hidden(hand_l) && !hidden(hand_l_shadow) && !hidden(hand_r) && !hidden(hand_r_shadow));
  assert(!hidden(clasp) && !hidden(clasp_shadow));
  assert(lv_obj_get_style_opa(hand_l, 0) == 85 && lv_obj_get_style_opa(hand_r, 0) == 85);
  assert(lv_obj_get_style_opa(hand_l_shadow, 0) == 85 && lv_obj_get_style_opa(hand_r_shadow, 0) == 85);
  assert(lv_obj_get_style_opa(clasp, 0) == 170 && lv_obj_get_style_opa(clasp_shadow, 0) == 170);
  assert(hidden(logo) && hidden(tagline));
  memlog("t1200 crossfade");

  SHOT_AT(1260);
  assert(hidden(hand_l) && hidden(hand_l_shadow) && hidden(hand_r) && hidden(hand_r_shadow));
  assert(!hidden(clasp) && !hidden(clasp_shadow));
  assert(lv_obj_get_style_opa(clasp, 0) == LV_OPA_COVER && lv_obj_get_style_opa(clasp_shadow, 0) == LV_OPA_COVER);
  assert(lv_obj_get_x(clasp) == BOOT_CLASP_X && lv_obj_get_y(clasp) == BOOT_CLASP_Y);
  assert(lv_obj_get_x(clasp_shadow) == BOOT_CLASP_SHADOW_X && lv_obj_get_y(clasp_shadow) == BOOT_CLASP_SHADOW_Y);
  assert(hidden(logo) && hidden(tagline));
  expect_reset();
  expect_layer(&boot_clasp, BOOT_CLASP_X, BOOT_CLASP_Y, BOOT_SKIN_COLOR);
  expect_layer(&boot_clasp_shadow, BOOT_CLASP_SHADOW_X, BOOT_CLASP_SHADOW_Y, BOOT_SHADOW_COLOR);
  check_screen("skin + shadow clasp");

  SHOT_AT(1500);
  assert(!hidden(clasp) && hidden(logo) && hidden(tagline));
  assert(lv_obj_get_style_opa(clasp, 0) == LV_OPA_COVER);

  SHOT_AT(1900);
  // Wordmark fade (1700-2130 ms) is in progress and settles upward by 6 px.
  assert(!hidden(logo) && hidden(tagline));
  assert(lv_obj_get_style_opa(logo, 0) > 0 && lv_obj_get_style_opa(logo, 0) < LV_OPA_COVER);
  assert(lv_obj_get_x(logo) == BOOT_LOGO_X);
  assert(lv_obj_get_y(logo) >= BOOT_LOGO_Y && lv_obj_get_y(logo) <= BOOT_LOGO_Y + 6);

  SHOT_AT(2250);
  assert(!hidden(logo) && !hidden(tagline));
  assert(lv_obj_get_style_opa(logo, 0) == LV_OPA_COVER);
  assert(lv_obj_get_y(logo) == BOOT_LOGO_Y);
  assert(lv_obj_get_style_opa(tagline, 0) > 0 && lv_obj_get_style_opa(tagline, 0) < LV_OPA_COVER);
  assert(lv_obj_get_x(tagline) == BOOT_TAGLINE_X && lv_obj_get_y(tagline) == BOOT_TAGLINE_Y);

  SHOT_AT(2600);
  assert(!hidden(clasp) && !hidden(clasp_shadow) && !hidden(logo) && !hidden(tagline));
  assert(lv_obj_get_style_opa(tagline, 0) == LV_OPA_COVER);
  expect_reset();
  expect_layer(&boot_clasp, BOOT_CLASP_X, BOOT_CLASP_Y, BOOT_SKIN_COLOR);
  expect_layer(&boot_clasp_shadow, BOOT_CLASP_SHADOW_X, BOOT_CLASP_SHADOW_Y, BOOT_SHADOW_COLOR);
  expect_layer(&boot_logo, BOOT_LOGO_X, BOOT_LOGO_Y, BOOT_LOGO_COLOR);
  expect_layer(&boot_tagline, BOOT_TAGLINE_X, BOOT_TAGLINE_Y, BOOT_TAGLINE_COLOR);
  check_screen("settled brand frame");

  SHOT_AT(3200);
  assert(shot == 12);
  // The 3.2 s frame is held; the timer stops and the screen no longer changes.
  uint16_t held[W * H];
  memcpy(held, screen, sizeof held);
  step(200);
  assert(memcmp(held, screen, sizeof held) == 0);

  // Reopening after the XiaoZhi page exists keeps the overlay on top and clean.
  xz_view_t view = {.phase = XZ_BOOT};
  ui_xiaozhi_open(&view, NULL);
  step(33);
  white_corners();
  ui_boot_close();
  ui_boot_close();
  ui_xiaozhi_close();
  step(40);
  assert(lv_screen_active() == home && lv_obj_get_child_count(lv_layer_top()) == before);
  assert(lv_obj_get_style_opa_layered(home, 0) == LV_OPA_COVER && home_draws > home_before);

  // 100 complete/interrupted overlay lifetimes: no LVGL heap growth or leak.
  lv_mem_monitor_t initial, last;
  lv_mem_monitor(&initial);
  for (unsigned cycle = 0; cycle < 100; cycle++) {
    assert(ui_boot_open());
    step(33);
    assert(ui_boot_drawn());
    step(cycle % 2 ? 90 : 3000);
    white_corners();
    ui_boot_close();
    step(40);
    assert(lv_mem_test() == LV_RESULT_OK);
  }
  lv_mem_monitor(&last);
  /* No live block may grow; only an 8-byte allocator split is tolerated. */
  assert(initial.used_cnt == last.used_cnt && last.free_size + 64 >= initial.free_size);
  printf("Nokia colour-lite boot: 8 Flash A4 masks (hand+clasp skin/shadow), 12-frame "
         "timeline, exact colour-hand/clasp/final composites, 100 interrupted/completed "
         "lifetimes; LVGL peak %u bytes.\n",
         (unsigned)last.max_used);
  return 0;
}
