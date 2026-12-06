#include "presentation/ui_boot.h"
#include "lvgl.h"
#include <string.h>
#include "boot_nokia_art.inc"
#ifdef ESP_PLATFORM
#include "esp_log.h"
#endif

/* Colour-lite Nokia-style power-on storyboard, 3.2 s on a white background:
 *   0-100 ms      white
 *   100-1150 ms   adult left hand slides in from the left edge (ease-out cubic)
 *   190-1150 ms   child right hand slides in from the right edge, ends together
 *   1160-1220 ms  60 ms cross-fade: hand masks 255->0 while the clasp masks
 *                 0->255; the clasp layers are the last hand children so they
 *                 cover the fading hands instead of leaving a ghost
 *   1700-2130 ms  NOKIA wordmark fades in and settles upward by 6 px
 *   2030-2460 ms  CONNECTING PEOPLE fades in
 *   2460-3200 ms  hold; the timer pauses and the overlay keeps the brand frame
 * Eight Flash-mapped A4 masks are used.  Every hand and the clasp is a
 * calibrated skin base plus a shadow mask stacked immediately above it, so the
 * entering hands are already in colour and the cross-fade never changes tint.
 * A frame change is only a position and opacity write, so this module keeps no
 * decoded frame buffer and performs no per-frame heap allocation. */
#define BOOT_ANIM_MS 3200u
#define HAND_L_IN_START_MS 100u
#define HAND_L_IN_MS 1050u /* arrives at 1150 ms */
#define HAND_R_IN_START_MS 190u
#define HAND_R_IN_MS 960u /* arrives at 1150 ms */
#define CROSS_START_MS 1160u
#define CROSS_MS 60u
#define LOGO_START_MS 1700u
#define LOGO_MS 430u
#define LOGO_SLIDE_PX 6
#define TAGLINE_START_MS 2030u
#define TAGLINE_MS 430u
#define HAND_L_START_X (-(int)BOOT_HAND_L_W + BOOT_HAND_L_X) /* -154 */
#define HAND_R_START_X (BOOT_CANVAS_W + 2)                   /* 242 */

static struct {
  lv_obj_t *root, *hand_l, *hand_l_shadow, *hand_r, *hand_r_shadow, *clasp,
      *clasp_shadow, *logo, *tagline, *covered;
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

/* Cubic ease-out in 1/1024 units: 0 at the start, 1024 once fully arrived.
 * The extra precision keeps the final settle smooth for long slow-out moves. */
static unsigned ease_out(unsigned age, unsigned start, unsigned span) {
  if (age <= start) return 0;
  unsigned elapsed = age - start;
  if (elapsed >= span) return 1024;
  unsigned progress = elapsed * 1024u / span;
  unsigned inverse = 1024u - progress;
  return 1024u - (inverse * inverse * inverse) / 1048576u;
}

static int slide(int from, int to, unsigned eased) {
  return from + (to - from) * (int)eased / 1024;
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
  // Hands slide in from just off-screen and meet in the middle at 1150 ms.
  // Each shadow layer is glued to its base so the hand stays in colour.
  int hand_l_x = slide(HAND_L_START_X, BOOT_HAND_L_X,
                       ease_out(age, HAND_L_IN_START_MS, HAND_L_IN_MS));
  int hand_r_x = slide(HAND_R_START_X, BOOT_HAND_R_X,
                       ease_out(age, HAND_R_IN_START_MS, HAND_R_IN_MS));
  lv_obj_set_pos(B.hand_l, hand_l_x, BOOT_HAND_L_Y);
  lv_obj_set_pos(B.hand_l_shadow, hand_l_x, BOOT_HAND_L_SHADOW_Y);
  lv_obj_set_pos(B.hand_r, hand_r_x, BOOT_HAND_R_Y);
  lv_obj_set_pos(B.hand_r_shadow, hand_r_x, BOOT_HAND_R_SHADOW_Y);
  // 60 ms cross-fade to the clasp at 1160-1220 ms. Both layers of each hand and
  // both clasp layers share one opacity so base and shadow always fade together.
  lv_opa_t hands = LV_OPA_COVER;
  lv_opa_t clasp = LV_OPA_TRANSP;
  if (age >= CROSS_START_MS) {
    unsigned crossed = age - CROSS_START_MS;
    if (crossed >= CROSS_MS) {
      hands = LV_OPA_TRANSP;
      clasp = LV_OPA_COVER;
    } else {
      clasp = (lv_opa_t)(crossed * 255u / CROSS_MS);
      hands = (lv_opa_t)(255u - clasp);
    }
  }
  lv_obj_set_style_opa(B.hand_l, hands, 0);
  lv_obj_set_style_opa(B.hand_l_shadow, hands, 0);
  lv_obj_set_style_opa(B.hand_r, hands, 0);
  lv_obj_set_style_opa(B.hand_r_shadow, hands, 0);
  set_visible(B.hand_l, hands != LV_OPA_TRANSP);
  set_visible(B.hand_l_shadow, hands != LV_OPA_TRANSP);
  set_visible(B.hand_r, hands != LV_OPA_TRANSP);
  set_visible(B.hand_r_shadow, hands != LV_OPA_TRANSP);
  lv_obj_set_style_opa(B.clasp, clasp, 0);
  lv_obj_set_style_opa(B.clasp_shadow, clasp, 0);
  set_visible(B.clasp, clasp != LV_OPA_TRANSP);
  set_visible(B.clasp_shadow, clasp != LV_OPA_TRANSP);
  // Wordmark, then tagline. The wordmark settles upward while it fades in.
  lv_opa_t logo = fade_in(age, LOGO_START_MS, LOGO_MS);
  if (logo == LV_OPA_TRANSP) {
    set_visible(B.logo, false);
  } else {
    unsigned progress = age - LOGO_START_MS;
    if (progress > LOGO_MS) progress = LOGO_MS;
    int logo_y = BOOT_LOGO_Y + (int)((LOGO_MS - progress) * LOGO_SLIDE_PX / LOGO_MS);
    lv_obj_set_pos(B.logo, BOOT_LOGO_X, logo_y);
    lv_obj_set_style_opa(B.logo, logo, 0);
    set_visible(B.logo, true);
  }
  lv_opa_t tagline = fade_in(age, TAGLINE_START_MS, TAGLINE_MS);
  if (tagline == LV_OPA_TRANSP) {
    set_visible(B.tagline, false);
  } else {
    lv_obj_set_pos(B.tagline, BOOT_TAGLINE_X, BOOT_TAGLINE_Y);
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
  lv_obj_set_size(B.root, BOOT_CANVAS_W, BOOT_CANVAS_H);
  lv_obj_set_style_bg_color(B.root, lv_color_hex(0xFFFFFF), 0);
  lv_obj_set_style_bg_opa(B.root, LV_OPA_COVER, 0);
  lv_obj_remove_flag(B.root, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(B.root, drawn, LV_EVENT_DRAW_POST, NULL);
  // Creation order is the draw order: hand base+shadow pairs, clasp base+shadow,
  // brand. Each shadow sits directly on its base so the two layers move, fade
  // and cross-fade together as one coloured hand.
  B.hand_l = make_tinted_image(B.root, &boot_hand_l, BOOT_SKIN_COLOR);
  B.hand_l_shadow = make_tinted_image(B.root, &boot_hand_l_shadow, BOOT_SHADOW_COLOR);
  B.hand_r = make_tinted_image(B.root, &boot_hand_r, BOOT_SKIN_COLOR);
  B.hand_r_shadow = make_tinted_image(B.root, &boot_hand_r_shadow, BOOT_SHADOW_COLOR);
  B.clasp = make_tinted_image(B.root, &boot_clasp, BOOT_SKIN_COLOR);
  B.clasp_shadow = make_tinted_image(B.root, &boot_clasp_shadow, BOOT_SHADOW_COLOR);
  B.logo = make_tinted_image(B.root, &boot_logo, BOOT_LOGO_COLOR);
  B.tagline = make_tinted_image(B.root, &boot_tagline, BOOT_TAGLINE_COLOR);
  if (!B.hand_l || !B.hand_l_shadow || !B.hand_r || !B.hand_r_shadow || !B.clasp ||
      !B.clasp_shadow || !B.logo || !B.tagline) {
    ui_boot_close();
    return false;
  }
  lv_obj_set_pos(B.hand_l, HAND_L_START_X, BOOT_HAND_L_Y);
  lv_obj_set_pos(B.hand_l_shadow, HAND_L_START_X, BOOT_HAND_L_SHADOW_Y);
  lv_obj_set_pos(B.hand_r, HAND_R_START_X, BOOT_HAND_R_Y);
  lv_obj_set_pos(B.hand_r_shadow, HAND_R_START_X, BOOT_HAND_R_SHADOW_Y);
  lv_obj_set_pos(B.clasp, BOOT_CLASP_X, BOOT_CLASP_Y);
  lv_obj_set_pos(B.clasp_shadow, BOOT_CLASP_SHADOW_X, BOOT_CLASP_SHADOW_Y);
  lv_obj_set_pos(B.logo, BOOT_LOGO_X, BOOT_LOGO_Y + LOGO_SLIDE_PX);
  lv_obj_set_pos(B.tagline, BOOT_TAGLINE_X, BOOT_TAGLINE_Y);
  set_visible(B.clasp, false);
  set_visible(B.clasp_shadow, false);
  set_visible(B.logo, false);
  set_visible(B.tagline, false);
  // LVGL draws the active screen before the top layer even if it is covered.
  // Avoid repeatedly decoding/rendering the hidden legacy home under the boot
  // frame. OPA_LAYERED == 0 skips the entire subtree before any layer alloc.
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
