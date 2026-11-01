/**
 * @file canvas.h
 * @brief 2bpp 帧缓冲绘制原语 (左上原点, 4 级灰阶)
 *
 * 每个像素 2 bit: 0=黑, 1=深灰, 2=浅灰, 3=白。绘制接口保留 black 语义
 * (1 -> 0 黑, 0 -> 3 白), 背景等中间灰用 cv_fill_level / cv_set_level。
 */
#pragma once

#include <stdint.h>

#include "font.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *buf;
    int w;
    int h;
    int stride; /* 字节/行 = ceil(w/4) (2bpp), 与 EPD_FB_BYTES 同口径 */
} canvas_t;

void cv_init(canvas_t *c, uint8_t *buf, int w, int h);

/** 全画布填色: black=1 全黑, 0 全白 */
void cv_clear(canvas_t *c, int black);

/** 全画布填 4 级灰阶 (0..3) */
void cv_fill_level(canvas_t *c, int level);

/** 写单个像素的灰阶 (0..3) */
void cv_set_level(canvas_t *c, int x, int y, int level);

/** 矩形区域填 4 级灰阶 */
void cv_fill_level_rect(canvas_t *c, int x, int y, int w, int h, int level);

void cv_pixel(canvas_t *c, int x, int y, int black);
void cv_hline(canvas_t *c, int x, int y, int len, int black);
void cv_vline(canvas_t *c, int x, int y, int len, int black);
void cv_fill_rect(canvas_t *c, int x, int y, int w, int h, int black);
void cv_frame(canvas_t *c, int x, int y, int w, int h, int black);

void cv_line(canvas_t *c, int x0, int y0, int x1, int y1, int black);
void cv_fill_circle(canvas_t *c, int cx, int cy, int r, int black);
void cv_circle(canvas_t *c, int cx, int cy, int r, int black);

/** 圆角矩形填充 (r 建议 6..12) */
void cv_round_rect(canvas_t *c, int x, int y, int w, int h, int r, int black);


/** 画一段 UTF-8 文本, y 为行顶。缺字跳过, 不画方框。 */
void cv_text(canvas_t *c, int x, int y, const char *utf8, const font_t *f, int black);

/** 同 cv_text, 但每个字形后额外加 tracking 像素 (负值收紧, 如大号时间) */
void cv_text_track(canvas_t *c, int x, int y, const char *utf8, const font_t *f, int black,
                   int tracking);

/** 文本像素宽度 (不含行间距) */
int cv_text_w(const char *utf8, const font_t *f);

#ifdef __cplusplus
}
#endif
