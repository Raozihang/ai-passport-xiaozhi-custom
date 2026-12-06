#include "presentation/ui_boot.h"
#include "lvgl.h"
#include <string.h>
#include "boot_nokia_art.inc"
#ifdef ESP_PLATFORM
#include "esp_log.h"
#endif

/* Self-drawn Nokia-style power-on storyboard, 12 frames over 2.6 s:
 *   120-1050 ms  two forearms slide in from the screen edges (ease-out)
 *   1050-1200 ms clasped hands fade in at the centre
 *   1400-1700 ms hands fade out
 *   1700-2000 ms NOKIA wordmark fades in (with a small upward settle)
 *   2000-2250 ms CONNECTING PEOPLE tagline fades in
 *   2250-2600 ms settled; the timer pauses and the overlay keeps the final
 *               brand frame until the real page is ready.
 * Only five Flash-mapped A4 masks are used, so a frame change costs a position
 * and opacity write; there is no decoded frame buffer, no heap allocation per
 * frame and no full-screen animation cache. */
#define BOOT_ANIM_MS 2600u
#define ARM_START_MS 120u
#define ARM_MOVE_MS 930u
#define GRIP_START_MS (ARM_START_MS + ARM_MOVE_MS) /* 1050 ms */
#define GRIP_FADE_MS 150u
#define GRIP_RISE_MS 150u
#define HAND_FADE_START_MS 1400u
#define HAND_FADE_MS 300u
#define LOGO_START_MS 1700u
#define LOGO_FADE_MS 300u
#define LOGO_SLIDE_PX 16
#define TAGLINE_START_MS 2000u
#define TAGLINE_FADE_MS 250u
#define SCREEN_W 240
#define SCREEN_H 320
#define ARM_Y 183
#define ARM_REST_L 24
#define ARM_REST_R (SCREEN_W - BOOT_ARM_W - ARM_REST_L) /* 120 */
#define GRIP_X ((SCREEN_W - BOOT_GRIP_W) / 2)
#define GRIP_Y ((SCREEN_H - BOOT_GRIP_H) / 2 + 40) /* 168 */
#define LOGO_X ((SCREEN_W - BOOT_LOGO_W) / 2)
#define LOGO_Y ((SCREEN_H - BOOT_LOGO_H) / 2 - 14) /* 125 */
#define TAGLINE_X ((SCREEN_W - BOOT_TAGLINE_W) / 2)
#define TAGLINE_Y (LOGO_Y + BOOT_LOGO_H + 14) /* 181 */

static struct {
  lv_obj_t *root, *arm_l, *arm_r, *grip, *logo, *tagline, *covered;
  lv_timer_t *timer;
  uint32_t started, last_tick, slow_at;
  uint16_t ticks, max_gap;
  lv_opa_t covered_opa;
  bool drawn, covered_had_opa;
} B;

static void drawn(lv_event_t *event) {
  (void)event;
  if (!B.drawn) {
    B.drawn = true;
    B.started = B.last_tick = lv_tick_get();
  }
}

static lv_obj_t *make_tinted_image(lv_obj_t *parent, const lv_image_dsc_t *source,
                                   uint32_t color) {
  lv_obj_t *image = lv_image_create(parent);
  if (!image) return NULL;
  lv_image_set_src(image, source);
  lv_obj_set_style_image_recolor(image, lv_color_hex(color), 0);
  lv_obj_set_style_image_recolor_opa(image, LV_OPA_COVER, 0);
  return image;
}

static void set_visible(lv_obj_t *object, bool visible) {
  if (visible) lv_obj_remove_flag(object, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(object, LV_OBJ_FLAG_HIDDEN);
}

static lv_opa_t fade_in(unsigned age, unsigned start, unsigned span) {
  if (age <= start) return LV_OPA_TRANSP;
  if (age >= start + span) return LV_OPA_COVER;
  return (lv_opa_t)((age - start) * 255u / span);
}

static void tick(lv_timer_t *timer) {
  (void)timer;
  unsigned age = B.drawn ? lv_tick_elaps(B.started) : 0;
  if (B.drawn) {
    uint32_t gap = lv_tick_elaps(B.last_tick);
    if (gap > B.max_gap) {
      B.max_gap = (uint16_t)(gap > UINT16_MAX ? UINT16_MAX : gap);
      B.slow_at = age;
    }
    B.last_tick = lv_tick_get();
    B.ticks++;
  }
  // Forearms: quadratic ease-out from just off-screen to the centre.
  unsigned move_age = age > ARM_START_MS ? age - ARM_START_MS : 0;
  if (move_age > ARM_MOVE_MS) move_age = ARM_MOVE_MS;
  unsigned progress = move_age * 256u / ARM_MOVE_MS;
  unsigned eased = 256u - ((256u - progress) * (256u - progress)) / 256u;
  int arm_l = -(int)BOOT_ARM_W + (int)((BOOT_ARM_W + ARM_REST_L) * eased / 256u);
  int arm_r = SCREEN_W - (int)((SCREEN_W - ARM_REST_R) * eased / 256u);
  lv_obj_set_pos(B.arm_l, arm_l, ARM_Y);
  lv_obj_set_pos(B.arm_r, arm_r, ARM_Y);
  // Hands (forearms + clasp) fade out together after the handshake.
  lv_opa_t hands = LV_OPA_COVER;
  if (age > HAND_FADE_START_MS) {
    unsigned fade_age = age - HAND_FADE_START_MS;
    hands = fade_age >= HAND_FADE_MS ? LV_OPA_TRANSP
                                     : (lv_opa_t)(255u - fade_age * 255u / HAND_FADE_MS);
  }
  lv_obj_set_style_opa(B.arm_l, hands, 0);
  lv_obj_set_style_opa(B.arm_r, hands, 0);
  set_visible(B.arm_l, hands != LV_OPA_TRANSP);
  set_visible(B.arm_r, hands != LV_OPA_TRANSP);
  if (age >= GRIP_START_MS && hands != LV_OPA_TRANSP) {
    lv_opa_t grip = fade_in(age, GRIP_START_MS, GRIP_FADE_MS);
    if (grip > hands) grip = hands;
    // A short 4 px settle makes the clasp feel like it meets the hands.
    unsigned rise_age = age - GRIP_START_MS;
    if (rise_age > GRIP_RISE_MS) rise_age = GRIP_RISE_MS;
    int grip_y = GRIP_Y + (int)((GRIP_RISE_MS - rise_age) * 4u / GRIP_RISE_MS);
    lv_obj_set_pos(B.grip, GRIP_X, grip_y);
    lv_obj_set_style_opa(B.grip, grip, 0);
    set_visible(B.grip, true);
  } else {
    set_visible(B.grip, false);
  }
  // Wordmark, then tagline. The wordmark settles upward while it fades in.
  lv_opa_t logo = fade_in(age, LOGO_START_MS, LOGO_FADE_MS);
  if (logo == LV_OPA_TRANSP) {
    set_visible(B.logo, false);
  } else {
    unsigned logo_progress = age - LOGO_START_MS;
    if (logo_progress > LOGO_FADE_MS) logo_progress = LOGO_FADE_MS;
    int logo_y = LOGO_Y + (int)((LOGO_FADE_MS - logo_progress) * LOGO_SLIDE_PX / LOGO_FADE_MS);
    lv_obj_set_pos(B.logo, LOGO_X, logo_y);
    lv_obj_set_style_opa(B.logo, logo, 0);
    set_visible(B.logo, true);
  }
  lv_opa_t tagline = fade_in(age, TAGLINE_START_MS, TAGLINE_FADE_MS);
  if (tagline == LV_OPA_TRANSP) {
    set_visible(B.tagline, false);
  } else {
    lv_obj_set_style_opa(B.tagline, tagline, 0);
    set_visible(B.tagline, true);
  }
  if (age >= BOOT_ANIM_MS) {
    lv_timer_pause(B.timer);
#ifdef ESP_PLATFORM
    ESP_LOGI("boot_anim", "animation_done ticks=%u max_tick_gap_ms=%u slow_at_ms=%u",
             (unsigned)B.ticks, (unsigned)B.max_gap, (unsigned)B.slow_at);
#endif
  }
}

bool ui_boot_open(void) {
  if (B.root) return true;
  memset(&B, 0, sizeof B);
  B.root = lv_obj_create(lv_layer_top());
  if (!B.root) return false;
  lv_obj_remove_style_all(B.root);
  lv_obj_set_size(B.root, SCREEN_W, SCREEN_H);
  lv_obj_set_style_bg_color(B.root, lv_color_hex(0x000000), 0);
  lv_obj_set_style_bg_opa(B.root, LV_OPA_COVER, 0);
  lv_obj_remove_flag(B.root, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(B.root, drawn, LV_EVENT_DRAW_POST, NULL);
  B.arm_l = make_tinted_image(B.root, &boot_arm_l, BOOT_ARM_COLOR);
  B.arm_r = make_tinted_image(B.root, &boot_arm_r, BOOT_ARM_COLOR);
  B.grip = make_tinted_image(B.root, &boot_grip, BOOT_GRIP_COLOR);
  B.logo = make_tinted_image(B.root, &boot_logo, BOOT_LOGO_COLOR);
  B.tagline = make_tinted_image(B.root, &boot_tagline, BOOT_TAGLINE_COLOR);
  if (!B.arm_l || !B.arm_r || !B.grip || !B.logo || !B.tagline) {
    ui_boot_close();
    return false;
  }
  lv_obj_set_pos(B.arm_l, -BOOT_ARM_W, ARM_Y);
  lv_obj_set_pos(B.arm_r, SCREEN_W, ARM_Y);
  lv_obj_set_pos(B.grip, GRIP_X, GRIP_Y);
  lv_obj_set_pos(B.logo, LOGO_X, LOGO_Y);
  lv_obj_set_pos(B.tagline, TAGLINE_X, TAGLINE_Y);
  set_visible(B.grip, false);
  set_visible(B.logo, false);
  set_visible(B.tagline, false);
  // LVGL draws the active screen before the top layer even if it is covered.
  // Avoid repeatedly decoding/rendering the hidden legacy home under the logo.
  // OPA_LAYERED == 0 skips the entire subtree before any layer allocation.
  // Do not use HIDDEN on a screen: removing it touches a nonexistent parent.
  B.covered = lv_screen_active();
  lv_style_value_t previous;
  B.covered_had_opa = lv_obj_get_local_style_prop(B.covered, LV_STYLE_OPA_LAYERED, &previous, 0) == LV_STYLE_RES_FOUND;
  if (B.covered_had_opa) B.covered_opa = (lv_opa_t)previous.num;
  lv_obj_set_style_opa_layered(B.covered, LV_OPA_TRANSP, 0);
  B.timer = lv_timer_create(tick, 33, NULL);
  if (!B.timer) {
    ui_boot_close();
    return false;
  }
  tick(B.timer);
  return true;
}

bool ui_boot_drawn(void) { return B.root && B.drawn; }

void ui_boot_close(void) {
  if (B.timer) lv_timer_delete(B.timer);
  if (B.root) lv_obj_delete(B.root);
  if (B.covered && lv_obj_is_valid(B.covered)) {
    if (B.covered_had_opa) lv_obj_set_style_opa_layered(B.covered, B.covered_opa, 0);
    else lv_obj_remove_local_style_prop(B.covered, LV_STYLE_OPA_LAYERED, 0);
  }
  memset(&B, 0, sizeof B);
}
