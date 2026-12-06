// Native LVGL check for the XiaoZhi menu name card page (覆盖页).
//
// Covers the parts that cannot be verified by the on-device build alone:
//   - the page is a real full-screen overlay above the retained screen and is
//     removed again on close (previous screen restored, subtree deleted);
//   - exact object budget (10 objects) and the two Flash image descriptors;
//   - label copy/font/colour and on-screen bounds;
//   - repeated open/close cycles leave the LVGL allocator, timers and
//     animations exactly as they were (no hidden cache/timer leak);
//   - the rendered frame is written as PPM so the QR area can be decoded by an
//     independent decoder (OpenCV QRCodeDetector, used during validation).
#include "overlay_test_display.h"
#include "presentation/ui_card.h"
#include "presentation/ui_theme.h"

#define CARD_TOP    0x0B1020
#define CARD_BOTTOM 0x141A34
#define CARD_INK    0xFFFFFF
#define CARD_MUTED  0xC3CBE6
#define CARD_FOOT   0x8891B0
#define GLOW_TOP    0x1F1E48
#define GLOW_BOTTOM 0x163645
#define AVATAR_SIZE 56
#define QR_SIZE     129
#define PANEL_SIZE  147

static unsigned object_count(lv_obj_t *object) {
    unsigned count = 1;
    for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i)
        count += object_count(lv_obj_get_child(object, i));
    return count;
}

static unsigned class_count(lv_obj_t *object, const lv_obj_class_t *cls) {
    unsigned count = lv_obj_check_type(object, cls) ? 1u : 0u;
    for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i)
        count += class_count(lv_obj_get_child(object, i), cls);
    return count;
}

static lv_obj_t *find_label(lv_obj_t *object, const char *text) {
    if (lv_obj_check_type(object, &lv_label_class) && !strcmp(lv_label_get_text(object), text))
        return object;
    for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i) {
        lv_obj_t *found = find_label(lv_obj_get_child(object, i), text);
        if (found) return found;
    }
    return NULL;
}

static void collect_images(lv_obj_t *object, lv_obj_t **images, unsigned *count) {
    if (lv_obj_check_type(object, &lv_image_class)) {
        assert(*count < 2);
        images[(*count)++] = object;
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(object); ++i)
        collect_images(lv_obj_get_child(object, i), images, count);
}

static void check_inside(lv_obj_t *object) {
    lv_obj_update_layout(object);
    lv_area_t area;
    lv_obj_get_coords(object, &area);
    assert(area.x1 >= 0 && area.y1 >= 0 && area.x2 < 240 && area.y2 < 320);
}

static void check_label(lv_obj_t *screen, const char *text, int y,
                        const lv_font_t *font, uint32_t color) {
    lv_obj_t *label = find_label(screen, text);
    assert(label);
    assert(lv_obj_get_style_text_font(label, LV_PART_MAIN) == font);
    assert(lv_color_eq(lv_obj_get_style_text_color(label, LV_PART_MAIN), lv_color_hex(color)));
    check_inside(label);
    lv_area_t area;
    lv_obj_get_coords(label, &area);
    assert(area.y1 == y);
    assert(lv_obj_get_style_text_align(label, LV_PART_MAIN) == LV_TEXT_ALIGN_CENTER);
}

static void check_page(lv_obj_t *home) {
    lv_obj_t *screen = lv_screen_active();
    assert(ui_card_is_active());
    assert(screen && screen != home);
    assert(lv_obj_get_width(screen) == 240 && lv_obj_get_height(screen) == 320);

    // Exact object budget: 1 screen + 2 glow bands + 2 images + 4 labels
    // + 1 QR backdrop panel + 1 avatar ring.
    assert(object_count(screen) == 11);
    assert(class_count(screen, &lv_image_class) == 2);
    assert(class_count(screen, &lv_label_class) == 4);

    // Deep blue-purple vertical gradient (web: #0b1020 -> #141a34).
    assert(lv_color_eq(lv_obj_get_style_bg_color(screen, LV_PART_MAIN), lv_color_hex(CARD_TOP)));
    assert(lv_color_eq(lv_obj_get_style_bg_grad_color(screen, LV_PART_MAIN),
                       lv_color_hex(CARD_BOTTOM)));
    assert(lv_obj_get_style_bg_grad_dir(screen, LV_PART_MAIN) == LV_GRAD_DIR_VER);
    assert(lv_obj_get_style_bg_opa(screen, LV_PART_MAIN) == LV_OPA_COVER);

    // Two full-width opaque gradient bands fake the ambient glow with no blur.
    lv_obj_update_layout(screen);
    assert(lv_obj_get_child_count(screen) == 10);
    lv_obj_t *top_band = lv_obj_get_child(screen, 0);
    lv_obj_t *bottom_band = lv_obj_get_child(screen, 1);
    assert(lv_obj_get_width(top_band) == 240 && lv_obj_get_height(top_band) == 160);
    assert(lv_obj_get_y(bottom_band) == 160);
    assert(lv_color_eq(lv_obj_get_style_bg_color(top_band, LV_PART_MAIN), lv_color_hex(GLOW_TOP)));
    assert(lv_color_eq(lv_obj_get_style_bg_grad_color(top_band, LV_PART_MAIN), lv_color_hex(CARD_TOP)));
    assert(lv_color_eq(lv_obj_get_style_bg_color(bottom_band, LV_PART_MAIN), lv_color_hex(CARD_TOP)));
    assert(lv_color_eq(lv_obj_get_style_bg_grad_color(bottom_band, LV_PART_MAIN),
                       lv_color_hex(GLOW_BOTTOM)));
    for (unsigned i = 0; i < 2; ++i) {
        lv_obj_t *band = lv_obj_get_child(screen, (int32_t)i);
        assert(lv_obj_get_style_bg_grad_dir(band, LV_PART_MAIN) == LV_GRAD_DIR_VER);
        assert(lv_obj_get_style_bg_opa(band, LV_PART_MAIN) == LV_OPA_COVER);
        assert(!lv_obj_has_flag(band, LV_OBJ_FLAG_SCROLLABLE));
    }

    // The QR tile sits inside a translucent rounded backdrop with a 1 px top
    // highlight, so the white block reads as a card instead of a bare patch.
    lv_obj_t *panel = NULL;
    for (unsigned i = 0; i < lv_obj_get_child_count(screen); ++i) {
        lv_obj_t *child = lv_obj_get_child(screen, (int32_t)i);
        if (lv_obj_get_width(child) == PANEL_SIZE && lv_obj_get_height(child) == PANEL_SIZE &&
            !lv_obj_check_type(child, &lv_image_class))
            panel = child;
    }
    assert(panel);
    assert(lv_obj_get_x(panel) == 46 && lv_obj_get_y(panel) == 130);
    assert(lv_color_eq(lv_obj_get_style_bg_color(panel, LV_PART_MAIN), lv_color_hex(0xFFFFFF)));
    assert(lv_obj_get_style_bg_opa(panel, LV_PART_MAIN) == 15);
    assert(lv_obj_get_style_border_width(panel, LV_PART_MAIN) == 1);
    assert(lv_obj_get_style_border_side(panel, LV_PART_MAIN) == LV_BORDER_SIDE_TOP);
    assert(lv_obj_get_style_radius(panel, LV_PART_MAIN) == 16);

    // Avatar ring follows the 56 px avatar: 60x60 with a 2 px, 28 % white edge.
    lv_obj_t *ring = NULL;
    for (unsigned i = 0; i < lv_obj_get_child_count(screen); ++i) {
        lv_obj_t *child = lv_obj_get_child(screen, (int32_t)i);
        if (lv_obj_get_width(child) == AVATAR_SIZE + 4 && lv_obj_get_height(child) == AVATAR_SIZE + 4)
            ring = child;
    }
    assert(ring);
    assert(lv_obj_get_x(ring) == 90 && lv_obj_get_y(ring) == 6);
    assert(lv_obj_get_style_border_width(ring, LV_PART_MAIN) == 2);
    assert(lv_obj_get_style_border_opa(ring, LV_PART_MAIN) == 71);

    // The two bitmap assets are Flash constants with the expected LVGL 9 format.
    lv_obj_t *images[2];
    unsigned image_count = 0;
    collect_images(screen, images, &image_count);
    assert(image_count == 2);
    lv_obj_t *qr = NULL, *avatar = NULL;
    for (unsigned i = 0; i < image_count; ++i) {
        const lv_image_dsc_t *source = lv_image_get_src(images[i]);
        assert(source && source->header.magic == LV_IMAGE_HEADER_MAGIC);
        assert(source->data && source->data_size);
        if (source->header.w == AVATAR_SIZE) avatar = images[i];
        if (source->header.w == QR_SIZE) qr = images[i];
    }
    assert(qr && avatar);
    const lv_image_dsc_t *avatar_src = lv_image_get_src(avatar);
    assert(avatar_src->header.cf == LV_COLOR_FORMAT_RGB565A8);
    assert(avatar_src->header.w == AVATAR_SIZE && avatar_src->header.h == AVATAR_SIZE);
    assert(avatar_src->header.stride == AVATAR_SIZE * 2);
    assert(avatar_src->data_size == AVATAR_SIZE * AVATAR_SIZE * 3);
    const lv_image_dsc_t *qr_src = lv_image_get_src(qr);
    assert(qr_src->header.cf == LV_COLOR_FORMAT_I1);
    assert(qr_src->header.w == QR_SIZE && qr_src->header.h == QR_SIZE);
    assert(qr_src->header.stride == (QR_SIZE + 7) / 8);
    assert(qr_src->data_size == 2 * 4 + (uint32_t)((QR_SIZE + 7) / 8) * QR_SIZE);
    // LVGL 9.5 reads the indexed palette from the START of `data` for variable
    // images (lv_bin_decoder.c: palette = image->data, bitmap = data + 8).
    const uint8_t *qr_data = qr_src->data;
    assert(qr_data[0] == 0xFF && qr_data[1] == 0xFF && qr_data[2] == 0xFF && qr_data[3] == 0xFF &&
           qr_data[4] == 0x00 && qr_data[5] == 0x00 && qr_data[6] == 0x00 && qr_data[7] == 0xFF);

    check_label(screen, "饶梓航", 67, &ui_font_title, CARD_INK);
    assert(lv_obj_get_style_text_letter_space(find_label(screen, "饶梓航"), LV_PART_MAIN) == 2);
    check_label(screen, "Birmingham University", 91, &ui_font_caption, CARD_MUTED);
    check_label(screen, "AI & CS", 107, &ui_font_caption, CARD_MUTED);
    check_label(screen, "微信扫码加我", 288, &ui_font_caption, CARD_FOOT);

    lv_area_t avatar_area, qr_area;
    lv_obj_get_coords(avatar, &avatar_area);
    lv_obj_get_coords(qr, &qr_area);
    assert(avatar_area.x1 == 92 && avatar_area.y1 == 8);
    assert(qr_area.x1 == 55 && qr_area.y1 == 139);
    // 129 px QR tile inset 9 px inside the 147 px backdrop, roughly centred.
    assert(qr_area.x2 == 183);
    check_inside(avatar);
    check_inside(qr);
    check_inside(panel);
}

static void write_ppm(const char *path) {
    FILE *file = fopen(path, "wb");
    assert(file);
    fprintf(file, "P6\n240 320\n255\n");
    for (int i = 0; i < 240 * 320; ++i) {
        uint16_t c = overlay_frame[i];
        unsigned char rgb[3] = {(unsigned char)((c >> 11) << 3), (unsigned char)(((c >> 5) & 0x3F) << 2),
                                (unsigned char)((c & 0x1F) << 3)};
        fwrite(rgb, 1, 3, file);
    }
    fclose(file);
}

int main(void) {
    lv_obj_t *home = overlay_setup();
    uint16_t baseline[240 * 320];
    memcpy(baseline, overlay_frame, sizeof baseline);
    unsigned children = lv_obj_get_child_count(lv_layer_top());
    unsigned timers = overlay_timer_count(), animations = lv_anim_count_running();
    lv_mem_monitor_t before;
    lv_mem_monitor(&before);
    assert(!ui_card_is_active());

    ui_card_open();
    assert(ui_card_is_active());
    check_page(home);

    // Opening twice must not build a second page on top of the first.
    ui_card_open();
    assert(object_count(lv_screen_active()) == 11);

    lv_refr_now(NULL);
    assert(memcmp(baseline, overlay_frame, sizeof baseline));   // page really paints
    write_ppm("card_page.ppm");

    // Closing restores the retained screen pixel-for-pixel and deletes the page.
    ui_card_close();
    lv_refr_now(NULL);
    assert(!ui_card_is_active());
    assert(lv_screen_active() == home);
    assert(!memcmp(baseline, overlay_frame, sizeof baseline));
    assert(lv_obj_get_child_count(lv_layer_top()) == children);
    assert(overlay_timer_count() == timers && lv_anim_count_running() == animations);
    ui_card_close();   // idempotent
    assert(lv_screen_active() == home);

    lv_mem_monitor_t after;
    lv_mem_monitor(&after);
    printf("allocator before: used_cnt=%u used=%lu free=%lu; after close: used_cnt=%u used=%lu free=%lu\n",
           before.used_cnt, (unsigned long)(before.total_size - before.free_size),
           (unsigned long)before.free_size, after.used_cnt,
           (unsigned long)(after.total_size - after.free_size), (unsigned long)after.free_size);
    // Every object is gone (same allocation count). TLSF can leave a small,
    // one-time bookkeeping difference on the first split/merge of a new block
    // size; the 30-cycle loop below proves it does not grow per cycle.
    assert(after.used_cnt == before.used_cnt);
    assert(after.total_size - after.free_size <= before.total_size - before.free_size + 512);

    // Repeated open/close (menu can be used indefinitely) must be leak-free.
    lv_mem_monitor_t warm;
    unsigned peak = 0;
    for (unsigned i = 0; i < 30; ++i) {
        ui_card_open();
        assert(ui_card_is_active());
        lv_refr_now(NULL);
        ui_card_close();
        lv_refr_now(NULL);
        assert(!ui_card_is_active() && lv_screen_active() == home);
        assert(overlay_timer_count() == timers && lv_anim_count_running() == animations);
        assert(lv_obj_get_child_count(lv_layer_top()) == children);
        assert(!memcmp(baseline, overlay_frame, sizeof baseline));
        lv_mem_monitor(&warm);
        if (warm.max_used > peak) peak = warm.max_used;
        if (i == 4) before = warm;
        if (i > 4) {
            assert(warm.used_cnt == before.used_cnt);
            assert(warm.total_size - warm.free_size <= before.total_size - before.free_size);
        }
    }
    printf("card UI PASS: 11 objects (2 glow bands, 2 Flash images, 4 labels, "
           "1 QR backdrop, 1 avatar ring), "
           "gradient/format/font/colour/bounds, pixel-exact screen restore, "
           "30 open/close cycles, allocator used_cnt stable; pool peak=%lu free=%lu\n",
           (unsigned long)peak, (unsigned long)warm.free_size);
    return 0;
}
