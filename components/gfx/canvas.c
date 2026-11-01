#include <string.h>

#include "canvas.h"

void cv_init(canvas_t *c, uint8_t *buf, int w, int h)
{
    c->buf = buf;
    c->w = w;
    c->h = h;
    /* 2bpp: 4 像素/字节; 向上取整, 宽度不是 4 的倍数也不丢最右像素列
     * (行尾可能闲置半字节)。缓冲大小按 EPD_FB_BYTES 同口径预留。 */
    c->stride = (w + 3) / 4;
}

void cv_fill_level(canvas_t *c, int level)
{
    uint8_t g = (uint8_t)(level & 3);
    uint8_t fill = (uint8_t)((g << 6) | (g << 4) | (g << 2) | g);
    memset(c->buf, fill, (size_t)c->stride * c->h);
}

void cv_clear(canvas_t *c, int black)
{
    cv_fill_level(c, black ? 0 : 3);
}

void cv_set_level(canvas_t *c, int x, int y, int level)
{
    if (x < 0 || y < 0 || x >= c->w || y >= c->h) {
        return;
    }
    uint8_t *p = &c->buf[y * c->stride + (x >> 2)];
    int shift = (3 - (x & 3)) * 2;
    *p = (uint8_t)((*p & ~(3u << shift)) | ((unsigned)(level & 3) << shift));
}

void cv_pixel(canvas_t *c, int x, int y, int black)
{
    cv_set_level(c, x, y, black ? 0 : 3);
}

void cv_fill_level_rect(canvas_t *c, int x, int y, int w, int h, int level)
{
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            cv_set_level(c, x + i, y + j, level);
        }
    }
}

void cv_hline(canvas_t *c, int x, int y, int len, int black)
{
    for (int i = 0; i < len; i++) {
        cv_pixel(c, x + i, y, black);
    }
}

void cv_vline(canvas_t *c, int x, int y, int len, int black)
{
    for (int i = 0; i < len; i++) {
        cv_pixel(c, x, y + i, black);
    }
}

void cv_fill_rect(canvas_t *c, int x, int y, int w, int h, int black)
{
    for (int j = 0; j < h; j++) {
        cv_hline(c, x, y + j, w, black);
    }
}

void cv_frame(canvas_t *c, int x, int y, int w, int h, int black)
{
    cv_hline(c, x, y, w, black);
    cv_hline(c, x, y + h - 1, w, black);
    cv_vline(c, x, y, h, black);
    cv_vline(c, x + w - 1, y, h, black);
}

int cv_text_w(const char *utf8, const font_t *f)
{
    if (!utf8 || !f) {
        return 0;
    }
    int total = 0;
    const char *p = utf8;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        int gw = 0, gh = 0;
        if (font_glyph(f, cp, &gw, &gh)) {
            total += gw;
        } else {
            total += f->px / 2; /* 缺字占半个字宽, 保持对齐 */
        }
    }
    return total;
}

static void blit(canvas_t *c, int x, int y, const uint8_t *bmp, int w, int h, int black)
{
    int row_bytes = (w + 7) / 8;
    for (int gy = 0; gy < h; gy++) {
        const uint8_t *row = bmp + (size_t)gy * row_bytes;
        for (int gx = 0; gx < w; gx++) {
            if (row[gx >> 3] & (0x80 >> (gx & 7))) {
                cv_pixel(c, x + gx, y + gy, black);
            }
        }
    }
}

static void text_impl(canvas_t *c, int x, int y, const char *utf8, const font_t *f, int black,
                      int tracking)
{
    if (!utf8 || !f) {
        return;
    }
    const char *p = utf8;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        int gw = 0, gh = 0;
        const uint8_t *bmp = font_glyph(f, cp, &gw, &gh);
        if (!bmp) {
            x += f->px / 2 + tracking; /* 缺字占半个字宽, 保持对齐 */
            continue;
        }
        blit(c, x, y, bmp, gw, gh, black);
        x += gw + tracking;
    }
}

void cv_text(canvas_t *c, int x, int y, const char *utf8, const font_t *f, int black)
{
    text_impl(c, x, y, utf8, f, black, 0);
}

void cv_text_track(canvas_t *c, int x, int y, const char *utf8, const font_t *f, int black,
                   int tracking)
{
    text_impl(c, x, y, utf8, f, black, tracking);
}

void cv_line(canvas_t *c, int x0, int y0, int x1, int y1, int black)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;

    for (;;) {
        cv_pixel(c, x0, y0, black);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int e2 = 2 * err;
        if (e2 > -dy) {
            err -= dy;
            x0 += sx;
        }
        if (e2 < dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void cv_fill_circle(canvas_t *c, int cx, int cy, int r, int black)
{
    if (r <= 0) {
        return;
    }
    for (int dy = -r; dy <= r; dy++) {
        int span = 0;
        while ((span + 1) * (span + 1) + dy * dy <= r * r) {
            span++;
        }
        cv_hline(c, cx - span, cy + dy, span * 2 + 1, black);
    }
}

void cv_circle(canvas_t *c, int cx, int cy, int r, int black)
{
    if (r <= 0) {
        return;
    }
    int x = r;
    int y = 0;
    int err = 1 - r;

    while (x >= y) {
        cv_pixel(c, cx + x, cy + y, black);
        cv_pixel(c, cx - x, cy + y, black);
        cv_pixel(c, cx + x, cy - y, black);
        cv_pixel(c, cx - x, cy - y, black);
        cv_pixel(c, cx + y, cy + x, black);
        cv_pixel(c, cx - y, cy + x, black);
        cv_pixel(c, cx + y, cy - x, black);
        cv_pixel(c, cx - y, cy - x, black);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

static int corner_inset(int r, int offset)
{
    /* 圆角圆心到当前行的垂直距离, 求水平内缩 */
    int dist = r - offset;
    int span = 0;
    while ((span + 1) * (span + 1) + dist * dist <= r * r) {
        span++;
    }
    return r - span;
}

void cv_round_rect(canvas_t *c, int x, int y, int w, int h, int r, int black)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    if (r * 2 > w) {
        r = w / 2;
    }
    if (r * 2 > h) {
        r = h / 2;
    }
    for (int row = 0; row < h; row++) {
        int inset = 0;
        if (row < r) {
            inset = corner_inset(r, row);
        } else if (row >= h - r) {
            inset = corner_inset(r, h - 1 - row);
        }
        cv_hline(c, x + inset, y + row, w - inset * 2, black);
    }
}


