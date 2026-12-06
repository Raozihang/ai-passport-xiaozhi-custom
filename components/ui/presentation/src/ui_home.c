// ui_home.c -- XiaoZhi ("小智") home for the XiaoZhi edition.
//
// Two full pages share one soft skin:
//   * heart page : the Wikipe-tan companion (layered A4 masks from the
//                  checked-in CC BY-SA 3.0 artwork, tinted at draw time, with
//                  idle / listening / thinking / talking expressions, a soft
//                  breathing drift), name plate, greeting bubble, status pill;
//   * app grid   : 4x3 grid with 11 entries, DOWN flips from the heart page,
//                  UP / long-OK flips back. The grid is painted, not built
//                  from objects, so the whole home costs a handful of objects.
// The heart page's OK enters the existing XiaoZhi voice page; expressions are
// a first step towards binding them to the live voice state in the next version.
// Settings/about are light pages owned here; everything else is opened by the
// app worker so the existing XiaoZhi/plays lifetimes stay untouched.
#include "presentation/ui_home.h"
#include "presentation/ui_skin.h"
#include "presentation/ui_theme.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define ITEM_COUNT 11
#define ITEM_COLS 4
#define ITEM_ROWS ((ITEM_COUNT + ITEM_COLS - 1) / ITEM_COLS)
enum { ITEM_XIAOZHI, ITEM_CARD, ITEM_VOCAB, ITEM_GAME, ITEM_RADIO,
       ITEM_MUSIC, ITEM_SETTINGS, ITEM_WEATHER, ITEM_ABOUT, ITEM_ADS, ITEM_TOOLS };
enum { PAGE_HEART = 0, PAGE_GRID = 1 };

static const char *const item_label[ITEM_COUNT] = {
    "对话", "名片", "单词", "游戏", "电台",
    "音乐", "设置", "天气", "关于", "热点", "工具"
};
static const char *const item_symbol[ITEM_COUNT] = {
    LV_SYMBOL_AUDIO, LV_SYMBOL_IMAGE, LV_SYMBOL_EDIT, LV_SYMBOL_PLAY,
    LV_SYMBOL_BARS, LV_SYMBOL_VOLUME_MAX, LV_SYMBOL_SETTINGS,
    LV_SYMBOL_TINT, LV_SYMBOL_LIST, LV_SYMBOL_WIFI, LV_SYMBOL_DIRECTORY
};
static const uint32_t item_fill[ITEM_COUNT] = {
    SKIN_BLUE_SOFT, SKIN_PINK_SOFT, SKIN_MINT, 0xFFF0C8,
    0xE9E2F8, 0xFFE6EE, 0xEDE8F5, 0xFFF3D6, SKIN_LAV_SOFT, SKIN_MINT,
    0xE3F0E8
};
static const uint32_t item_edge[ITEM_COUNT] = {
    SKIN_BLUE_DEEP, SKIN_PINK_DEEP, SKIN_MINT_DEEP, 0xD9A853,
    SKIN_LAV_DEEP, SKIN_PINK_DEEP, SKIN_LAV_DEEP, 0xD9A853, SKIN_MINT_DEEP,
    SKIN_MINT_DEEP, SKIN_MINT_DEEP
};
// XiaoZhi states used by the expression set: idle / listening / thinking /
// talking. UP cycles them on the heart page; the live voice view can drive the
// same states later without touching this file's art code.
static const char *const mood_text[4] = {
    "在呢，想聊点什么？",
    "我在听，慢慢说～",
    "让我想一想…",
    "小智正在说话…"
};
static const char *const mood_toast[4] = {
    "小智 · 待机", "小智 · 聆听", "小智 · 思考", "小智 · 说话"
};

static struct {
    lv_obj_t *screen, *grid;          // heart page, grid page
    lv_obj_t *char_canvas, *grid_canvas;
    // City-radio / my-music list page. One shared screen, built on first open;
    // the app supplies the catalog and pumps the playlist state.
    lv_obj_t *media, *media_canvas, *media_title, *media_footer;
    const char *const *media_items;
    unsigned media_count, media_selection, media_top, media_kind;
    media_state_t media_state;
    bool media_shown;
    lv_obj_t *time_lbl, *net_icon, *net_lbl;
    lv_obj_t *name_lbl, *bubble_lbl;
    lv_obj_t *art_eye_white, *art_eye_open, *art_eye_closed;
    lv_obj_t *art_mouth, *art_mouth_smile, *art_mouth_talk, *art_blush;
    ui_battery_icon_t battery;
    lv_timer_t *clock, *toast_timer;
    lv_obj_t *toast, *toast_lbl;
    lv_obj_t *page;                   // settings/about overlay screen
    unsigned selection, mood, shown_page;
    bool active, net_online;
} H;

// ------------------------------------------------------------- draw helpers
static void rr_border(lv_layer_t *layer, int x, int y, int w, int h, int radius,
                      uint32_t color, lv_opa_t opa, uint32_t border_color,
                      int border_width) {
    lv_area_t a = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(color);
    d.bg_opa = opa;
    d.radius = radius;
    d.border_width = border_width;
    d.border_opa = LV_OPA_COVER;
    d.border_color = lv_color_hex(border_color);
    lv_draw_rect(layer, &d, &a);
}

static void card_rr(lv_layer_t *layer, int x, int y, int w, int h, int radius,
                    uint32_t color, lv_opa_t opa) {
    lv_area_t a = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(color);
    d.bg_opa = opa;
    d.radius = radius;
    d.border_width = 1;
    d.border_opa = LV_OPA_70;
    d.border_color = lv_color_hex(SKIN_DRESS_EDGE);
    d.shadow_width = 8;
    d.shadow_opa = LV_OPA_20;
    d.shadow_color = lv_color_hex(0x000000);
    d.shadow_offset_y = 2;
    lv_draw_rect(layer, &d, &a);
}

// Centered single-line text inside [x, x+w) x [y, y+h).
static void text_centered(lv_layer_t *layer, const char *txt, const lv_font_t *font,
                          uint32_t color, int x, int y, int w, int h) {
    lv_point_t size;
    lv_text_get_size(&size, txt, font, 0, 0, w, LV_TEXT_FLAG_NONE);
    int tx = x + (w - size.x) / 2;
    int ty = y + (h - size.y) / 2;
    lv_area_t a = {tx, ty, tx + size.x - 1, ty + size.y - 1};
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = txt;
    d.font = font;
    d.color = lv_color_hex(color);
    d.text_size = size;
    lv_draw_label(layer, &d, &a);
}

// ---------------------------------------------------------- heart page art
// Character layers come from ui_companion_art.inc: one trimmed LVGL A4 alpha
// mask per colour region, tinted at draw time with image_recolor. The art is
// Wikipe-tan by Kasuga~commonswiki (CC BY-SA 3.0), cropped/downscaled/re-coloured
// by tools/gen_companion_art.py -- see assets/licenses/LICENSE-WIKIPE-TAN.md.
// This file only references the generated symbols, so the character can be
// regenerated (or swapped) without touching layout, navigation or state code.
#include "ui_companion_art.inc"

#define ART_SLOT_X 35
#define ART_SLOT_Y 30
#define ART_SLOT_W 170
#define ART_PAD_X ((ART_SLOT_W - COMPANION_CANVAS_W) / 2)
#define ART_PAD_Y 2

static void visible(lv_obj_t *object, bool shown) {
    if (shown) lv_obj_remove_flag(object, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(object, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *art_layer(lv_obj_t *parent, const lv_image_dsc_t *dsc, int x,
                           int y, uint32_t color, lv_opa_t opa) {
    lv_obj_t *image = lv_image_create(parent);
    lv_image_set_src(image, dsc);
    lv_obj_set_pos(image, x, y);
    lv_obj_set_style_image_recolor(image, lv_color_hex(color), 0);
    lv_obj_set_style_image_recolor_opa(image, opa, 0);
    lv_obj_remove_flag(image, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return image;
}

// Draw order = navy dress, back hair, skin, warm-white apron, the three puzzle
// ornaments, then the expression layers. Every position is the trimmed mask's
// top-left inside the shared design canvas.
static void build_character(lv_obj_t *screen) {
    lv_obj_t *slot = lv_obj_create(screen);
    lv_obj_remove_style_all(slot);
    lv_obj_set_pos(slot, ART_SLOT_X, ART_SLOT_Y);
    lv_obj_set_size(slot, ART_SLOT_W, ART_SLOT_W);
    lv_obj_remove_flag(slot, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    H.char_canvas = slot;
    art_layer(slot, &companion_dress, ART_PAD_X + COMPANION_DRESS_X,
              ART_PAD_Y + COMPANION_DRESS_Y, COMPANION_DRESS_COLOR, LV_OPA_COVER);
    art_layer(slot, &companion_hair, ART_PAD_X + COMPANION_HAIR_X,
              ART_PAD_Y + COMPANION_HAIR_Y, COMPANION_HAIR_COLOR, LV_OPA_COVER);
    art_layer(slot, &companion_skin, ART_PAD_X + COMPANION_SKIN_X,
              ART_PAD_Y + COMPANION_SKIN_Y, COMPANION_SKIN_COLOR, LV_OPA_COVER);
    art_layer(slot, &companion_apron, ART_PAD_X + COMPANION_APRON_X,
              ART_PAD_Y + COMPANION_APRON_Y, COMPANION_APRON_COLOR, LV_OPA_COVER);
    art_layer(slot, &companion_puzzle_l, ART_PAD_X + COMPANION_PUZZLE_L_X,
              ART_PAD_Y + COMPANION_PUZZLE_L_Y, COMPANION_PUZZLE_L_COLOR,
              LV_OPA_COVER);
    art_layer(slot, &companion_puzzle_r, ART_PAD_X + COMPANION_PUZZLE_R_X,
              ART_PAD_Y + COMPANION_PUZZLE_R_Y, COMPANION_PUZZLE_R_COLOR,
              LV_OPA_COVER);
    art_layer(slot, &companion_puzzle_c, ART_PAD_X + COMPANION_PUZZLE_C_X,
              ART_PAD_Y + COMPANION_PUZZLE_C_Y, COMPANION_PUZZLE_C_COLOR,
              LV_OPA_COVER);
    H.art_eye_white = art_layer(slot, &companion_eyes_white,
                                ART_PAD_X + COMPANION_EYES_WHITE_X,
                                ART_PAD_Y + COMPANION_EYES_WHITE_Y,
                                COMPANION_EYES_WHITE_COLOR, LV_OPA_COVER);
    H.art_eye_open = art_layer(slot, &companion_eyes_open,
                               ART_PAD_X + COMPANION_EYES_OPEN_X,
                               ART_PAD_Y + COMPANION_EYES_OPEN_Y,
                               COMPANION_EYES_OPEN_COLOR, LV_OPA_COVER);
    H.art_eye_closed = art_layer(slot, &companion_eyes_closed,
                                 ART_PAD_X + COMPANION_EYES_CLOSED_X,
                                 ART_PAD_Y + COMPANION_EYES_CLOSED_Y,
                                 COMPANION_EYES_CLOSED_COLOR, LV_OPA_COVER);
    H.art_mouth = art_layer(slot, &companion_mouth, ART_PAD_X + COMPANION_MOUTH_X,
                            ART_PAD_Y + COMPANION_MOUTH_Y, COMPANION_MOUTH_COLOR,
                            LV_OPA_COVER);
    H.art_mouth_smile = art_layer(slot, &companion_mouth_smile,
                                  ART_PAD_X + COMPANION_MOUTH_SMILE_X,
                                  ART_PAD_Y + COMPANION_MOUTH_SMILE_Y,
                                  COMPANION_MOUTH_SMILE_COLOR, LV_OPA_COVER);
    H.art_mouth_talk = art_layer(slot, &companion_mouth_talk,
                                 ART_PAD_X + COMPANION_MOUTH_TALK_X,
                                 ART_PAD_Y + COMPANION_MOUTH_TALK_Y,
                                 COMPANION_MOUTH_TALK_COLOR, LV_OPA_COVER);
    H.art_blush = art_layer(slot, &companion_blush, ART_PAD_X + COMPANION_BLUSH_X,
                            ART_PAD_Y + COMPANION_BLUSH_Y, COMPANION_BLUSH_COLOR,
                            LV_OPA_60);
}

static void status_draw(lv_event_t *event) {
    lv_layer_t *layer = lv_event_get_layer(event);
    rr_border(layer, 8, 6, 224, 24, 12, SKIN_CARD, LV_OPA_80, SKIN_DRESS_EDGE, 1);
}

// --------------------------------------------------------------- app grid
static void grid_draw(lv_event_t *event) {
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_obj_t *object = lv_event_get_target_obj(event);
    lv_area_t coords;
    lv_obj_get_coords(object, &coords);
    int bx = coords.x1, by = coords.y1;
    card_rr(layer, bx + 8, by + 50, 224, 244, 18, SKIN_CARD, LV_OPA_90);
    for (unsigned i = 0; i < ITEM_COUNT; ++i) {
        unsigned row = i / 4, col = i % 4;
        int cell_x = bx + 16 + (int)col * 52;
        int cell_y = by + 62 + (int)row * 72;
        bool focused = i == H.selection;
        rr_border(layer, cell_x + 6, cell_y + 4, 40, 40, 13,
                  focused ? SKIN_PINK_SOFT : item_fill[i], LV_OPA_COVER,
                  focused ? SKIN_PINK_DEEP : item_edge[i], focused ? 2 : 1);
        text_centered(layer, item_symbol[i], SKIN_FONT_ICON,
                      focused ? SKIN_PINK_DEEP : item_edge[i],
                      cell_x + 6, cell_y + 4, 40, 40);
        text_centered(layer, item_label[i], SKIN_FONT_CAPTION,
                      focused ? SKIN_PINK_DEEP : SKIN_MUTED,
                      cell_x, cell_y + 48, 52, 15);
    }
}

// Left-aligned single-line text, shortened at a UTF-8 boundary until it fits.
static void text_clipped(lv_layer_t *layer, const char *txt, const lv_font_t *font,
                         uint32_t color, int x, int y, int w, int h) {
    char buf[80];
    size_t len = strlen(txt);
    if (len >= sizeof buf) len = sizeof buf - 1;
    memcpy(buf, txt, len);
    buf[len] = 0;
    lv_point_t size = {0, 0};
    for (;;) {
        lv_text_get_size(&size, buf, font, 0, 0, 1000, LV_TEXT_FLAG_NONE);
        if (size.x <= w || !len) break;
        while (len && ((unsigned char)buf[len - 1] & 0xC0) == 0x80) len--;
        if (len) len--;
        buf[len] = 0;
    }
    lv_area_t a = {x, y + (h - size.y) / 2, x + size.x - 1, y + (h + size.y) / 2 - 1};
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = buf;
    d.font = font;
    d.color = lv_color_hex(color);
    d.text_size = size;
    lv_draw_label(layer, &d, &a);
}

// ---------------------------------------------------------- radio/music list
enum { MEDIA_RADIO = 0, MEDIA_MUSIC = 1 };
enum { MEDIA_ROWS = 6, MEDIA_ROW_H = 32 };

static void media_apply(void) {
    if (!H.media_title || !H.media_footer) return;
    char title[32], footer[48];
    if (H.media_kind == MEDIA_RADIO) {
        snprintf(title, sizeof title, "内置电台");
        unsigned pages = (H.media_count + MEDIA_ROWS - 1) / MEDIA_ROWS;
        unsigned page = H.media_count ? H.media_selection / MEDIA_ROWS + 1u : 1u;
        if (!pages) pages = 1;
        if (H.media_count)
            snprintf(footer, sizeof footer, "第 %u/%u 页  长按·返回", page, pages);
        else
            snprintf(footer, sizeof footer, "长按·返回");
    } else if (H.media_state == MEDIA_STATE_READY) {
        snprintf(title, sizeof title, "我的音乐（%u 首）", H.media_count);
        snprintf(footer, sizeof footer, "确定·播放  长按·返回");
    } else {
        snprintf(title, sizeof title, "我的音乐");
        snprintf(footer, sizeof footer, "长按·返回");
    }
    lv_label_set_text(H.media_title, title);
    lv_label_set_text(H.media_footer, footer);
    if (H.media_canvas) lv_obj_invalidate(H.media_canvas);
}

static void media_center_line(lv_layer_t *layer, const char *txt, const lv_font_t *font,
                              uint32_t color, int y, int h) {
    text_centered(layer, txt, font, color, 16, y, 208, h);
}

static void media_draw(lv_event_t *event) {
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_obj_t *object = lv_event_get_target_obj(event);
    lv_area_t coords;
    lv_obj_get_coords(object, &coords);
    int bx = coords.x1, by = coords.y1;
    card_rr(layer, bx + 8, by + 48, 224, 236, 18, SKIN_CARD, LV_OPA_90);
    bool music = H.media_kind == MEDIA_MUSIC;
    if (music && H.media_state != MEDIA_STATE_READY) {
        // Empty/loading/error states share the same card; only the copy differs.
        rr_border(layer, bx + 88, by + 104, 64, 64, 32, SKIN_LAV_SOFT, LV_OPA_COVER,
                  SKIN_LAV_DEEP, 1);
        text_centered(layer, LV_SYMBOL_VOLUME_MAX, SKIN_FONT_ICON, SKIN_LAV_DEEP,
                      bx + 88, by + 104, 64, 64);
        switch (H.media_state) {
        case MEDIA_STATE_LOADING:
            media_center_line(layer, "正在加载…", SKIN_FONT_BODY, SKIN_MUTED, 184, 24);
            break;
        case MEDIA_STATE_EMPTY:
            media_center_line(layer, "服务器还没有歌曲", SKIN_FONT_BODY, SKIN_MUTED, 184, 24);
            break;
        case MEDIA_STATE_NET_ERROR:
            media_center_line(layer, "网络不可用", SKIN_FONT_BODY, SKIN_MUTED, 180, 24);
            media_center_line(layer, "按确定重试", SKIN_FONT_CAPTION, SKIN_DIM, 210, 20);
            break;
        default:
            media_center_line(layer, "服务器返回异常", SKIN_FONT_BODY, SKIN_MUTED, 180, 24);
            media_center_line(layer, "按确定重试", SKIN_FONT_CAPTION, SKIN_DIM, 210, 20);
            break;
        }
        return;
    }
    if (!H.media_count) {
        rr_border(layer, bx + 88, by + 104, 64, 64, 32, SKIN_BLUE_SOFT, LV_OPA_COVER,
                  SKIN_BLUE_DEEP, 1);
        text_centered(layer, LV_SYMBOL_BARS, SKIN_FONT_ICON, SKIN_BLUE_DEEP, bx + 88,
                      by + 104, 64, 64);
        media_center_line(layer, "还没有电台", SKIN_FONT_BODY, SKIN_MUTED, 184, 24);
        return;
    }
    for (unsigned row = 0; row < MEDIA_ROWS; row++) {
        unsigned index = H.media_top + row;
        if (index >= H.media_count) break;
        int ry = by + 58 + (int)row * MEDIA_ROW_H;
        bool focused = index == H.media_selection;
        if (focused)
            rr_border(layer, bx + 14, ry, 212, MEDIA_ROW_H - 4, 10, SKIN_PINK_SOFT,
                      LV_OPA_COVER, SKIN_PINK_DEEP, 2);
        // Same icon-chip language as the app grid, tinted by module.
        uint32_t chip = music ? SKIN_LAV_SOFT : SKIN_BLUE_SOFT;
        uint32_t deep = music ? SKIN_LAV_DEEP : SKIN_BLUE_DEEP;
        rr_border(layer, bx + 20, ry + 2, 26, MEDIA_ROW_H - 8, 8, chip, LV_OPA_COVER,
                  focused ? SKIN_PINK_DEEP : deep, 1);
        text_centered(layer, music ? LV_SYMBOL_VOLUME_MAX : LV_SYMBOL_BARS, SKIN_FONT_ICON,
                      deep, bx + 20, ry + 2, 26, MEDIA_ROW_H - 8);
        text_clipped(layer, H.media_items[index], SKIN_FONT_CAPTION,
                     focused ? SKIN_PINK_DEEP : SKIN_INK, bx + 54, ry + 2, 166,
                     MEDIA_ROW_H - 8);
    }
}

static bool media_ensure(void) {
    if (H.media) return true;
    H.media = ui_skin_screen();
    if (!H.media) return false;
    H.media_canvas = lv_obj_create(H.media);
    lv_obj_remove_style_all(H.media_canvas);
    lv_obj_set_pos(H.media_canvas, 0, 0);
    lv_obj_set_size(H.media_canvas, 240, 320);
    lv_obj_remove_flag(H.media_canvas, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(H.media_canvas, media_draw, LV_EVENT_DRAW_MAIN, NULL);
    H.media_title = ui_skin_text(H.media, "", 18, 12, 204, SKIN_FONT_TITLE, SKIN_INK);
    H.media_footer = ui_skin_text(H.media, "", 10, 300, 220, SKIN_FONT_CAPTION, SKIN_DIM);
    return true;
}

static void media_move(int delta) {
    if (!H.media_count) return;
    H.media_selection = (unsigned)(((int)H.media_selection + delta + (int)H.media_count) %
                                   (int)H.media_count);
    if (H.media_selection < H.media_top) H.media_top = H.media_selection;
    else if (H.media_selection >= H.media_top + MEDIA_ROWS)
        H.media_top = H.media_selection - MEDIA_ROWS + 1;
    media_apply();
}

static void media_show(void) {
    H.media_shown = true;
    lv_screen_load(H.media);
    media_apply();
}

void ui_home_radio_open(const char *const *names, unsigned count) {
    if (!H.active || !names || !count || !media_ensure()) return;
    H.media_kind = MEDIA_RADIO;
    H.media_items = names;
    H.media_count = count;
    H.media_selection = H.media_top = 0;
    media_show();
}

void ui_home_music_open(void) {
    if (!H.active || !media_ensure()) return;
    H.media_kind = MEDIA_MUSIC;
    H.media_items = NULL;
    H.media_count = 0;
    H.media_selection = H.media_top = 0;
    H.media_state = MEDIA_STATE_LOADING;
    media_show();
}

void ui_home_music_update(media_state_t state, const char *const *titles, unsigned count) {
    if (!H.media || H.media_kind != MEDIA_MUSIC) return;
    unsigned items = state == MEDIA_STATE_READY ? count : 0;
    bool changed = state != H.media_state || items != H.media_count;
    H.media_state = state;
    H.media_items = items ? titles : NULL;
    H.media_count = items;
    if (H.media_selection >= items) H.media_selection = H.media_top = 0;
    if (changed && H.media_shown) media_apply();
}

bool ui_home_media_active(void) { return H.active && H.media && H.media_shown; }

bool ui_home_music_active(void) {
    return ui_home_media_active() && H.media_kind == MEDIA_MUSIC;
}

ui_home_action_t ui_home_media_key(ui_play_key_t key, unsigned *index) {
    if (!ui_home_media_active()) return UI_HOME_NONE;
    bool ready = H.media_kind == MEDIA_RADIO || H.media_state == MEDIA_STATE_READY;
    switch (key) {
    case UI_PLAY_UP:
        if (ready) media_move(-1);
        return UI_HOME_NONE;
    case UI_PLAY_DOWN:
        if (ready) media_move(1);
        return UI_HOME_NONE;
    case UI_PLAY_OK:
        if (ready && H.media_count) {
            if (index) *index = H.media_selection;
            return H.media_kind == MEDIA_RADIO ? UI_HOME_MEDIA_PLAY_RADIO
                                               : UI_HOME_MEDIA_PLAY_MUSIC;
        }
        if (H.media_kind == MEDIA_MUSIC &&
            (H.media_state == MEDIA_STATE_NET_ERROR || H.media_state == MEDIA_STATE_HTTP_ERROR))
            return UI_HOME_MEDIA_RETRY;
        return UI_HOME_NONE;
    case UI_PLAY_BACK:
        return UI_HOME_MEDIA_EXIT;
    default:
        return UI_HOME_NONE;
    }
}

void ui_home_media_close(void) {
    if (!H.media || !H.media_shown) return;
    H.media_shown = false;
    if (H.grid) lv_screen_load(H.grid);
}

// ------------------------------------------------------------- animations
static void anim_x(void *var, int32_t value) {
    lv_obj_set_x((lv_obj_t *)var, value);
}

static void anim_y(void *var, int32_t value) {
    lv_obj_set_y((lv_obj_t *)var, value);
}

// Soft breathing: the whole character layer stack drifts 2 px down and back.
static void breathe(lv_obj_t *object, int base_y) {
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, object);
    lv_anim_set_exec_cb(&animation, anim_y);
    lv_anim_set_values(&animation, base_y, base_y + 2);
    lv_anim_set_duration(&animation, 1500);
    lv_anim_set_playback_duration(&animation, 1500);
    lv_anim_set_repeat_count(&animation, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_in_out);
    lv_anim_start(&animation);
}

static void slide_in(lv_obj_t *object, int from, int to) {
    lv_obj_set_x(object, from);
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, object);
    lv_anim_set_exec_cb(&animation, anim_x);
    lv_anim_set_values(&animation, from, to);
    lv_anim_set_duration(&animation, 180);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_out);
    lv_anim_start(&animation);
}

// --------------------------------------------------------------- status bar
static void refresh_clock(void) {
    if (!H.time_lbl) return;
    time_t now = time(NULL);
    if (now < 1600000000L) {
        lv_label_set_text(H.time_lbl, "--:--");
        return;
    }
    long seconds = (long)now;
    lv_label_set_text_fmt(H.time_lbl, "%02ld:%02ld", (seconds / 3600) % 24,
                          (seconds / 60) % 60);
}

static void clock_cb(lv_timer_t *timer) {
    (void)timer;
    refresh_clock();
}

static void apply_network(void) {
    if (!H.net_lbl) return;
    lv_label_set_text(H.net_lbl, H.net_online ? "在线" : "未联网");
    lv_obj_set_style_text_color(H.net_lbl,
        lv_color_hex(H.net_online ? SKIN_MINT_DEEP : SKIN_DIM), 0);
    lv_obj_set_style_text_color(H.net_icon,
        lv_color_hex(H.net_online ? SKIN_MINT_DEEP : SKIN_DIM), 0);
}

static void build_status(lv_obj_t *screen) {
    H.time_lbl = ui_skin_text(screen, "--:--", 14, 8, 60, SKIN_FONT_BODY, SKIN_INK);
    lv_obj_set_style_text_align(H.time_lbl, LV_TEXT_ALIGN_LEFT, 0);
    H.net_icon = ui_skin_text(screen, LV_SYMBOL_WIFI, 136, 10, 18, SKIN_FONT_ICON, SKIN_DIM);
    H.net_lbl = ui_skin_text(screen, "未联网", 154, 9, 42, SKIN_FONT_CAPTION, SKIN_DIM);
    ui_theme_battery_create(&H.battery, screen);
    lv_obj_set_pos(H.battery.icon, 196, 11);
    apply_network();
    refresh_clock();
}

// ------------------------------------------------------------------- toast
static void toast_hide_cb(lv_timer_t *timer) {
    (void)timer;
    if (H.toast) lv_obj_add_flag(H.toast, LV_OBJ_FLAG_HIDDEN);
}

static void show_toast(const char *value) {
    if (!H.toast || !H.toast_lbl) return;
    lv_label_set_text(H.toast_lbl, value);
    lv_obj_remove_flag(H.toast, LV_OBJ_FLAG_HIDDEN);
    if (H.toast_timer) lv_timer_reset(H.toast_timer);
}

// -------------------------------------------------------------- info pages
static lv_obj_t *s_blank;

static void info_close(void) {
    if (!H.page) return;
    lv_obj_t *target = H.shown_page == PAGE_GRID ? H.grid : H.screen;
    if (target) lv_screen_load(target);
    lv_obj_delete(H.page);
    H.page = NULL;
}

static void info_open(bool about) {
    if (H.page || !H.screen) return;
    lv_obj_t *page = ui_skin_screen();
    H.page = page;
    ui_skin_text(page, about ? "关于" : "设置", 20, 20, 200, SKIN_FONT_TITLE, SKIN_INK);
    lv_obj_t *card = ui_skin_card(page, 12, 56, 216, 196, SKIN_CARD, LV_OPA_90,
                                  SKIN_RADIUS_CARD);
    const char *body = about ?
        "AI Passport 小智固件\n全新首页 · 第二版\n\n角色插画：Wikipe-tan\n作者 Kasuga~commonswiki\n许可 CC BY-SA 3.0\n（详见 assets/licenses）\n\n字体：LXGW WenKai（OFL）\n\n确定 / 长按确定 返回" :
        "屏幕亮度、音量、休眠时间\n请在小智对话页的「菜单」中调整。\n\n重新配网、检查更新、\n小程序玩法安装同样保留在\n「菜单」里。\n\n本页为第一版入口，\n下一版会直接放进首页。";
    lv_obj_t *label = ui_skin_text(card, body, 12, 14, 192, SKIN_FONT_CAPTION, SKIN_MUTED);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(label, 3, 0);
    ui_skin_text(page, "确定 / 长按确定 返回", 20, 292, 200, SKIN_FONT_CAPTION, SKIN_DIM);
    lv_screen_load(page);
}

// ---------------------------------------------------------------- pages
static void apply_mood(void) {
    if (!H.bubble_lbl) return;
    bool idle = H.mood == 0, listening = H.mood == 1;
    bool thinking = H.mood == 2, talking = H.mood == 3;
    bool eyes_open = idle || thinking || talking;
    visible(H.art_eye_white, eyes_open);
    visible(H.art_eye_open, eyes_open);
    visible(H.art_eye_closed, listening);
    visible(H.art_mouth, idle || thinking);
    visible(H.art_mouth_smile, listening);
    visible(H.art_mouth_talk, talking);
    if (H.art_blush)
        lv_obj_set_style_image_recolor_opa(H.art_blush,
            listening ? LV_OPA_60 : talking ? LV_OPA_50 : thinking ? LV_OPA_20
                                             : LV_OPA_40, 0);
    lv_label_set_text(H.bubble_lbl, mood_text[H.mood]);
}

static void show_page(unsigned page) {
    H.shown_page = page;
    if (page == PAGE_GRID) {
        lv_screen_load(H.grid);
        slide_in(H.grid_canvas, 240, 0);
    } else {
        lv_screen_load(H.screen);
        slide_in(H.char_canvas, ART_SLOT_X - 90, ART_SLOT_X);
    }
}

static ui_home_action_t activate(void) {
    switch (H.selection) {
    case ITEM_XIAOZHI: return UI_HOME_XIAOZHI;
    case ITEM_CARD: return UI_HOME_CARD;
    case ITEM_VOCAB: return UI_HOME_VOCAB;
    case ITEM_GAME: return UI_HOME_PLAYS;
    case ITEM_RADIO: return UI_HOME_RADIO;
    case ITEM_MUSIC: return UI_HOME_MUSIC;
    case ITEM_TOOLS: return UI_HOME_TOOLS;
    case ITEM_ADS: return UI_HOME_ADS;
    case ITEM_SETTINGS: info_open(false); return UI_HOME_NONE;
    case ITEM_ABOUT: info_open(true); return UI_HOME_NONE;
    default: {
        char message[32];
        snprintf(message, sizeof message, "%s · 下一版", item_label[H.selection]);
        show_toast(message);
        return UI_HOME_NONE;
    }
    }
}

static ui_home_action_t grid_key(ui_play_key_t key) {
    unsigned row = H.selection / ITEM_COLS, col = H.selection % ITEM_COLS;
    switch (key) {
    case UI_PLAY_UP:
        if (row == 0) { show_page(PAGE_HEART); return UI_HOME_NONE; }
        H.selection = (row - 1) * ITEM_COLS + col;
        break;
    case UI_PLAY_DOWN:
        if (row == ITEM_ROWS - 1) H.selection = col;      // last -> first row
        else H.selection = (row + 1) * ITEM_COLS + col;
        if (H.selection >= ITEM_COUNT) H.selection = ITEM_COUNT - 1;
        break;
    case UI_PLAY_UP_DOUBLE:
    case UI_PLAY_DOWN_DOUBLE: {
        unsigned count = (row == ITEM_ROWS - 1) ? ITEM_COUNT - row * ITEM_COLS : ITEM_COLS;
        int delta = key == UI_PLAY_UP_DOUBLE ? -1 : 1;
        col = (unsigned)(((int)col + delta + (int)count) % (int)count);
        H.selection = row * ITEM_COLS + col;
        break;
    }
    case UI_PLAY_OK: return activate();
    case UI_PLAY_BACK: show_page(PAGE_HEART); return UI_HOME_NONE;
    default: return UI_HOME_NONE;
    }
    lv_obj_invalidate(H.grid_canvas);
    return UI_HOME_NONE;
}

ui_home_action_t ui_home_key(ui_play_key_t key) {
    if (!H.active) return UI_HOME_NONE;
    if (H.page) {
        if (key == UI_PLAY_OK || key == UI_PLAY_BACK) info_close();
        return UI_HOME_NONE;
    }
    if (H.shown_page == PAGE_GRID) return grid_key(key);
    switch (key) {
    case UI_PLAY_DOWN: show_page(PAGE_GRID); break;
    case UI_PLAY_UP:
        H.mood = (H.mood + 1) % 4;
        apply_mood();
        show_toast(mood_toast[H.mood]);
        break;
    case UI_PLAY_OK: return UI_HOME_XIAOZHI;
    case UI_PLAY_BACK: show_toast(mood_toast[H.mood]); break;
    default: break;
    }
    return UI_HOME_NONE;
}

// ---------------------------------------------------------------- public API
static void build_heart_page(lv_obj_t *screen) {
    lv_obj_add_event_cb(screen, status_draw, LV_EVENT_DRAW_MAIN, NULL);
    build_character(screen);
    breathe(H.char_canvas, ART_SLOT_Y);
    lv_obj_t *plate = ui_skin_card(screen, 75, 176, 90, 24, SKIN_WHITE, LV_OPA_80, 12);
    H.name_lbl = ui_skin_text(plate, "小智", 0, 4, 90, SKIN_FONT_BODY, SKIN_INK);
    lv_obj_t *bubble = ui_skin_card(screen, 122, 208, 110, 42, SKIN_WHITE, LV_OPA_70, 14);
    H.bubble_lbl = ui_skin_text(bubble, mood_text[0], 5, 4, 100, SKIN_FONT_CAPTION,
                                SKIN_MUTED);
    lv_obj_set_style_text_align(H.bubble_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(H.bubble_lbl, LV_LABEL_LONG_WRAP);
    ui_skin_text(screen, "下键·应用  确定·对话", 10, 300, 220, SKIN_FONT_CAPTION, SKIN_DIM);
    build_status(screen);
    apply_mood();
}

static void build_grid_page(lv_obj_t *screen) {
    H.grid_canvas = lv_obj_create(screen);
    lv_obj_remove_style_all(H.grid_canvas);
    lv_obj_set_pos(H.grid_canvas, 0, 0);
    lv_obj_set_size(H.grid_canvas, 240, 320);
    lv_obj_remove_flag(H.grid_canvas, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(H.grid_canvas, grid_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_t *title = ui_skin_text(screen, "应用", 18, 12, 140, SKIN_FONT_TITLE, SKIN_INK);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_LEFT, 0);
    ui_skin_text(screen, "上键·返回  双击上下·左右", 10, 300, 220, SKIN_FONT_CAPTION, SKIN_DIM);
}

bool ui_home_open(void) {
    if (H.screen) return true;
    memset(&H, 0, sizeof H);
    H.screen = ui_skin_screen();
    if (!H.screen) return false;
    H.grid = ui_skin_screen();
    if (!H.grid) { lv_obj_delete(H.screen); H.screen = NULL; return false; }
    build_heart_page(H.screen);
    build_grid_page(H.grid);
    // Toast lives on the top layer so both pages can show it.
    lv_obj_t *top = lv_layer_top();
    H.toast = ui_skin_card(top, 50, 34, 140, 26, SKIN_CARD, LV_OPA_90, 13);
    H.toast_lbl = ui_skin_text(H.toast, "", 4, 5, 132, SKIN_FONT_CAPTION, SKIN_INK);
    lv_obj_add_flag(H.toast, LV_OBJ_FLAG_HIDDEN);
    H.toast_timer = lv_timer_create(toast_hide_cb, 1400, NULL);
    H.clock = lv_timer_create(clock_cb, 1000, NULL);
    H.selection = 0;
    H.mood = 0;
    H.shown_page = PAGE_HEART;
    H.active = true;
    lv_screen_load(H.screen);
    return true;
}

void ui_home_show(void) {
    if (!H.screen) return;
    if (H.page) info_close();
    H.media_shown = false;
    show_page(PAGE_HEART);
}

void ui_home_show_grid(void) {
    if (!H.grid) return;
    H.media_shown = false;
    H.shown_page = PAGE_GRID;
    lv_screen_load(H.grid);
    if (H.grid_canvas) {
        lv_obj_set_x(H.grid_canvas, 0);
        lv_obj_invalidate(H.grid_canvas);
    }
}

bool ui_home_is_active(void) {
    if (!H.active) return false;
    lv_obj_t *active_screen = lv_screen_active();
    return active_screen == H.screen || active_screen == H.grid ||
           (H.media && active_screen == H.media);
}

void ui_home_set_battery(int percent, int level) {
    if (!H.screen) return;
    ui_theme_battery_set(&H.battery, percent, level);
}

void ui_home_set_network(bool online) {
    if (H.net_online == online) return;
    H.net_online = online;
    if (H.screen) apply_network();
}

void ui_home_close(void) {
    if (H.clock) lv_timer_delete(H.clock);
    if (H.toast_timer) lv_timer_delete(H.toast_timer);
    if (H.page) lv_obj_delete(H.page);
    // Stop the breathing animation before its target object is deleted.
    if (H.char_canvas) lv_anim_delete(H.char_canvas, NULL);
    // Keep one empty screen active while the home screens are deleted, so no
    // LVGL timer or draw pass ever sees a null active screen.
    if (!s_blank) s_blank = lv_obj_create(NULL);
    if (s_blank) lv_screen_load(s_blank);
    if (H.toast) lv_obj_delete(H.toast);
    if (H.media) lv_obj_delete(H.media);
    if (H.grid) lv_obj_delete(H.grid);
    if (H.screen) lv_obj_delete(H.screen);
    memset(&H, 0, sizeof H);
}

unsigned ui_home_object_count(void) {
    unsigned count = 0;
    if (H.screen) count += lv_obj_get_child_count(H.screen) + 1;
    if (H.grid) count += lv_obj_get_child_count(H.grid) + 1;
    if (H.media) count += lv_obj_get_child_count(H.media) + 1;
    return count;
}

unsigned ui_home_selection(void) { return H.selection; }
unsigned ui_home_mood(void) { return H.mood; }
unsigned ui_home_page(void) { return H.shown_page; }
unsigned ui_home_media_selection(void) { return H.media_selection; }
unsigned ui_home_media_state(void) { return (unsigned)H.media_state; }
