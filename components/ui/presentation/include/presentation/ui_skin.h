// ui_skin.h -- soft anime skin for the companion-edition home UI.
// One place for the new palette, radii, shadow and font mapping so every new
// screen uses the same tokens. Legacy pages keep ui_theme.h unchanged; the
// migration of detail pages is a later version.
#pragma once
#include "lvgl.h"
#include <stdint.h>

/* Palette: warm cream base, sakura pink, mist blue, mint, lavender. */
#define SKIN_BG_TOP     0xFFF6EA
#define SKIN_BG_BOTTOM  0xF9E3EC
#define SKIN_CARD       0xFFFBF5
#define SKIN_INK        0x4B4A66
#define SKIN_MUTED      0x6E6C8A
#define SKIN_DIM        0x9A98B3
#define SKIN_PINK       0xF4A9BB
#define SKIN_PINK_DEEP  0xE88AA2
#define SKIN_PINK_SOFT  0xFBE0E7
#define SKIN_BLUE       0xA9C6DD
#define SKIN_BLUE_DEEP  0x7FA6C4
#define SKIN_BLUE_SOFT  0xDCEBF6
#define SKIN_MINT       0xB8E3CF
#define SKIN_MINT_DEEP  0x7FC4A6
#define SKIN_GOLD       0xF2C879
#define SKIN_LAV        0xC9B4EC
#define SKIN_LAV_SOFT   0xE4D8F7
#define SKIN_LAV_DEEP   0xA98BD8
#define SKIN_WHITE      0xFFFFFF
/* Character body colours (programmatic art, zero Flash). */
#define SKIN_SKIN       0xFFE8DC
#define SKIN_SKIN_DEEP  0xF6C9B8
#define SKIN_EYE        0x5A4A78
#define SKIN_MOUTH      0xC05A70
#define SKIN_HAIR       0xC9B4EC
#define SKIN_HAIR_HI    0xDCCBF7
#define SKIN_DRESS      0xFFFBF5
#define SKIN_DRESS_EDGE 0xF6D7E3

#define SKIN_RADIUS_CARD 16
#define SKIN_RADIUS_CHIP 9
#define SKIN_RADIUS_PILL 12
#define SKIN_MARGIN      8

/* Font mapping: title = page/character name, body = readable text,
 * caption = grid labels and helper text, answer keeps its legacy role. */
#define SKIN_FONT_TITLE   (&ui_font_title)
#define SKIN_FONT_BODY    (&ui_font_body)
#define SKIN_FONT_CAPTION (&ui_font_caption)
#define SKIN_FONT_ICON    (&lv_font_montserrat_14)
#define SKIN_FONT_SMALL   (&lv_font_montserrat_10)

// Gradient scene screen (poster colours + sun/cloud/petal shapes).
lv_obj_t *ui_skin_screen(void);
// Soft white card: rounded, 1px light border, subtle shadow.
lv_obj_t *ui_skin_card(lv_obj_t *parent, int x, int y, int w, int h,
                       uint32_t color, lv_opa_t opa, int radius);
// Plain text label with one style call.
lv_obj_t *ui_skin_text(lv_obj_t *parent, const char *text, int x, int y, int w,
                       const lv_font_t *font, uint32_t color);
// Small round icon chip used by the app grid and info rows.
lv_obj_t *ui_skin_chip(lv_obj_t *parent, int x, int y, int w, int h,
                       uint32_t fill, uint32_t border, bool focused);
