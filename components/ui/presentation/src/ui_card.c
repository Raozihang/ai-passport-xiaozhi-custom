// components/ui/presentation/src/ui_card.c —— 名片页（覆盖页）
// 视觉对齐网页版 NFC 名片：深蓝紫渐变 + 顶部紫/底部青环境光 + 圆形头像 +
// 姓名 + 学校/专业 + 深色圆角底板衬托的白底微信二维码 + 底部提示。
// 对象预算整页 11 个：
//   1 屏 + 2 条环境光渐变带 + 2 张图（头像/二维码）+ 4 个文本 + 1 个二维码底板
//   + 1 圈头像描边。无定时器、无动画、无阴影/模糊/画布/中间图层；关闭时整屏删除，
//   LVGL 递归释放全部子对象，因此反复进出不会残留对象，也不长期占用绘制缓冲。
// 图片是 Flash 常量（tools/gen_card_assets.py 生成）：
//   56x56 RGB565A8 圆头像（RGB565 平面 + 圆形 A8 遮罩）= 9,408 B，
//   129x129 I1 1bpp 白底二维码（37x37 模块，3px/模块，3 模块白色静区；
//   LVGL 9.5 的 indexed 变量图像要求调色板在数据开头，共 8 + 129*17 = 2,201 B），
//   白底二维码再内缩 9px 放进半透明深色圆角底板，避免整块白块直接压在背景上。
#include "presentation/ui_card.h"
#include "presentation/ui_theme.h"
#include "lvgl.h"
#include "ui_card_assets.inc"

#define CARD_TOP    0xFFF6EA    // 网页 --bg
#define CARD_BOTTOM 0xF9E3EC    // 网页 --bg-2
#define CARD_INK    0x4B4A66    // 姓名：网页 h1 纯白
#define CARD_MUTED  0x6E6C8A    // 学校/专业：网页 bio 提亮
#define CARD_FOOT   0x9A98B3    // 底部提示：网页 foot 提亮
// 环境光改用两条整屏宽的竖向渐变带（不透明、无模糊，接缝处颜色相同）：
// 顶部紫光 = 网页 --accent 18% 叠加在 --bg 上；底部青光 = 青色 15% 叠加在 --bg-2 上。
#define CARD_GLOW_TOP    0xFBE0E7
#define CARD_GLOW_BOTTOM 0xE4D8F7

// 240x320 布局（全部水平居中，56px 头像后整体上移保持居中）：
// 头像 56x56 @ (92,8)，姓名 y=67，学校 y=91，专业 y=107，
// 二维码底板 147x147 @ (46,130)（二维码 129x129 @ (55,139)），提示 y=288。
#define AVATAR_X 92
#define AVATAR_Y 8
#define NAME_Y   67
#define SCHOOL_Y 91
#define BIO_Y    107
#define PANEL_W  147
#define PANEL_X  ((240 - PANEL_W) / 2)
#define PANEL_Y  130
#define QR_INSET 9
#define QR_X     (PANEL_X + QR_INSET)
#define QR_Y     (PANEL_Y + QR_INSET)
#define FOOT_Y   288
#define TEXT_W   216
#define SCREEN_W 240

#define RING_OPA   71           // 头像描边 ≈ 白色 28%
#define PANEL_OPA  15           // 底板 ≈ 白色 6%（网页 rgba(255,255,255,.06)）
#define GLOW_H     160          // 两条环境光各占半屏，y=160 处同为 #0B1020

static const lv_image_dsc_t card_avatar = {
  .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,
             .w = UI_CARD_AVATAR_SIZE, .h = UI_CARD_AVATAR_SIZE,
             .stride = UI_CARD_AVATAR_SIZE * 2},
  .data_size = sizeof ui_card_avatar,
  .data = ui_card_avatar
};

static const lv_image_dsc_t card_qr = {
  .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I1,
             .w = UI_CARD_QR_SIZE, .h = UI_CARD_QR_SIZE,
             .stride = (UI_CARD_QR_SIZE + 7) / 8},
  .data_size = sizeof ui_card_qr,
  .data = ui_card_qr
};

static struct {
  bool active;
  lv_obj_t *screen, *previous;
} S;

// 板级 SCREEN_LOADED 会给每个屏加 30px 圆角 + clip_corner。整屏 clip_corner 需要
// 中间图层缓冲（board_config.h 记录过池峰值代价），而名片内容只有深色渐变，
// 故与 ui_xiaozhi 相同：保留圆角，关闭整屏裁剪，避免额外几十 KB 的临时分配。
static void screen_loaded(lv_event_t *event) {
  lv_obj_t *screen = lv_event_get_target_obj(event);
  if (lv_obj_get_style_radius(screen, LV_PART_MAIN) <= 30)
    lv_obj_set_style_clip_corner(screen, false, LV_PART_MAIN);
}

static lv_obj_t *glow_band(lv_obj_t *parent, int y, uint32_t from, uint32_t to) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, 0, y);
  lv_obj_set_size(o, SCREEN_W, GLOW_H);
  lv_obj_set_style_bg_color(o, lv_color_hex(from), 0);
  lv_obj_set_style_bg_grad_color(o, lv_color_hex(to), 0);
  lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *s, int y, const lv_font_t *font,
                      uint32_t color) {
  lv_obj_t *label = ui_theme_text(parent, s, (SCREEN_W - TEXT_W) / 2, y, TEXT_W, font, color);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  return label;
}

static void build(void) {
  S.screen = ui_theme_screen();
  lv_obj_set_style_bg_color(S.screen, lv_color_hex(CARD_TOP), 0);
  lv_obj_set_style_bg_grad_color(S.screen, lv_color_hex(CARD_BOTTOM), 0);
  lv_obj_set_style_bg_grad_dir(S.screen, LV_GRAD_DIR_VER, 0);
  lv_obj_add_event_cb(S.screen, screen_loaded, LV_EVENT_SCREEN_LOADED, NULL);

  // 环境光：两条整屏宽的竖向渐变带。接缝（y=160）两侧同为 #0B1020，
  // 上下边缘正好落在屏幕边界，因此看不到硬边；不使用模糊/阴影。
  glow_band(S.screen, 0, CARD_GLOW_TOP, CARD_TOP);
  glow_band(S.screen, GLOW_H, CARD_TOP, CARD_GLOW_BOTTOM);

  lv_obj_t *avatar = lv_image_create(S.screen);
  lv_image_set_src(avatar, &card_avatar);
  lv_obj_set_pos(avatar, AVATAR_X, AVATAR_Y);

  lv_obj_t *ring = lv_obj_create(S.screen);
  lv_obj_remove_style_all(ring);
  lv_obj_set_pos(ring, AVATAR_X - 2, AVATAR_Y - 2);
  lv_obj_set_size(ring, UI_CARD_AVATAR_SIZE + 4, UI_CARD_AVATAR_SIZE + 4);
  lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(ring, 2, 0);
  lv_obj_set_style_border_color(ring, lv_color_hex(0xE88AA2), 0);
  lv_obj_set_style_border_opa(ring, RING_OPA, 0);
  lv_obj_remove_flag(ring, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *name = text(S.screen, "饶梓航", NAME_Y, &ui_font_title, CARD_INK);
  // 20px 中文字形来自仓库自带的 nickname fallback；加一点字距让三字更饱满。
  lv_obj_set_style_text_letter_space(name, 2, 0);

  text(S.screen, "Birmingham University", SCHOOL_Y, &ui_font_caption, CARD_MUTED);
  text(S.screen, "AI & CS", BIO_Y, &ui_font_caption, CARD_MUTED);

  // 深色圆角底板：抬亮 6% + 顶部 1px 高光，让白色二维码像嵌在一张卡片里。
  lv_obj_t *panel = lv_obj_create(S.screen);
  lv_obj_remove_style_all(panel);
  lv_obj_set_pos(panel, PANEL_X, PANEL_Y);
  lv_obj_set_size(panel, PANEL_W, PANEL_W);
  lv_obj_set_style_radius(panel, 16, 0);
  lv_obj_set_style_bg_color(panel, lv_color_hex(0xFFFFFF), 0);
  lv_obj_set_style_bg_opa(panel, PANEL_OPA, 0);
  lv_obj_set_style_border_width(panel, 1, 0);
  lv_obj_set_style_border_side(panel, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_color(panel, lv_color_hex(0xF2D9E2), 0);
  lv_obj_set_style_border_opa(panel, 56, 0);   // 顶部高光 ≈ 白色 22%
  lv_obj_remove_flag(panel, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *qr = lv_image_create(S.screen);
  lv_image_set_src(qr, &card_qr);
  lv_obj_set_pos(qr, QR_X, QR_Y);

  text(S.screen, "微信扫码加我", FOOT_Y, &ui_font_caption, CARD_FOOT);
}

void ui_card_open(void) {
  if (S.active) return;
  S.previous = lv_screen_active();
  build();
  lv_screen_load(S.screen);
  S.active = true;
}

void ui_card_close(void) {
  if (!S.active) return;
  if (S.previous && lv_obj_is_valid(S.previous))
    lv_screen_load(S.previous);
  if (S.screen) lv_obj_delete(S.screen);
  S.screen = S.previous = NULL;
  S.active = false;
}

bool ui_card_is_active(void) { return S.active; }
