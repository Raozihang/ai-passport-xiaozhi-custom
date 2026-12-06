#include "presentation/ui_minigames.h"
#include "presentation/ui_minigames_text.h"
#include "presentation/ui_theme.h"
#include "services/minigames.h"
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

// 「更多游戏」合集页:一个列表页 + 10 个独立游戏页。与既有贪吃蛇/2048 页面
// 一样共用一套页面外壳(标题/分数/棋盘/状态浮层),同一时刻只打开一个游戏,
// 因此只保留一份静态状态,不引入动态内存。棋盘用一块对象的 DRAW_MAIN 自绘,
// 避免 81/160 个格子对象占 LVGL 堆。
#define MG_TICK_MS 20
#define MG_BOARD_Y 52
#define MG_BOARD_H 236

// 两个枚举的顺序必须一致:UI 按键直接按位转发给服务层。
_Static_assert((int)UI_MG_KEY_UP == (int)MG_KEY_UP &&
               (int)UI_MG_KEY_BACK == (int)MG_KEY_BACK &&
               (int)UI_MG_KEY_UP_HOLD == (int)MG_KEY_UP_HOLD, "minigame key order");

static const char *const TITLES[MG_COUNT] = {
    MG_T_TETRIS, MG_T_BREAKOUT, MG_T_MINES, MG_T_GOMOKU, MG_T_MEMORY,
    MG_T_WHACK, MG_T_SHOOTER, MG_T_SOKOBAN, MG_T_PUZZLE, MG_T_TICTACTOE,
};
static const char *const FOOTERS[MG_COUNT] = {
    MG_T_FOOT_TETRIS, MG_T_FOOT_BRK, MG_T_FOOT_MINES, MG_T_FOOT_GOMOKU,
    MG_T_FOOT_MEMORY, MG_T_FOOT_WHACK, MG_T_FOOT_SHOOTER, MG_T_FOOT_SOKOBAN,
    MG_T_FOOT_PUZZLE, MG_T_FOOT_TTT,
};

static struct {
    bool in_list;
    unsigned selected;
    lv_obj_t *screen, *previous, *title, *score, *board, *footer;
    lv_obj_t *overlay, *overlay_title, *overlay_detail;
    mg_game_t game;
    mg_mode_t drawn_mode;
    unsigned drawn_score, drawn_best;
    bool over_reported;
    unsigned best;
    lv_timer_t *timer;
    ui_minigames_exit_cb_t exit;
    void *user;
} M;
// 输入生产者(plays worker)只写这两个原子量;LVGL 定时器负责消费。
static atomic_bool running;
static atomic_uint pending_keys;
static ui_minigames_result_cb_t result_cb;
static void *result_user;

void ui_minigames_set_result_cb(ui_minigames_result_cb_t cb, void *user) {
    result_cb = cb;
    result_user = user;
}
bool ui_minigames_is_active(void) { return atomic_load(&running); }

/* ---------------- 调色板 ----------------
 * 复用 ui_theme.h 的共享色板(不新造主题):本页只把棋盘需要的名字映射到
 * 主题宏,合并后的新皮肤统一换 ui_theme.h 即可;仅暗格/配对两档是棋盘专用的
 * 派生色。 */
#define MG_C_BG      UI_BG
#define MG_C_PANEL   UI_PANEL
#define MG_C_LINE    UI_LINE
#define MG_C_INK     UI_INK
#define MG_C_MUTED   UI_MUTED
#define MG_C_ACCENT  UI_ACCENT
#define MG_C_GOLD    UI_GOLD
#define MG_C_WARNING UI_WARNING
#define MG_C_SHADE   0x1B2620  // 已翻开/空洞等暗色格
#define MG_C_MATCH   0x14402C  // 已配对的牌
static const uint32_t MG_PIECE[8] = {0, MG_C_ACCENT, MG_C_GOLD, 0x7FB2E5, MG_C_WARNING,
                                     0xC792EA, 0x6EE7D0, 0xF2D06B};
/* ---------------- 绘制工具 ---------------- */
static void mg_rect(lv_layer_t *layer, int x, int y, int w, int h, uint32_t color, int radius) {
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    d.bg_color = lv_color_hex(color);
    d.radius = radius;
    lv_area_t a = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect(layer, &d, &a);
}
static void mg_frame(lv_layer_t *layer, int x, int y, int w, int h, uint32_t color, int radius) {
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.border_color = lv_color_hex(color);
    d.border_width = 2;
    d.border_opa = LV_OPA_COVER;
    d.radius = radius;
    lv_area_t a = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect(layer, &d, &a);
}
static void mg_text(lv_layer_t *layer, int x, int y, const char *text,
                    const lv_font_t *font, uint32_t color) {
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = text;
    d.font = font;
    d.color = lv_color_hex(color);
    lv_area_t a = {x, y, x + 120, y + 30};
    lv_draw_label(layer, &d, &a);
}
// 把一段 ASCII(数字/字母)粗略居中到 (cx, cy)。
static void mg_center(lv_layer_t *layer, int cx, int cy, const char *text,
                      const lv_font_t *font, uint32_t color) {
    int w = font->line_height / 2;
    mg_text(layer, cx - (int)strlen(text) * w / 2, cy - font->line_height / 2, text, font, color);
}

/* ---------------- 每个游戏的棋盘绘制 ---------------- */

static void draw_tetris(lv_layer_t *layer, int ox, int oy) {
    const int cell = 14, x0 = ox + 50, y0 = oy + 6;
    mg_frame(layer, x0 - 1, y0 - 1, MG_TETRIS_W * cell + 2, MG_TETRIS_H * cell + 2, MG_C_LINE, 3);
    for (int r = 0; r < MG_TETRIS_H; ++r)
        for (int c = 0; c < MG_TETRIS_W; ++c) {
            uint8_t v = M.game.u.tetris.b[r * MG_TETRIS_W + c];
            if (v) mg_rect(layer, x0 + c * cell + 1, y0 + r * cell + 1, cell - 2, cell - 2,
                           MG_PIECE[v & 7], 2);
        }
    uint8_t cells[4];
    mg_tetris_cells(&M.game, cells);
    for (unsigned i = 0; i < 4; ++i) {
        int c = M.game.u.tetris.x + (cells[i] & 3), r = M.game.u.tetris.y + (cells[i] >> 2);
        if (r < 0) continue;
        mg_rect(layer, x0 + c * cell + 1, y0 + r * cell + 1, cell - 2, cell - 2,
                MG_PIECE[(M.game.u.tetris.piece + 1) & 7], 2);
    }
}
static void draw_breakout(lv_layer_t *layer, int ox, int oy) {
    for (unsigned row = 0; row < MG_BRK_ROWS; ++row)
        for (unsigned col = 0; col < MG_BRK_COLS; ++col) {
            if (!(M.game.u.brk.bricks & (1u << (row * MG_BRK_COLS + col)))) continue;
            mg_rect(layer, ox + MG_BRK_X0 + (int)col * MG_BRK_CW, oy + MG_BRK_Y0 + (int)row * MG_BRK_CH,
                    MG_BRK_CW - 2, MG_BRK_CH - 2, row < 2 ? MG_C_ACCENT : MG_C_GOLD, 2);
        }
    mg_rect(layer, ox + M.game.u.brk.px, oy + 222, MG_BRK_PW, 8, MG_C_INK, 3);
    mg_rect(layer, ox + M.game.u.brk.bx - 3, oy + M.game.u.brk.by - 3, 6, 6, MG_C_WARNING, 3);
}
static void draw_mines(lv_layer_t *layer, int ox, int oy) {
    const int cell = 24, x0 = ox + 12, y0 = oy + 8;
    char num[4] = {0};
    for (unsigned i = 0; i < MG_CELLS; ++i) {
        uint8_t c = M.game.u.mine.cell[i];
        int x = x0 + (int)(i % 9) * cell, y = y0 + (int)(i / 9) * cell;
        mg_rect(layer, x + 1, y + 1, cell - 2, cell - 2, (c & 2) ? MG_C_SHADE : MG_C_PANEL, 3);
        if (c & 2) {
            if (c & 1) mg_center(layer, x + cell / 2, y + cell / 2, "*", &lv_font_montserrat_14, MG_C_WARNING);
            else {
                unsigned n = mg_mines_near(&M.game, i);
                if (n) {
                    num[0] = (char)('0' + n);
                    mg_center(layer, x + cell / 2, y + cell / 2, num, &lv_font_montserrat_14,
                              n > 3 ? MG_C_WARNING : MG_C_GOLD);
                }
            }
        } else if (c & 4) {
            mg_center(layer, x + cell / 2, y + cell / 2, "F", &lv_font_montserrat_10, MG_C_ACCENT);
        }
    }
    int cx = x0 + (int)(M.game.cursor % 9) * cell, cy = y0 + (int)(M.game.cursor / 9) * cell;
    mg_frame(layer, cx, cy, cell, cell, MG_C_ACCENT, 3);
}
static void draw_gomoku(lv_layer_t *layer, int ox, int oy) {
    const int cell = 23, x0 = ox + 16, y0 = oy + 12;
    for (unsigned i = 0; i < 9; ++i) {
        mg_rect(layer, x0, y0 + (int)i * cell, 9 * cell + 1, 1, MG_C_LINE, 0);
        mg_rect(layer, x0 + (int)i * cell, y0, 1, 9 * cell + 1, MG_C_LINE, 0);
    }
    for (unsigned i = 0; i < MG_CELLS; ++i) {
        uint8_t v = M.game.u.gmk.b[i];
        if (!v) continue;
        int cx = x0 + (int)(i % 9) * cell, cy = y0 + (int)(i / 9) * cell;
        mg_rect(layer, cx - 9, cy - 9, 18, 18, v == 1 ? MG_C_ACCENT : MG_C_WARNING, 9);
    }
    int cx = x0 + (int)(M.game.cursor % 9) * cell, cy = y0 + (int)(M.game.cursor / 9) * cell;
    mg_frame(layer, cx - 11, cy - 11, 22, 22, MG_C_ACCENT, 11);
}
static void draw_memory(lv_layer_t *layer, int ox, int oy) {
    const int cell = 50, x0 = ox + 20, y0 = oy + 14;
    char num[3] = {0};
    for (unsigned i = 0; i < 16; ++i) {
        uint8_t c = M.game.u.mem.card[i];
        int x = x0 + (int)(i % 4) * cell, y = y0 + (int)(i / 4) * cell;
        uint32_t bg = (c & 0x80) ? MG_C_MATCH : (c & 0x40) ? MG_C_SHADE : MG_C_PANEL;
        mg_rect(layer, x + 2, y + 2, cell - 4, cell - 4, bg, 5);
        if (c & 0xC0) {
            num[0] = (char)('0' + (c & 15));
            mg_center(layer, x + cell / 2, y + cell / 2, num, &lv_font_montserrat_24, MG_C_INK);
        }
    }
    int cx = x0 + (int)(M.game.cursor % 4) * cell, cy = y0 + (int)(M.game.cursor / 4) * cell;
    mg_frame(layer, cx + 1, cy + 1, cell - 2, cell - 2, MG_C_ACCENT, 5);
}
static void draw_whack(lv_layer_t *layer, int ox, int oy) {
    const int cell = 60, x0 = ox + 30, y0 = oy + 25;
    for (unsigned i = 0; i < 9; ++i) {
        int x = x0 + (int)(i % 3) * cell, y = y0 + (int)(i / 3) * cell;
        mg_rect(layer, x + 3, y + 3, cell - 6, cell - 6, MG_C_PANEL, cell / 2);
        if (M.game.u.whack.mole == i)
            mg_rect(layer, x + 18, y + 16, cell - 36, cell - 36, MG_C_GOLD, (cell - 36) / 2);
    }
    int cx = x0 + (int)(M.game.cursor % 3) * cell, cy = y0 + (int)(M.game.cursor / 3) * cell;
    mg_frame(layer, cx + 2, cy + 2, cell - 4, cell - 4, MG_C_ACCENT, cell / 2);
    char left[8];
    snprintf(left, sizeof left, "%u", (unsigned)(M.game.u.whack.left / 1000));
    mg_text(layer, ox + 172, oy + 10, left, &lv_font_montserrat_14, MG_C_MUTED);
}
static void draw_shooter(lv_layer_t *layer, int ox, int oy) {
    mg_rect(layer, ox + M.game.u.ship.px + 2, oy + 206, 20, 16, MG_C_ACCENT, 3);
    for (unsigned i = 0; i < 3; ++i)
        if (M.game.u.ship.buy[i] >= 0)
            mg_rect(layer, ox + M.game.u.ship.bux[i] - 1, oy + M.game.u.ship.buy[i], 2, 7, MG_C_INK, 1);
    for (unsigned i = 0; i < 5; ++i)
        if (M.game.u.ship.ey[i] >= 0)
            mg_rect(layer, ox + M.game.u.ship.ex[i], oy + M.game.u.ship.ey[i], 24, 16, MG_C_WARNING, 3);
}
static void draw_sokoban(lv_layer_t *layer, int ox, int oy) {
    const int cell = 32, x0 = ox + 8, y0 = oy + 6;
    for (unsigned i = 0; i < MG_SOKO_CELLS; ++i) {
        uint8_t b = M.game.u.soko.b[i];
        int x = x0 + (int)(i % MG_SOKO_W) * cell, y = y0 + (int)(i / MG_SOKO_W) * cell;
        mg_rect(layer, x, y, cell, cell, (b & 1) ? MG_C_SHADE : MG_C_BG, 2);
        if (b & 2) mg_rect(layer, x + 12, y + 12, 8, 8, MG_C_GOLD, 4);
        if (b & 4) mg_rect(layer, x + 5, y + 5, cell - 10, cell - 10, MG_C_GOLD, 3);
        if (b & 8) mg_rect(layer, x + 8, y + 8, cell - 16, cell - 16, MG_C_ACCENT, cell / 2 - 8);
    }
    int cx = x0 + (int)(M.game.cursor % MG_SOKO_W) * cell, cy = y0 + (int)(M.game.cursor / MG_SOKO_W) * cell;
    mg_frame(layer, cx, cy, cell, cell, MG_C_ACCENT, 3);
}
static void draw_puzzle(lv_layer_t *layer, int ox, int oy) {
    const int cell = 66, x0 = ox + 21, y0 = oy + 16;
    char num[3] = {0};
    for (unsigned i = 0; i < 9; ++i) {
        uint8_t v = M.game.u.puz.t[i];
        int x = x0 + (int)(i % 3) * cell, y = y0 + (int)(i / 3) * cell;
        if (!v) continue;
        mg_rect(layer, x + 2, y + 2, cell - 4, cell - 4, MG_C_PANEL, 6);
        mg_frame(layer, x + 2, y + 2, cell - 4, cell - 4, MG_C_LINE, 6);
        num[0] = (char)('0' + v);
        mg_center(layer, x + cell / 2, y + cell / 2, num, &lv_font_montserrat_28, MG_C_INK);
    }
    int cx = x0 + (int)(M.game.cursor % 3) * cell, cy = y0 + (int)(M.game.cursor / 3) * cell;
    mg_frame(layer, cx + 1, cy + 1, cell - 2, cell - 2, MG_C_ACCENT, 6);
}
static void draw_ttt(lv_layer_t *layer, int ox, int oy) {
    const int cell = 64, x0 = ox + 24, y0 = oy + 20;
    for (unsigned i = 1; i < 3; ++i) {
        mg_rect(layer, x0 + (int)i * cell, y0, 1, 3 * cell, MG_C_LINE, 0);
        mg_rect(layer, x0, y0 + (int)i * cell, 3 * cell, 1, MG_C_LINE, 0);
    }
    for (unsigned i = 0; i < 9; ++i) {
        uint8_t v = M.game.u.ttt.b[i];
        if (!v) continue;
        int cx = x0 + (int)(i % 3) * cell + cell / 2, cy = y0 + (int)(i / 3) * cell + cell / 2;
        mg_center(layer, cx, cy, v == 1 ? "X" : "O", &lv_font_montserrat_28,
                  v == 1 ? MG_C_ACCENT : MG_C_WARNING);
    }
    int cx = x0 + (int)(M.game.cursor % 3) * cell, cy = y0 + (int)(M.game.cursor / 3) * cell;
    mg_frame(layer, cx + 2, cy + 2, cell - 4, cell - 4, MG_C_ACCENT, 4);
}
static void board_draw(lv_event_t *event) {
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_obj_t *board = lv_event_get_current_target(event);
    lv_area_t box;
    lv_obj_get_coords(board, &box);
    switch ((mg_id_t)M.game.id) {
    case MG_TETRIS: draw_tetris(layer, box.x1, box.y1); break;
    case MG_BREAKOUT: draw_breakout(layer, box.x1, box.y1); break;
    case MG_MINES: draw_mines(layer, box.x1, box.y1); break;
    case MG_GOMOKU: draw_gomoku(layer, box.x1, box.y1); break;
    case MG_MEMORY: draw_memory(layer, box.x1, box.y1); break;
    case MG_WHACK: draw_whack(layer, box.x1, box.y1); break;
    case MG_SHOOTER: draw_shooter(layer, box.x1, box.y1); break;
    case MG_SOKOBAN: draw_sokoban(layer, box.x1, box.y1); break;
    case MG_PUZZLE: draw_puzzle(layer, box.x1, box.y1); break;
    default: draw_ttt(layer, box.x1, box.y1); break;
    }
}

/* ---------------- 页面外壳 ---------------- */
static void overlay_show(bool show, const char *title, const char *detail) {
    if (!show) { lv_obj_add_flag(M.overlay, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_remove_flag(M.overlay, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(M.overlay_title, title);
    lv_label_set_text(M.overlay_detail, detail);
    lv_obj_move_to_index(M.overlay, -1);
}
static void report_over(void) {
    if (M.game.mode != MG_OVER) { M.over_reported = false; return; }
    if (M.over_reported) return;
    M.over_reported = true;
    if (result_cb) result_cb((int)M.game.score, result_user);
}
static void game_render(void) {
    unsigned score = M.game.score, best = M.game.best;
    if (score != M.drawn_score || best != M.drawn_best) {
        lv_label_set_text_fmt(M.score, MG_T_SCORE_FMT, score, best);
        M.drawn_score = score;
        M.drawn_best = best;
    }
    mg_mode_t mode = (mg_mode_t)M.game.mode;
    if (mode != M.drawn_mode) {
        M.drawn_mode = mode;
        switch (mode) {
        case MG_READY: overlay_show(true, MG_T_READY, MG_T_READY_HINT); break;
        case MG_PAUSED: overlay_show(true, MG_T_PAUSED, MG_T_PAUSED_HINT); break;
        case MG_OVER: {
            char detail[48];
            snprintf(detail, sizeof detail, MG_T_OVER_FMT, (unsigned)M.game.score);
            overlay_show(true, MG_T_OVER, detail);
            break;
        }
        default: overlay_show(false, NULL, NULL); break;
        }
    }
}
static void list_layout(void) {
    M.in_list = true;
    M.title = M.score = M.board = M.footer = NULL;
    M.overlay = M.overlay_title = M.overlay_detail = NULL;
    lv_obj_clean(M.screen);
    ui_theme_text(M.screen, MG_T_LIST_TITLE, 14, 12, 140, &ui_font_title, MG_C_INK);
    char position[16];
    snprintf(position, sizeof position, "%u / %u", M.selected + 1, (unsigned)MG_COUNT);
    lv_obj_t *count = ui_theme_text(M.screen, position, 164, 12, 62, &ui_font_title, MG_C_INK);
    lv_obj_set_style_text_align(count, LV_TEXT_ALIGN_RIGHT, 0);
    unsigned first = M.selected < 5 ? 0 : M.selected - 4;
    for (unsigned row_index = 0; row_index < 5 && first + row_index < MG_COUNT; ++row_index) {
        unsigned i = first + row_index;
        bool selected = i == M.selected;
        lv_obj_t *row = ui_theme_panel(M.screen, 14, 54 + (int)row_index * 46, 212, 42, selected);
        ui_theme_text(row, TITLES[i], 12, 9, 176, &ui_font_title, selected ? MG_C_ACCENT : MG_C_INK);
        if (selected) ui_theme_text(row, ">", 186, 10, 15, &lv_font_montserrat_14, MG_C_ACCENT);
    }
    lv_obj_t *hint = ui_theme_text(M.screen, MG_T_LIST_HINT, 12, 288, 216, &ui_font_title, MG_C_INK);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
}
static void page_close(void) {
    atomic_store(&running, false);
    if (M.timer) { lv_timer_delete(M.timer); M.timer = NULL; }
    if (M.previous) lv_screen_load(M.previous);
    if (M.screen) { lv_obj_delete(M.screen); M.screen = NULL; }
    if (M.exit) M.exit(M.user);
}
static void game_layout(void) {
    M.in_list = false;
    lv_obj_clean(M.screen);
    M.title = ui_theme_text(M.screen, TITLES[M.game.id], 12, 2, 216, &ui_font_title, MG_C_INK);
    M.score = ui_theme_text(M.screen, "", 12, 27, 216, &ui_font_body, MG_C_MUTED);
    M.board = lv_obj_create(M.screen);
    lv_obj_remove_style_all(M.board);
    lv_obj_set_pos(M.board, 0, MG_BOARD_Y);
    lv_obj_set_size(M.board, 240, MG_BOARD_H);
    lv_obj_set_style_bg_color(M.board, lv_color_hex(MG_C_BG), 0);
    lv_obj_set_style_bg_opa(M.board, LV_OPA_COVER, 0);
    lv_obj_remove_flag(M.board, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(M.board, board_draw, LV_EVENT_DRAW_MAIN, NULL);
    M.footer = ui_theme_text(M.screen, FOOTERS[M.game.id], 8, 290, 224, &ui_font_caption, MG_C_MUTED);
    lv_obj_set_style_text_align(M.footer, LV_TEXT_ALIGN_CENTER, 0);
    M.overlay = ui_theme_panel(M.screen, 28, 118, 184, 84, true);
    lv_obj_add_flag(M.overlay, LV_OBJ_FLAG_HIDDEN);
    M.overlay_title = ui_theme_text(M.overlay, "", 10, 12, 164, &ui_font_title, MG_C_ACCENT);
    lv_obj_set_style_text_align(M.overlay_title, LV_TEXT_ALIGN_CENTER, 0);
    M.overlay_detail = ui_theme_text(M.overlay, "", 10, 44, 164, &ui_font_caption, MG_C_INK);
    lv_obj_set_style_text_align(M.overlay_detail, LV_TEXT_ALIGN_CENTER, 0);
    M.drawn_score = M.drawn_best = UINT_MAX;
    M.drawn_mode = (mg_mode_t)0xFF;
    M.over_reported = false;
    report_over();
    game_render();
}
static void open_game(void) {
    mg_init(&M.game, (mg_id_t)M.selected, M.best > UINT16_MAX ? UINT16_MAX : (uint16_t)M.best,
            lv_tick_get() ^ 0x51ED270Bu);
    game_layout();
}
static void list_key(ui_mg_key_t key) {
    if (key == UI_MG_KEY_BACK) { page_close(); return; }
    if (key == UI_MG_KEY_UP) M.selected = (M.selected + MG_COUNT - 1) % MG_COUNT;
    else if (key == UI_MG_KEY_DOWN) M.selected = (M.selected + 1) % MG_COUNT;
    else if (key == UI_MG_KEY_OK) { open_game(); return; }
    list_layout();
}
static void game_key(ui_mg_key_t key) {
    mg_key(&M.game, (mg_key_t)key);
    if (M.game.mode == MG_EXIT) { list_layout(); return; }
    report_over();
    game_render();
}
static void minigames_tick(lv_timer_t *timer) {
    (void)timer;
    static const ui_mg_key_t order[] = {UI_MG_KEY_BACK, UI_MG_KEY_OK, UI_MG_KEY_UP, UI_MG_KEY_DOWN,
        UI_MG_KEY_LEFT, UI_MG_KEY_RIGHT, UI_MG_KEY_UP_HOLD, UI_MG_KEY_DOWN_HOLD};
    unsigned keys = atomic_exchange(&pending_keys, 0);
    for (unsigned i = 0; i < sizeof order / sizeof order[0]; ++i) {
        if (!(keys & (1u << (unsigned)order[i]))) continue;
        if (M.in_list) list_key(order[i]);
        else game_key(order[i]);
        if (!atomic_load(&running)) return;
    }
    if (M.in_list) return;
    if (M.game.mode == MG_RUNNING) { mg_step(&M.game); report_over(); }
    if (M.game.score != M.drawn_score || M.game.best != M.drawn_best ||
        (mg_mode_t)M.game.mode != M.drawn_mode) game_render();
    lv_obj_invalidate(M.board);
}
void ui_minigames_open(unsigned best, ui_minigames_exit_cb_t exit, void *user) {
    if (atomic_load(&running)) return;
    memset(&M, 0, sizeof M);
    M.best = best;
    M.exit = exit;
    M.user = user;
    M.previous = lv_screen_active();
    atomic_store(&pending_keys, 0);
    M.screen = ui_theme_screen();
    list_layout();
    lv_screen_load(M.screen);
    M.timer = lv_timer_create(minigames_tick, MG_TICK_MS, NULL);
    atomic_store(&running, true);
}
void ui_minigames_key(ui_mg_key_t key) {
    if (!atomic_load(&running)) return;
    atomic_fetch_or(&pending_keys, 1u << (unsigned)key);
}
void ui_minigames_pause_for_sleep(void) {
    if (!atomic_load(&running)) return;
    atomic_store(&pending_keys, 0);
    if (!M.in_list && M.game.mode == MG_RUNNING) {
        M.game.mode = MG_PAUSED;
        game_render();
    }
}
#ifdef UI_MG_PREVIEW
void ui_minigames_preview_open(unsigned index) {
    if (!atomic_load(&running) || index >= MG_COUNT) return;
    M.selected = index;
    open_game();
}
void ui_minigames_preview_finish(unsigned score) {
    if (!atomic_load(&running) || M.in_list) return;
    M.game.score = (uint16_t)score;
    if (M.game.score > M.game.best) M.game.best = M.game.score;
    M.game.mode = MG_OVER;
    M.over_reported = true;
    game_render();
}
#endif
