#include "presentation/ui_games.h"
#include "presentation/ui_theme.h"
#include "services/game2048.h"
#include "services/snake.h"
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

// 两个小游戏共用一套页面外壳:标题 / 分数 / 棋盘 / 状态浮层。同一时刻只会有
// 一个游戏打开,所以共用一份静态状态,不引入动态内存。
#define SNAKE_BOARD_PX  216
#define SNAKE_CELL_PX   (SNAKE_BOARD_PX / SNAKE_GRID)
#define SNAKE_BOARD_X   12
#define SNAKE_BOARD_Y   54
#define G2048_BOARD_X   10
#define G2048_BOARD_Y   52
#define G2048_TILE_PX   52
#define G2048_TILE_STEP 56
#define G2048_TILE_DARK 0x3A3A32
#define GAMES_TICK_MS   20

// 两个逻辑服务的按键枚举按同一顺序声明,这里把它们对齐成一套 UI 按键。
_Static_assert((int)UI_GAMES_KEY_UP == (int)SNAKE_KEY_UP &&
               (int)UI_GAMES_KEY_BACK == (int)SNAKE_KEY_BACK, "snake key order");
_Static_assert((int)UI_GAMES_KEY_UP == (int)G2048_KEY_UP &&
               (int)UI_GAMES_KEY_BACK == (int)G2048_KEY_BACK, "2048 key order");

static struct {
    ui_games_id_t id;
    lv_obj_t *screen, *previous, *score, *board, *footer;
    lv_obj_t *overlay, *overlay_title, *overlay_detail;
    lv_obj_t *tiles[G2048_CELLS], *tile_labels[G2048_CELLS];
    uint32_t drawn_board[G2048_CELLS];
    snake_t snake;
    game2048_t g2048;
    uint32_t last_step;
    snake_mode_t drawn_snake_mode;
    g2048_mode_t drawn_2048_mode;
    unsigned drawn_score, drawn_best;
    bool over_reported;
    lv_timer_t *timer;
    ui_games_exit_cb_t exit;
    void *user;
} M;
// 输入生产者(plays worker)只写这两个原子量;LVGL 定时器负责消费。
static atomic_bool running;
static atomic_uint pending_keys;
static ui_games_result_cb_t result_cb;
static void *result_user;

void ui_games_set_result_cb(ui_games_result_cb_t cb, void *user) { result_cb = cb; result_user = user; }
bool ui_games_is_active(void) { return atomic_load(&running); }
static unsigned game_score(void) { return M.id == UI_GAMES_SNAKE ? M.snake.score : M.g2048.score; }
static unsigned game_best(void) { return M.id == UI_GAMES_SNAKE ? M.snake.best : M.g2048.best; }
static bool game_over(void) {
    return M.id == UI_GAMES_SNAKE ? M.snake.mode == SNAKE_OVER : M.g2048.mode == G2048_OVER;
}
static bool game_exit(void) {
    return M.id == UI_GAMES_SNAKE ? M.snake.mode == SNAKE_EXIT : M.g2048.mode == G2048_EXIT;
}

// 一局结束时把分数交给组装层(它与障碍躲避共用累计/最高分落盘通道)。
static void report_over(void) {
    bool over = game_over();
    if (!over) { M.over_reported = false; return; }
    if (M.over_reported) return;
    M.over_reported = true;
    if (result_cb) result_cb((int)game_score(), result_user);
}

static void games_overlay(bool show, const char *title, const char *detail) {
    if (!show) { lv_obj_add_flag(M.overlay, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_remove_flag(M.overlay, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(M.overlay_title, title);
    lv_label_set_text(M.overlay_detail, detail);
    lv_obj_move_to_index(M.overlay, -1);
}

// 贪吃蛇棋盘用一块对象的 DRAW_MAIN 自定义绘制,避免 144 个格子对象占 LVGL 堆。
static void snake_draw(lv_event_t *event) {
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_obj_t *board = lv_event_get_current_target(event);
    lv_area_t box;
    lv_obj_get_coords(board, &box);
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.bg_opa = LV_OPA_COVER;
    rect.border_width = 0;
    // 细网格线:13 条线只画内部 11 条,边框由外框样式负责。
    rect.bg_color = lv_color_hex(0x1D2A24);
    for (unsigned i = 1; i < SNAKE_GRID; ++i) {
        lv_area_t vertical = {box.x1 + (int)(i * SNAKE_CELL_PX), box.y1,
                              box.x1 + (int)(i * SNAKE_CELL_PX), box.y2};
        lv_draw_rect(layer, &rect, &vertical);
        lv_area_t horizontal = {box.x1, box.y1 + (int)(i * SNAKE_CELL_PX),
                                box.x2, box.y1 + (int)(i * SNAKE_CELL_PX)};
        lv_draw_rect(layer, &rect, &horizontal);
    }
    rect.radius = 5;
    if (M.snake.food < SNAKE_CELLS) {
        unsigned col = M.snake.food % SNAKE_GRID, row = M.snake.food / SNAKE_GRID;
        int x = box.x1 + (int)(col * SNAKE_CELL_PX), y = box.y1 + (int)(row * SNAKE_CELL_PX);
        lv_area_t food = {x + 4, y + 4, x + SNAKE_CELL_PX - 5, y + SNAKE_CELL_PX - 5};
        rect.bg_color = lv_color_hex(UI_WARNING);
        lv_draw_rect(layer, &rect, &food);
    }
    rect.radius = 4;
    // 先画身体再画蛇头,蛇头盖在最上面。
    for (unsigned i = M.snake.length; i-- > 0;) {
        unsigned cell = M.snake.body[i];
        int x = box.x1 + (int)(cell % SNAKE_GRID * SNAKE_CELL_PX);
        int y = box.y1 + (int)(cell / SNAKE_GRID * SNAKE_CELL_PX);
        lv_area_t segment = {x + 1, y + 1, x + SNAKE_CELL_PX - 2, y + SNAKE_CELL_PX - 2};
        rect.bg_color = lv_color_hex(i == 0 ? UI_ACCENT : 0x1FA35C);
        lv_draw_rect(layer, &rect, &segment);
    }
}

// 2048 的 16 个方块只换颜色/字号/文本,不重建对象。
static uint32_t tile_bg(uint32_t value) {
    switch (value) {
        case 2: return 0xE9E2D1;
        case 4: return 0xE5D6A8;
        case 8: return 0xF2B179;
        case 16: return 0xF2966B;
        case 32: return 0xF07C5F;
        case 64: return 0xE9583F;
        case 128: return 0xEAC07A;
        case 256: return 0xD9A94E;
        case 512: return 0x35E07E;
        case 1024: return 0x22B866;
        case 2048: return 0x158A4C;
        default: return 0x0E6B3C;
    }
}
static void g2048_update_tiles(void) {
    for (unsigned i = 0; i < G2048_CELLS; ++i) {
        uint32_t value = M.g2048.board[i];
        if (M.drawn_board[i] == value) continue;
        M.drawn_board[i] = value;
        char text[12] = "";
        const lv_font_t *font = &lv_font_montserrat_24;
        if (value) {
            int length = snprintf(text, sizeof(text), "%lu", (unsigned long)value);
            if (length > 4) font = &lv_font_montserrat_10;
            else if (length > 2) font = &lv_font_montserrat_14;
        }
        lv_obj_set_style_bg_color(M.tiles[i], lv_color_hex(value ? tile_bg(value) : UI_PANEL), 0);
        lv_obj_set_style_border_width(M.tiles[i], value ? 0 : 1, 0);
        lv_obj_set_style_text_font(M.tile_labels[i], font, 0);
        lv_obj_set_style_text_color(M.tile_labels[i],
            lv_color_hex(value <= 4 ? G2048_TILE_DARK : 0xFFFFFF), 0);
        lv_label_set_text(M.tile_labels[i], text);
        lv_obj_center(M.tile_labels[i]);
    }
}

static void games_render(void) {
    unsigned score = game_score(), best = game_best();
    if (score != M.drawn_score || best != M.drawn_best) {
        lv_label_set_text_fmt(M.score, "本局 %u   最好 %u", score, best);
        M.drawn_score = score;
        M.drawn_best = best;
    }
    if (M.id == UI_GAMES_SNAKE) {
        snake_mode_t mode = M.snake.mode;
        if (mode != M.drawn_snake_mode) {
            M.drawn_snake_mode = mode;
            switch (mode) {
                case SNAKE_READY:
                    games_overlay(true, "开始游戏", "上/下 转向\n连按上/下 侧移\n确定开始");
                    break;
                case SNAKE_PAUSED:
                    games_overlay(true, "已暂停", "确定继续");
                    break;
                case SNAKE_OVER: {
                    char detail[48];
                    snprintf(detail, sizeof(detail), "本局 %u 分\n确定再来一局",
                             (unsigned)M.snake.score);
                    games_overlay(true, "游戏结束", detail);
                    break;
                }
                default: games_overlay(false, NULL, NULL); break;
            }
        }
        lv_obj_invalidate(M.board);
    } else {
        g2048_mode_t mode = M.g2048.mode;
        if (mode != M.drawn_2048_mode) {
            M.drawn_2048_mode = mode;
            if (mode == G2048_OVER) {
                char detail[48];
                snprintf(detail, sizeof(detail), "本局 %u 分\n确定重开",
                         (unsigned)M.g2048.score);
                games_overlay(true, "无路可走", detail);
            } else games_overlay(false, NULL, NULL);
        }
        g2048_update_tiles();
    }
}

static void games_apply_keys(unsigned keys) {
    static const ui_games_key_t order[] = {UI_GAMES_KEY_BACK, UI_GAMES_KEY_OK,
        UI_GAMES_KEY_UP, UI_GAMES_KEY_DOWN, UI_GAMES_KEY_LEFT, UI_GAMES_KEY_RIGHT};
    for (unsigned i = 0; i < sizeof(order) / sizeof(order[0]); ++i) {
        if (!(keys & (1u << (unsigned)order[i]))) continue;
        if (M.id == UI_GAMES_SNAKE) {
            snake_mode_t before = M.snake.mode;
            snake_key(&M.snake, (snake_key_t)order[i]);
            // 开始/继续后从当前时刻重新计时,不补跑暂停期间的步数。
            if (M.snake.mode == SNAKE_RUNNING && before != SNAKE_RUNNING) M.last_step = lv_tick_get();
        } else {
            game2048_key(&M.g2048, (g2048_key_t)order[i]);
        }
        if (game_exit()) return;
    }
}

static void games_close(void) {
    atomic_store(&running, false);
    if (M.timer) { lv_timer_delete(M.timer); M.timer = NULL; }
    if (M.previous) lv_screen_load(M.previous);
    if (M.screen) lv_obj_delete(M.screen);
    M.screen = M.previous = M.score = M.board = M.footer = NULL;
    M.overlay = M.overlay_title = M.overlay_detail = NULL;
    for (unsigned i = 0; i < G2048_CELLS; ++i) M.tiles[i] = M.tile_labels[i] = NULL;
    if (M.exit) M.exit(M.user);
}

static void games_tick(lv_timer_t *timer) {
    (void)timer;
    unsigned keys = atomic_exchange(&pending_keys, 0);
    bool dirty = keys != 0;
    if (keys) {
        games_apply_keys(keys);
        if (game_exit()) { games_close(); return; }
    }
    if (M.id == UI_GAMES_SNAKE && M.snake.mode == SNAKE_RUNNING) {
        uint32_t now = lv_tick_get();
        if (now - M.last_step >= M.snake.period_ms) {
            M.last_step = now;
            snake_step(&M.snake);
            dirty = true;
        }
    }
    if (!dirty) return;
    report_over();
    games_render();
}

static void games_overlay_create(void) {
    M.overlay = ui_theme_panel(M.screen, 30, 104, 180, 108, true);
    lv_obj_add_flag(M.overlay, LV_OBJ_FLAG_HIDDEN);
    M.overlay_title = ui_theme_text(M.overlay, "", 10, 10, 160, &ui_font_title, UI_ACCENT);
    lv_obj_set_style_text_align(M.overlay_title, LV_TEXT_ALIGN_CENTER, 0);
    M.overlay_detail = ui_theme_text(M.overlay, "", 10, 42, 160, &ui_font_caption, UI_INK);
    lv_obj_set_style_text_align(M.overlay_detail, LV_TEXT_ALIGN_CENTER, 0);
}
static void snake_layout(void) {
    M.screen = ui_theme_screen();
    ui_theme_text(M.screen, UI_GAMES_SNAKE_TITLE, 14, 4, 150, &ui_font_title, UI_INK);
    M.score = ui_theme_text(M.screen, "", 14, 30, 212, &ui_font_body, UI_MUTED);
    M.board = lv_obj_create(M.screen);
    lv_obj_remove_style_all(M.board);
    lv_obj_set_pos(M.board, SNAKE_BOARD_X, SNAKE_BOARD_Y);
    lv_obj_set_size(M.board, SNAKE_BOARD_PX, SNAKE_BOARD_PX);
    lv_obj_set_style_bg_color(M.board, lv_color_hex(UI_PANEL), 0);
    lv_obj_set_style_bg_opa(M.board, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(M.board, 1, 0);
    lv_obj_set_style_border_color(M.board, lv_color_hex(UI_LINE), 0);
    lv_obj_set_style_radius(M.board, 6, 0);
    lv_obj_remove_flag(M.board, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(M.board, snake_draw, LV_EVENT_DRAW_MAIN, NULL);
    M.footer = ui_theme_text(M.screen, "确定 暂停/继续\n长按确定 返回", 12, 274, 216,
                             &ui_font_caption, UI_MUTED);
    lv_obj_set_style_text_align(M.footer, LV_TEXT_ALIGN_CENTER, 0);
    games_overlay_create();
}
static void g2048_layout(void) {
    M.screen = ui_theme_screen();
    ui_theme_text(M.screen, "2048", 14, 2, 140, &lv_font_montserrat_28, UI_ACCENT);
    M.score = ui_theme_text(M.screen, "", 14, 32, 212, &ui_font_body, UI_MUTED);
    for (unsigned row = 0; row < G2048_SIZE; ++row) {
        for (unsigned col = 0; col < G2048_SIZE; ++col) {
            unsigned i = row * G2048_SIZE + col;
            M.tiles[i] = ui_theme_panel(M.screen, G2048_BOARD_X + (int)col * G2048_TILE_STEP,
                                        G2048_BOARD_Y + (int)row * G2048_TILE_STEP,
                                        G2048_TILE_PX, G2048_TILE_PX, false);
            lv_obj_set_style_radius(M.tiles[i], 6, 0);
            M.tile_labels[i] = lv_label_create(M.tiles[i]);
            lv_label_set_text(M.tile_labels[i], "");
            lv_obj_set_style_text_font(M.tile_labels[i], &lv_font_montserrat_24, 0);
            lv_obj_center(M.tile_labels[i]);
            M.drawn_board[i] = UINT_MAX;
        }
    }
    M.footer = ui_theme_text(M.screen, "上/下 移动   连按上/下 侧移\n确定 重开   长按确定 返回",
                             12, 274, 216, &ui_font_caption, UI_MUTED);
    lv_obj_set_style_text_align(M.footer, LV_TEXT_ALIGN_CENTER, 0);
    games_overlay_create();
}
void ui_games_open(ui_games_id_t game, unsigned best, ui_games_exit_cb_t exit, void *user) {
    if (atomic_load(&running)) return;
    memset(&M, 0, sizeof(M));
    M.id = game;
    M.previous = lv_screen_active();
    M.exit = exit;
    M.user = user;
    M.drawn_score = M.drawn_best = UINT_MAX;
    M.drawn_snake_mode = (snake_mode_t)0xFF;
    M.drawn_2048_mode = (g2048_mode_t)0xFF;
    M.last_step = lv_tick_get();
    atomic_store(&pending_keys, 0);
    if (game == UI_GAMES_SNAKE) {
        snake_init(&M.snake, best > UINT16_MAX ? UINT16_MAX : (uint16_t)best,
                   lv_tick_get() ^ 0xA5A5A5A5u);
        snake_layout();
    } else {
        game2048_init(&M.g2048, best, lv_tick_get() ^ 0x5A5A5A5Au);
        g2048_layout();
    }
    lv_obj_set_style_clip_corner(M.screen, false, 0);
    lv_obj_set_style_radius(M.screen, 0, 0);
    report_over();
    games_render();
    lv_screen_load(M.screen);
    M.timer = lv_timer_create(games_tick, GAMES_TICK_MS, NULL);
    atomic_store(&running, true);
}
void ui_games_key(ui_games_key_t key) {
    if (!atomic_load(&running)) return;
    atomic_fetch_or(&pending_keys, 1u << (unsigned)key);
}
void ui_games_pause_for_sleep(void) {
    if (!atomic_load(&running)) return;
    atomic_store(&pending_keys, 0);
    if (M.id == UI_GAMES_SNAKE && M.snake.mode == SNAKE_RUNNING) {
        snake_key(&M.snake, SNAKE_KEY_OK);
        games_render();
    }
}
#ifdef UI_GAMES_PREVIEW
void ui_games_preview_finish(unsigned score) {
    if (!atomic_load(&running)) return;
    if (M.id == UI_GAMES_SNAKE) {
        M.snake.mode = SNAKE_OVER;
        M.snake.score = (uint16_t)(score > UINT16_MAX ? UINT16_MAX : score);
        if (M.snake.score > M.snake.best) M.snake.best = M.snake.score;
    } else {
        M.g2048.mode = G2048_OVER;
        M.g2048.score = score;
        if (score > M.g2048.best) M.g2048.best = score;
    }
    M.over_reported = true;
    games_render();
}
#endif
