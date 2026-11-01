/**
 * @file page_album.c
 * @brief 相册页空态: 无卡 / 无照片 / 文件全坏时的提示卡。
 *
 * 照片本身不走页面渲染: .ink 与帧缓冲同布局, app_main 在挂载窗口里
 * 直拷进 s_fb (零转换), 相册页有照片可显示时不经过这里。
 */
#include <string.h>

#include "layout.h"
#include "ui.h"
#include "ui_util.h"

/* 居中提示卡: 640x240, 与主页卡片同圆角 */
#define ALBUM_CARD_W 640
#define ALBUM_CARD_H 240
#define ALBUM_CARD_X ((LAYOUT_W - ALBUM_CARD_W) / 2)
#define ALBUM_CARD_Y ((LAYOUT_H - ALBUM_CARD_H) / 2)

/** 卡片里的相框小图标 (黑线框 + 山与太阳), 64x48 */
static void draw_photo_icon(canvas_t *c, int x, int y)
{
    cv_frame(c, x, y, 64, 48, 1);
    cv_frame(c, x + 2, y + 2, 60, 44, 1);
    cv_circle(c, x + 16, y + 14, 4, 1);
    /* 远山 (折线) + 近山 */
    cv_line(c, x + 8, y + 38, x + 26, y + 18, 1);
    cv_line(c, x + 26, y + 18, x + 40, y + 38, 1);
    cv_line(c, x + 28, y + 38, x + 42, y + 24, 1);
    cv_line(c, x + 42, y + 24, x + 56, y + 38, 1);
    cv_hline(c, x + 6, y + 39, 52, 1);
}

void page_album_empty(canvas_t *c, const ui_state_t *st, bool files_bad)
{
    const font_t *title = layout_font_title();
    const font_t *body = layout_font_body();

    cv_fill_level(c, LAYOUT_BG_LEVEL);

    const char *main_text;
    const char *sub_text;
    if (files_bad) {
        main_text = "照片文件都无法读取";
        sub_text = "在配置面板重新上传，或用 tools/albumgen 重新生成";
    } else if (!st->bar.sd_valid) {
        main_text = "未检测到 SD 卡";
        sub_text = "插卡，或在配置面板把照片上传到机身存储";
    } else {
        main_text = "还没有照片";
        sub_text = "长按 左+右 进配置面板上传，或用 tools/albumgen 转换后拷入";
    }

    ui_card(c, ALBUM_CARD_X, ALBUM_CARD_Y, ALBUM_CARD_W, ALBUM_CARD_H);
    ui_titlebar(c, ALBUM_CARD_X, ALBUM_CARD_Y, ALBUM_CARD_W, "相册");

    draw_photo_icon(c, LAYOUT_W / 2 - 32, ALBUM_CARD_Y + 74);
    ui_text_center(c, LAYOUT_W / 2, ALBUM_CARD_Y + 142, main_text, title, 1);
    ui_text_center(c, LAYOUT_W / 2, ALBUM_CARD_Y + 176, sub_text, body, 1);
}
