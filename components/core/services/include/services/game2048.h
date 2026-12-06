#pragma once
#include <stdbool.h>
#include <stdint.h>

// 4x4 2048 纯逻辑(无 LVGL、无堆分配)。
//   上/下       = 向上/向下移动
//   双击上/下   = 向左/向右移动
//   确定短按    = 重开(任意时刻)
//   确定长按    = 返回玩法菜单(UI 层映射为 G2048_KEY_BACK)
enum { G2048_SIZE = 4, G2048_CELLS = G2048_SIZE * G2048_SIZE };
typedef enum { G2048_RUNNING, G2048_OVER, G2048_EXIT } g2048_mode_t;
typedef enum { G2048_UP, G2048_DOWN, G2048_LEFT, G2048_RIGHT } g2048_dir_t;
typedef enum { G2048_KEY_UP, G2048_KEY_DOWN, G2048_KEY_LEFT, G2048_KEY_RIGHT,
               G2048_KEY_OK, G2048_KEY_BACK } g2048_key_t;
typedef struct {
    g2048_mode_t mode;
    uint32_t board[G2048_CELLS];  // 0 = 空格,否则为 2 的幂
    uint32_t score, best;
    uint32_t rng;
} game2048_t;

// best 为 NVS 里持久化的历史最高分;seed 为 0 时使用固定种子。
void game2048_init(game2048_t *game, uint32_t best, uint32_t seed);
// 应用一个语义按键。
void game2048_key(game2048_t *game, g2048_key_t key);
// 执行一次滑动。棋盘没有变化时返回 false(不生成新方块)。
bool game2048_move(game2048_t *game, g2048_dir_t dir);
// 是否还有合法移动(有空格或有相邻相同方块)。
bool game2048_can_move(const game2048_t *game);
