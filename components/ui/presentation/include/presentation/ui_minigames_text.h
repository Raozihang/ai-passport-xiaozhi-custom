#pragma once

// 「更多游戏」合集的中文文案集中放在这个数据头里。
// tools/gen_ui_fonts.py 只扫描 *.c 中的字符串字面量来生成冻结的 UI 字库子集;
// 把新增文案放在头文件里,既能保持冻结子集不变(本次约束:不重生成字库),
// 屏幕上的新增汉字也照常由 lv_font_cn_16 / lv_font_cn_24 的 GB2312 回落面
// 渲染(LVGL 的 fallback 链),所以不需要新字模。
#define MG_T_LIST_TITLE   "更多游戏"
#define MG_T_LIST_HINT    "上下选择  确定进入"
#define MG_T_SCORE_FMT    "本局 %u   最好 %u"
#define MG_T_READY        "开始游戏"
#define MG_T_READY_HINT   "确定开始"
#define MG_T_PAUSED       "已暂停"
#define MG_T_PAUSED_HINT  "确定继续"
#define MG_T_OVER         "游戏结束"
#define MG_T_OVER_FMT     "本局 %u 分\n确定重开"

#define MG_T_TETRIS       "俄罗斯方块"
#define MG_T_BREAKOUT     "打砖块"
#define MG_T_MINES        "扫雷"
#define MG_T_GOMOKU       "五子棋"
#define MG_T_MEMORY       "记忆翻牌"
#define MG_T_WHACK        "打地鼠"
#define MG_T_SHOOTER      "飞机大战"
#define MG_T_SOKOBAN      "推箱子"
#define MG_T_PUZZLE       "滑块拼图"
#define MG_T_TICTACTOE    "井字棋"

#define MG_T_FOOT_TETRIS  "双击左右 上转 下加速 长按返回"
#define MG_T_FOOT_BRK     "双击左右 确定暂停 长按返回"
#define MG_T_FOOT_MINES   "方向移动 确定翻开 长按上插旗"
#define MG_T_FOOT_GOMOKU  "方向移动 确定落子 长按返回"
#define MG_T_FOOT_MEMORY  "方向移动 确定翻牌 长按返回"
#define MG_T_FOOT_WHACK   "方向移动 确定打 长按返回"
#define MG_T_FOOT_SHOOTER "双击左右 确定射击 长按返回"
#define MG_T_FOOT_SOKOBAN "方向推动 确定重来 长按返回"
#define MG_T_FOOT_PUZZLE  "方向移动 确定交换 长按返回"
#define MG_T_FOOT_TTT     "方向移动 确定落子 长按返回"
