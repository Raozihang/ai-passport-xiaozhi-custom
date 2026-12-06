#pragma once
#include <stdbool.h>
#include <stdint.h>

// 「更多游戏」合集:10 款小游戏的纯逻辑(无 LVGL、无堆分配、无全局状态)。
// UI 层只负责把按键喂进来、每 20ms 调一次 mg_step()、把状态画到屏幕上,
// 因此全部规则都可以在 host 上直接单元测试。
//
// 统一操作语义(与既有贪吃蛇/2048 一致,由 app_plays.c 生成):
//   单击 上/下 = 上/下;双击 上/下 = 左/右;
//   确定 = 动作/暂停/重开;长按确定 = 返回列表(MG_KEY_BACK);
//   长按上/下 = 游戏内附加动作(扫雷插旗用 MG_KEY_UP_HOLD)。
typedef enum {
    MG_TETRIS, MG_BREAKOUT, MG_MINES, MG_GOMOKU, MG_MEMORY,
    MG_WHACK, MG_SHOOTER, MG_SOKOBAN, MG_PUZZLE, MG_TICTACTOE, MG_COUNT
} mg_id_t;
typedef enum { MG_READY, MG_RUNNING, MG_PAUSED, MG_OVER, MG_EXIT } mg_mode_t;
typedef enum {
    MG_KEY_UP, MG_KEY_DOWN, MG_KEY_LEFT, MG_KEY_RIGHT,
    MG_KEY_OK, MG_KEY_BACK, MG_KEY_UP_HOLD, MG_KEY_DOWN_HOLD
} mg_key_t;

enum {
    MG_TETRIS_W = 10, MG_TETRIS_H = 16,
    MG_CELLS = 81,        // 9x9:扫雷 / 五子棋
    MG_SOKO_W = 7, MG_SOKO_CELLS = 49, MG_SOKO_LEVELS = 5,
    // 打砖块版面(与 UI 绘制共用同一组常量,避免两处数字漂移)
    MG_BRK_COLS = 6, MG_BRK_ROWS = 4, MG_BRK_X0 = 6, MG_BRK_Y0 = 10,
    MG_BRK_CW = 39, MG_BRK_CH = 16, MG_BRK_PW = 44,
};

typedef struct {
    uint8_t id, mode;
    uint16_t score, best;
    uint16_t ms;      // 本局累计毫秒(倒计时与节奏基准)
    uint16_t acc;     // 当前节奏累计毫秒
    uint8_t cursor;   // 光标格子
    uint8_t aux, aux2;
    uint32_t rng;
    union {
        struct { uint8_t b[MG_TETRIS_W * MG_TETRIS_H]; int8_t x, y; uint8_t piece, rot; } tetris;
        struct { uint32_t bricks; int16_t bx, by; int8_t vx, vy; int16_t px; } brk;
        struct { uint8_t cell[MG_CELLS]; } mine;
        struct { uint8_t b[MG_CELLS]; } gmk;
        struct { uint8_t card[16]; uint8_t hide; } mem;
        struct { uint8_t mole; uint16_t left; } whack;
        struct { int16_t px, ex[5], ey[5], bux[3], buy[3]; } ship;
        struct { uint8_t b[MG_SOKO_CELLS]; } soko;
        struct { uint8_t t[9]; uint16_t moves; } puz;
        struct { uint8_t b[9]; } ttt;
    } u;
} mg_game_t;

// 当前俄罗斯方块 4 个盒内格(0..15),供 UI 绘制落块。
void mg_tetris_cells(const mg_game_t *g, uint8_t out[4]);
// 扫雷某格周围 8 格的雷数(0..8)。
unsigned mg_mines_near(const mg_game_t *g, unsigned cell);

// best 为 NVS 里持久化的历史最高分。首屏停在 READY,按确定开始。
void mg_init(mg_game_t *g, mg_id_t id, uint16_t best, uint32_t seed);
// 应用一个语义按键。
void mg_key(mg_game_t *g, mg_key_t key);
// 推进一帧(标称 20ms)。仅定时类游戏会改变状态。
void mg_step(mg_game_t *g);
