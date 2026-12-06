#pragma once
#include <stdbool.h>

// 「工具箱」合集页:列表 + 秒表 + 日历。
// 线程模型与 ui_games 相同:ui_tools_key 只记录待处理按键,由页面自身
// LVGL 定时器消费;逻辑在 services/tools.c 中,host 可测。
// 中文字面以 UTF-8 字节常量给出:冻结字库的 --check 子集扫描不解析头文件,
// 屏幕上的新字由标题/正文字库自带的 GB2312 回落面(lv_font_cn_24/16)渲染。
#define UI_TOOLS_TITLE "\xE5\xB7\xA5\xE5\x85\xB7\xE7\xAE\xB1"      // 工具箱
#define UI_TOOLS_STOPWATCH "\xE7\xA7\x92\xE8\xA1\xA8"               // 秒表
#define UI_TOOLS_CALENDAR "\xE6\x97\xA5\xE5\x8E\x86"                // 日历
#define UI_TOOLS_WORLD_CLOCK "\xE4\xB8\x96\xE7\x95\x8C\xE6\x97\xB6\xE9\x92\x9F"  // 世界时钟

typedef enum { UI_TOOLS_KEY_UP, UI_TOOLS_KEY_DOWN, UI_TOOLS_KEY_LEFT,
               UI_TOOLS_KEY_RIGHT, UI_TOOLS_KEY_OK, UI_TOOLS_KEY_BACK } ui_tools_key_t;
typedef void (*ui_tools_exit_cb_t)(void *user);

// 打开工具箱列表页(创建并载入独立屏幕)。须在 LVGL 任务上下文/持锁时调用。
void ui_tools_open(ui_tools_exit_cb_t on_exit, void *user);
bool ui_tools_is_active(void);
// 线程安全:只记录输入,由页面定时器消费。
void ui_tools_key(ui_tools_key_t key);
// LVGL context/lock required. 深睡前冻结秒表并丢弃待处理输入。
void ui_tools_pause_for_sleep(void);
