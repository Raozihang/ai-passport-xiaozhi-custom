#include "presentation/ui_skin.h"
#include "presentation/ui_theme.h"

static void scene_draw(lv_event_t *event) {
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_draw_rect_dsc_t d;
    lv_area_t a;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    // Sun (two concentric circles) with soft petals and clouds.
    d.bg_color = lv_color_hex(0xFFE2B6); d.bg_opa = LV_OPA_80; d.radius = LV_RADIUS_CIRCLE;
    a = (lv_area_t){178, 28, 223, 73}; lv_draw_rect(layer, &d, &a);
    d.bg_color = lv_color_hex(0xFFEDC9); d.bg_opa = LV_OPA_90;
    a = (lv_area_t){186, 36, 215, 65}; lv_draw_rect(layer, &d, &a);
    d.bg_color = lv_color_hex(SKIN_WHITE); d.radius = 8;
    d.bg_opa = LV_OPA_70; a = (lv_area_t){26, 46, 79, 61}; lv_draw_rect(layer, &d, &a);
    d.bg_opa = LV_OPA_60; a = (lv_area_t){46, 38, 79, 52}; lv_draw_rect(layer, &d, &a);
    d.bg_opa = LV_OPA_50; a = (lv_area_t){18, 58, 47, 70}; lv_draw_rect(layer, &d, &a);
    a = (lv_area_t){148, 86, 191, 99}; lv_draw_rect(layer, &d, &a);
    d.bg_opa = LV_OPA_40; a = (lv_area_t){190, 78, 215, 89}; lv_draw_rect(layer, &d, &a);
    d.radius = 3; d.bg_color = lv_color_hex(SKIN_PINK);
    d.bg_opa = LV_OPA_60; a = (lv_area_t){22, 108, 30, 112}; lv_draw_rect(layer, &d, &a);
    d.bg_opa = LV_OPA_50; a = (lv_area_t){206, 122, 213, 125}; lv_draw_rect(layer, &d, &a);
    a = (lv_area_t){34, 168, 40, 171}; lv_draw_rect(layer, &d, &a);
    d.bg_opa = LV_OPA_40; a = (lv_area_t){214, 186, 221, 189}; lv_draw_rect(layer, &d, &a);
}

lv_obj_t *ui_skin_screen(void) {
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_remove_style_all(screen);
    lv_obj_set_size(screen, 240, 320);
    lv_obj_set_style_bg_color(screen, lv_color_hex(SKIN_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(screen, lv_color_hex(SKIN_BG_BOTTOM), 0);
    lv_obj_set_style_bg_grad_dir(screen, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(screen, lv_color_hex(SKIN_INK), 0);
    lv_obj_set_style_text_font(screen, &ui_font_body, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    // Scene ornaments are painted, not created as objects: zero heap per shape.
    lv_obj_add_event_cb(screen, scene_draw, LV_EVENT_DRAW_MAIN, NULL);
    return screen;
}

lv_obj_t *ui_skin_card(lv_obj_t *parent, int x, int y, int w, int h,
                       uint32_t color, lv_opa_t opa, int radius) {
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_remove_style_all(card);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, w, h);
    lv_obj_set_style_radius(card, radius, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(card, opa, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(SKIN_DRESS_EDGE), 0);
    lv_obj_set_style_border_opa(card, LV_OPA_70, 0);
    lv_obj_set_style_shadow_width(card, 8, 0);
    lv_obj_set_style_shadow_color(card, lv_color_hex(0x000000), 0);
    lv_obj_set_style_shadow_opa(card, LV_OPA_20, 0);
    lv_obj_set_style_shadow_ofs_y(card, 2, 0);
    lv_obj_set_style_shadow_spread(card, 0, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

lv_obj_t *ui_skin_text(lv_obj_t *parent, const char *text, int x, int y, int w,
                       const lv_font_t *font, uint32_t color) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, w);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_label_set_text(label, text);
    return label;
}

lv_obj_t *ui_skin_chip(lv_obj_t *parent, int x, int y, int w, int h,
                       uint32_t fill, uint32_t border, bool focused) {
    lv_obj_t *chip = lv_obj_create(parent);
    lv_obj_remove_style_all(chip);
    lv_obj_set_pos(chip, x, y);
    lv_obj_set_size(chip, w, h);
    lv_obj_set_style_radius(chip, SKIN_RADIUS_CHIP, 0);
    lv_obj_set_style_bg_color(chip, lv_color_hex(focused ? SKIN_PINK_SOFT : fill), 0);
    lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(chip, focused ? 2 : 1, 0);
    lv_obj_set_style_border_color(chip, lv_color_hex(focused ? SKIN_PINK_DEEP : border), 0);
    lv_obj_remove_flag(chip, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return chip;
}
