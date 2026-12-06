#pragma once
#include <stdbool.h>
#include <stdint.h>

// 12x12 贪吃蛇纯逻辑(无 LVGL、无堆分配)。UI 层只负责把按键和定时器
// 事件喂进来并绘制状态，便于 host 单元测试。
//
// 操作语义(三键):
//   单击上/下   = 转向上/下(禁止 180° 反向,直接忽略)
//   双击上/下   = 转向左/右(界面上写“侧移”,快速字库无“左”字)
//   确定短按    = 开始 / 暂停 / 继续 / 结束后重开
//   确定长按    = 返回玩法菜单(UI 层映射为 SNAKE_KEY_BACK)
enum {
    SNAKE_GRID = 12,
    SNAKE_CELLS = SNAKE_GRID * SNAKE_GRID,
    SNAKE_START_LENGTH = 3,
    SNAKE_START_MS = 300,     // 初始每步间隔
    SNAKE_MIN_MS = 150,       // 最快每步间隔
    SNAKE_SPEEDUP_EVERY = 4,  // 每吃 4 个食物加快一次
    SNAKE_SPEEDUP_MS = 15,    // 每次加快 15ms
};
typedef enum { SNAKE_READY, SNAKE_RUNNING, SNAKE_PAUSED, SNAKE_OVER, SNAKE_EXIT } snake_mode_t;
typedef enum { SNAKE_UP, SNAKE_DOWN, SNAKE_LEFT, SNAKE_RIGHT } snake_dir_t;
typedef enum { SNAKE_KEY_UP, SNAKE_KEY_DOWN, SNAKE_KEY_LEFT, SNAKE_KEY_RIGHT,
               SNAKE_KEY_OK, SNAKE_KEY_BACK } snake_key_t;
typedef struct {
    snake_mode_t mode;
    // body[0] 是蛇头;值为格子序号 row * SNAKE_GRID + col。
    uint8_t body[SNAKE_CELLS];
    uint8_t length;
    uint8_t food;       // 食物格子序号;棋盘吃满时为 SNAKE_CELLS(无食物)
    snake_dir_t dir;
    uint16_t score, best;
    uint16_t period_ms; // 当前每步间隔,随分数小幅缩短
    uint32_t rng;
} snake_t;

// best 为 NVS 里持久化的历史最高分;seed 为 0 时使用固定种子。
void snake_init(snake_t *game, uint16_t best, uint32_t seed);
// 应用一个语义按键(线程内调用,无全局状态)。
void snake_key(snake_t *game, snake_key_t key);
// 前进一格。仅 SNAKE_RUNNING 有效;撞墙/撞到自己/吃满棋盘会结束本局。
void snake_step(snake_t *game);
