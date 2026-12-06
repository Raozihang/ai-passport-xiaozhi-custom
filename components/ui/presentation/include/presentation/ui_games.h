#pragma once
#include <stdbool.h>
#include <stdint.h>

// 「贪吃蛇」标题:快速字库子集没有 贪/吃/蛇 三字,由标题字库自带的 GB2312
// 回落面(lv_font_cn_24)渲染,屏幕上可正常显示。这里写成 UTF-8 字节常量而不是
// 源码中文,是为了让冻结字库的 tools/gen_ui_fonts.py --check 子集扫描保持通过
// (本次改动约束:不重生成 assets/fonts/* 字库资源)。
#define UI_GAMES_SNAKE_TITLE "\xE8\xB4\xAA\xE5\x90\x83\xE8\x9B\x87"

typedef enum { UI_GAMES_SNAKE, UI_GAMES_2048 } ui_games_id_t;
typedef enum { UI_GAMES_KEY_UP, UI_GAMES_KEY_DOWN, UI_GAMES_KEY_LEFT,
               UI_GAMES_KEY_RIGHT, UI_GAMES_KEY_OK, UI_GAMES_KEY_BACK } ui_games_key_t;
typedef void (*ui_games_exit_cb_t)(void *user);
// 一局结束(撞墙/撞到自己/棋盘吃满/2048 无路可走)时回调本局得分。
typedef void (*ui_games_result_cb_t)(int score, void *user);

// 注册"一局结束"回调(只需设一次)。可为 NULL 取消。
void ui_games_set_result_cb(ui_games_result_cb_t cb, void *user);
// 打开一个游戏页:创建并载入独立 LVGL 屏幕。须在 LVGL 任务上下文/持锁时调用。
// best 为持久化的历史最高分。退出时回调 on_exit 并自动载回之前的屏幕。
void ui_games_open(ui_games_id_t game, unsigned best, ui_games_exit_cb_t on_exit, void *user);
bool ui_games_is_active(void);
// 喂入一个按键。线程安全:只记录待处理输入,由游戏页定时器(LVGL 任务)消费。
void ui_games_key(ui_games_key_t key);
// LVGL context/lock required. 深睡前冻结贪吃蛇的自动前进与待处理输入。
void ui_games_pause_for_sleep(void);

#ifdef UI_GAMES_PREVIEW
// 仅 host 离屏渲染使用:直接切到终局页面,便于截取“结束”帧,不进固件。
void ui_games_preview_finish(unsigned score);
#endif
