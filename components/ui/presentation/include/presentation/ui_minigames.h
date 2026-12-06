#pragma once
#include <stdbool.h>
#include <stdint.h>

// 「更多游戏」合集页(列表 + 10 个独立小游戏页)。逻辑在
// services/minigames.c,本层只做按键转发与绘制。
// 按键顺序必须与 services/minigames.h 的 mg_key_t 完全一致(UI 按位转发)。
typedef enum {
    UI_MG_KEY_UP, UI_MG_KEY_DOWN, UI_MG_KEY_LEFT, UI_MG_KEY_RIGHT,
    UI_MG_KEY_OK, UI_MG_KEY_BACK, UI_MG_KEY_UP_HOLD, UI_MG_KEY_DOWN_HOLD
} ui_mg_key_t;
typedef void (*ui_minigames_exit_cb_t)(void *user);
// 一局结束时回调本局得分(与既有小游戏共用落盘通道)。
typedef void (*ui_minigames_result_cb_t)(int score, void *user);

// 注册"一局结束"回调(只需设置一次,可为 NULL)。
void ui_minigames_set_result_cb(ui_minigames_result_cb_t cb, void *user);
// 打开合集列表页。必须在 LVGL 任务上下文持锁调用。best 为持久化的最高分。
void ui_minigames_open(unsigned best, ui_minigames_exit_cb_t exit, void *user);
bool ui_minigames_is_active(void);
// 投递一个按键。线程安全:只记录待处理输入,由页面自己的 LVGL 定时器消费。
void ui_minigames_key(ui_mg_key_t key);
// LVGL context/lock required. 深睡前冻结当前局面。
void ui_minigames_pause_for_sleep(void);

#ifdef UI_MG_PREVIEW
// host 离屏渲染用:直接打开第 index 个游戏页 / 切到结束浮层。
void ui_minigames_preview_open(unsigned index);
void ui_minigames_preview_finish(unsigned score);
#endif
