// components/ui/presentation/include/presentation/ui_card.h
#pragma once
#include <stdbool.h>

// 名片页（覆盖页）。进入时记录当前屏、新建一屏并载入；退出时载回原屏再删除新屏，
// 与 ui_pet 的覆盖页模式一致。视觉对齐网页版 NFC 名片（深色渐变、圆头像、
// 姓名/学校/专业、微信二维码）。对象全部在打开时创建、关闭时整屏删除，
// 无定时器/动画，因此反复进出不会留下残留对象。
// 涉及 LVGL 对象的函数须在 LVGL 任务上下文/持锁时调用。
void ui_card_open(void);

// 关闭名片页并载回打开前的屏幕。未打开时为空操作。须持 LVGL 锁。
void ui_card_close(void);

// 是否处于名片页。
bool ui_card_is_active(void);
