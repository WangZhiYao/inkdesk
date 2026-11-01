/**
 * @file font.h
 * @brief 预烘焙点阵字库 (1bpp, 每个字形是一个 adv x line_h 的单元)
 *
 * 二进制格式 (小端), 由 tools/fontgen/gen_font.py 生成:
 *   "INKF" u32 version=1 u32 nfonts u32 reserved           (16 字节)
 *   nfonts 个表项, 每项 20 字节: px, line_h, nglyph, table_off, data_off
 *   每个字库的索引表: nglyph × 12 字节 { cp, off, w, h }, 按 cp 升序
 *   位图数据: 行对齐, 每行 (w+7)/8 字节, MSB 在前, 1=墨迹
 *
 * 所有 offset 相对文件起始。字形单元宽度即 advance, 因此排版只需递增 x。
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t px;     /* 名义字号 */
    uint16_t line_h; /* 行高 (ascent + descent) */
    uint32_t nglyph;
    const uint8_t *table;
    const uint8_t *data;
    size_t data_len; /* 位图数据可用长度, 取字形时做越界校验 */
} font_t;

#ifdef INKDESK_HOST_RENDER
/** 主机端渲染: 注入字库二进制 (固件构建不需要调用) */
void font_set_blob(const uint8_t *data, size_t size);
#endif

/** 取字号对应的字库, 不存在返回 NULL。当前提供 16 / 24 / 48 / 72。 */
const font_t *font_get(int px);

/** 字形位图; 缺字返回 NULL。w/h 输出单元尺寸。 */
const uint8_t *font_glyph(const font_t *f, uint32_t cp, int *w, int *h);

/** 解码一个 UTF-8 码点并前移指针 (非法字节按单字节 Latin-1 处理) */
uint32_t utf8_next(const char **s);

#ifdef __cplusplus
}
#endif
