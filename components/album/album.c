/**
 * @file album.c
 * @brief .ink 容器纯逻辑: 头校验 / 文件名过滤 / 游标推进 (主机端可测)。
 */
#include "album.h"

#include <string.h>

static const uint8_t INK_MAGIC[4] = {'I', 'N', 'K', '1'};

bool album_ink_header_ok(const uint8_t *buf, size_t len, int *w, int *h)
{
    if (!buf || len < ALBUM_INK_HDR_BYTES) {
        return false;
    }
    if (memcmp(buf, INK_MAGIC, sizeof(INK_MAGIC)) != 0) {
        return false;
    }
    const int width = buf[4] | (buf[5] << 8);
    const int height = buf[6] | (buf[7] << 8);
    if (width < 1 || width > 4096 || height < 1 || height > 4096) {
        return false;
    }
    if (w) {
        *w = width;
    }
    if (h) {
        *h = height;
    }
    return true;
}

/** 小写 ASCII (文件名/扩展名比较用, 8.3 与 LFN 都在 ASCII 范围) */
static char lower_ascii(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

bool album_name_is_ink(const char *name)
{
    if (!name) {
        return false;
    }
    const size_t n = strlen(name);
    /* 主名至少 1 字符 + ".ink": "0001.INK" / "trip.ink" 都算; ".ink" 不算 */
    if (n < 5) {
        return false;
    }
    const char *ext = name + (n - 4);
    return lower_ascii(ext[0]) == '.' && lower_ascii(ext[1]) == 'i' && lower_ascii(ext[2]) == 'n' &&
           lower_ascii(ext[3]) == 'k';
}

int album_cursor_next(int cur, int count)
{
    if (count <= 0) {
        return -1;
    }
    /* -1 (从未显示) + 1 = 0: 掉电后第一次刷新落在相册页, 显示第 0 张 */
    return (cur < 0 ? 0 : (cur + 1) % count);
}

int album_cursor_show(int cur, int count)
{
    if (count <= 0) {
        return -1;
    }
    if (cur < 0) {
        return 0;
    }
    return cur >= count ? count - 1 : cur;
}

const char *album_play_dir(album_play_t src, bool sd_ok, bool int_ok)
{
    switch (src) {
    case ALBUM_PLAY_SD:
        return sd_ok ? ALBUM_DIR_SD : NULL;
    case ALBUM_PLAY_INT:
        return int_ok ? ALBUM_DIR_INT : NULL;
    case ALBUM_PLAY_AUTO:
    default:
        break;
    }
    if (sd_ok) {
        return ALBUM_DIR_SD;
    }
    return int_ok ? ALBUM_DIR_INT : NULL;
}

/* ---------------- .ink -> 8bpp 灰阶 BMP (面板缩略图) ---------------- */

static void bmp_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

size_t album_ink_to_bmp(const uint8_t *ink, size_t ink_len, uint8_t *out, size_t out_cap)
{
    int w = 0;
    int h = 0;
    if (!album_ink_header_ok(ink, ink_len, &w, &h) || ink[8] != 0) {
        return 0;
    }
    const size_t pixels = (size_t)album_ink_stride(w) * (size_t)h;
    if (ink_len != ALBUM_INK_HDR_BYTES + pixels) {
        return 0;
    }
    const size_t row = ((size_t)w + 3) & ~(size_t)3; /* BMP 行按 4 字节对齐 */
    const size_t data_off = 14 + 40 + 1024;          /* 头 + 256 色调色板 */
    const size_t total = data_off + row * (size_t)h;
    if (out && out_cap < total) {
        return 0;
    }
    if (!out) {
        return total;
    }

    memset(out, 0, data_off);
    out[0] = 'B';
    out[1] = 'M';
    bmp_put_u32(out + 2, (uint32_t)total);
    bmp_put_u32(out + 10, (uint32_t)data_off);
    uint8_t *info = out + 14;
    bmp_put_u32(info + 0, 40); /* BITMAPINFOHEADER */
    bmp_put_u32(info + 4, (uint32_t)w);
    bmp_put_u32(info + 8, (uint32_t)-(int32_t)h); /* 负高 = top-down, 行序同 .ink */
    bmp_put_u32(info + 12, 1);                    /* planes */
    bmp_put_u32(info + 14, 8);                    /* 8bpp */
    bmp_put_u32(info + 20, (uint32_t)(row * (size_t)h));
    bmp_put_u32(info + 24, 2835); /* 72 DPI */
    bmp_put_u32(info + 28, 2835);
    bmp_put_u32(info + 32, 256);
    for (int l = 0; l < 4; l++) { /* 调色板: BGR0, 灰值与预览 LEVELS 一致 */
        const uint8_t g = (uint8_t)(l * 85);
        uint8_t *e = out + 54 + (size_t)l * 4;
        e[0] = g;
        e[1] = g;
        e[2] = g;
    }

    const uint8_t *pix = ink + ALBUM_INK_HDR_BYTES;
    for (int y = 0; y < h; y++) {
        const uint8_t *src = pix + (size_t)y * (size_t)album_ink_stride(w);
        uint8_t *dst = out + data_off + (size_t)y * row;
        for (int x = 0; x < w; x++) {
            dst[x] = (src[x >> 2] >> (6 - 2 * (x & 3))) & 3;
        }
    }
    return total;
}
