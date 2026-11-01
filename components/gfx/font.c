#include <stddef.h>

#include "font.h"

static font_t s_slots[4];
static int s_nslots;
static int s_loaded;

#ifdef INKDESK_HOST_RENDER
/* 主机端渲染: 由调用方把 .bin 读进内存, 避免依赖 objcopy 生成的符号 */
static const uint8_t *s_blob;
static size_t s_blob_size;

void font_set_blob(const uint8_t *data, size_t size)
{
    s_blob = data;
    s_blob_size = size;
    s_loaded = 0;
}

static const uint8_t *font_blob(void)
{
    return s_blob;
}

static size_t font_blob_size(void)
{
    return s_blob_size;
}
#else
/* 由 target_add_binary_data 生成 */
extern const uint8_t _binary_font_cjk_bin_start[];
extern const uint8_t _binary_font_cjk_bin_end[];

static const uint8_t *font_blob(void)
{
    return _binary_font_cjk_bin_start;
}

static size_t font_blob_size(void)
{
    /* 首尾链接器符号指向同一嵌入 blob, 相减即字节数:
     * target_add_binary_data 的标准用法, 并非独立对象间指针运算 */
    // cppcheck-suppress comparePointers
    return (size_t)(_binary_font_cjk_bin_end - _binary_font_cjk_bin_start);
}
#endif

#define FONT_MAGIC   0x464B4E49u /* "INKF" */
#define FONT_VERSION 1u
#define FONT_HDR     16
#define FONT_ENTRY   20
#define GLYPH_ENTRY  12

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static int fontdb_load(void)
{
    const uint8_t *base = font_blob();
    const size_t size = font_blob_size();

    if (size < FONT_HDR || rd32(base) != FONT_MAGIC || rd32(base + 4) != FONT_VERSION) {
        return -1;
    }
    uint32_t n = rd32(base + 8);
    if (n == 0 || n > 4 || FONT_HDR + n * FONT_ENTRY > size) {
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *e = base + FONT_HDR + i * FONT_ENTRY;
        font_t *f = &s_slots[i];
        f->px = (uint16_t)rd32(e);
        f->line_h = (uint16_t)rd32(e + 4);
        f->nglyph = rd32(e + 8);
        uint32_t toff = rd32(e + 12);
        uint32_t doff = rd32(e + 16);
        if (toff + f->nglyph * GLYPH_ENTRY > size || doff > size) {
            return -1;
        }
        f->table = base + toff;
        f->data = base + doff;
        f->data_len = size - doff;
    }
    s_nslots = (int)n;
    s_loaded = 1;
    return 0;
}

const font_t *font_get(int px)
{
    if (!s_loaded && fontdb_load() != 0) {
        return NULL;
    }
    for (int i = 0; i < s_nslots; i++) {
        if (s_slots[i].px == px) {
            return &s_slots[i];
        }
    }
    return NULL;
}

const uint8_t *font_glyph(const font_t *f, uint32_t cp, int *w, int *h)
{
    if (!f || !f->nglyph) {
        return NULL;
    }
    uint32_t lo = 0;
    uint32_t hi = f->nglyph;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        const uint8_t *e = f->table + (size_t)mid * GLYPH_ENTRY;
        uint32_t c = rd32(e);
        if (c == cp) {
            uint32_t off = rd32(e + 4);
            int gw = rd16(e + 8);
            int gh = rd16(e + 10);
            /* 字形 offset/尺寸也要落在数据区内: 字库虽是构建产物,
             * 但损坏时宁可缺字也不能越界读 */
            size_t bmp = (size_t)((gw + 7) / 8) * (size_t)gh;
            if ((size_t)off > f->data_len || bmp > f->data_len - (size_t)off) {
                return NULL;
            }
            if (w) {
                *w = gw;
            }
            if (h) {
                *h = gh;
            }
            return f->data + off;
        }
        if (c < cp) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

uint32_t utf8_next(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t cp = *p++;
    if (cp < 0x80) {
        *s = (const char *)p;
        return cp;
    }
    int extra = 0;
    if ((cp & 0xE0) == 0xC0) {
        cp &= 0x1F;
        extra = 1;
    } else if ((cp & 0xF0) == 0xE0) {
        cp &= 0x0F;
        extra = 2;
    } else if ((cp & 0xF8) == 0xF0) {
        cp &= 0x07;
        extra = 3;
    } else {
        *s = (const char *)p;
        return cp;
    }
    for (int i = 0; i < extra; i++) {
        if ((p[i] & 0xC0) != 0x80) {
            *s = (const char *)p;
            return cp;
        }
        cp = (cp << 6) | (p[i] & 0x3F);
    }
    *s = (const char *)(p + extra);
    return cp;
}
