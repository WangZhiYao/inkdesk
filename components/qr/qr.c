/**
 * @file qr.c
 * @brief 迷你 QR 编码器 (byte 模式 / ECC-M / 掩码 0, Version 1-4 单块).
 *
 * 与 docs/redesign/qr.py 同算法: GF(256) 里德所罗门 + 固定掩码 0,
 * 遵循 ISO/IEC 18004。容量: V4-M 数据区 64 字节, 面板 URL 最长 ~35 字节,
 * 余量充足。只服务墨水屏配置页的 URL, 不做通用编码器。
 */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "qr.h"

/* ---- (version, M) -> 数据码字数 / 纠错码字数 (单块), 见 ISO Table 13-E ---- */
typedef struct {
    uint8_t data_cw;
    uint8_t ecc_cw;
} qr_cap_t;

static const qr_cap_t k_cap[4] = {
    {16, 10}, /* V1-M */
    {28, 16}, /* V2-M */
    {44, 26}, /* V3-M */
    {64, 36}, /* V4-M */
};

#define MAX_CW (64 + 36) /* 数据 + 纠错码字上限 */

/* ---- GF(256), 本原多项式 0x11D ---- */
static uint8_t s_exp[512];
static uint8_t s_log[256];
static bool s_gf_ready;

static void gf_init(void)
{
    int x = 1;
    for (int i = 0; i < 255; i++) {
        s_exp[i] = (uint8_t)x;
        s_log[x] = (uint8_t)i;
        x <<= 1;
        if (x & 0x100) {
            x ^= 0x11D;
        }
    }
    for (int i = 255; i < 512; i++) {
        s_exp[i] = s_exp[i - 255];
    }
    s_gf_ready = true;
}

static uint8_t gmul(uint8_t a, uint8_t b)
{
    if (a == 0 || b == 0) {
        return 0;
    }
    return s_exp[s_log[a] + s_log[b]];
}

/** 里德所罗门生成多项式 (最高次在前, gen[0]=1), degree 项乘积 */
static void rs_generator(int degree, uint8_t *gen)
{
    gen[0] = 1;
    int len = 1;
    for (int i = 0; i < degree; i++) {
        uint8_t nxt[MAX_CW + 1];
        memset(nxt, 0, sizeof(uint8_t) * (size_t)(len + 1));
        for (int j = 0; j < len; j++) {
            nxt[j] ^= gen[j];              /* * x */
            nxt[j + 1] ^= gmul(gen[j], s_exp[i]); /* * a^i */
        }
        memcpy(gen, nxt, sizeof(uint8_t) * (size_t)(len + 1));
        len++;
    }
}

/** 综合除法求纠错码字 (最高次在前的余数) */
static void rs_encode(const uint8_t *data, int n, int degree, uint8_t *out)
{
    uint8_t gen[MAX_CW + 1];
    rs_generator(degree, gen);
    memset(out, 0, sizeof(uint8_t) * (size_t)degree);
    for (int i = 0; i < n; i++) {
        const uint8_t factor = data[i] ^ out[0];
        memmove(out, out + 1, sizeof(uint8_t) * (size_t)(degree - 1));
        out[degree - 1] = 0;
        if (factor) {
            for (int j = 0; j < degree; j++) {
                out[j] ^= gmul(gen[j + 1], factor);
            }
        }
    }
}

/* ---- 矩阵绘制: modules[] 存黑位, func[] 标功能模块 ---- */

static void set_mod(uint8_t *m, uint8_t *fn, int size, int x, int y, int black, int is_func)
{
    m[y * size + x] = (uint8_t)black;
    fn[y * size + x] = (uint8_t)is_func;
}

static void draw_finder(uint8_t *m, uint8_t *fn, int size, int fx, int fy)
{
    for (int dy = -1; dy <= 7; dy++) {
        for (int dx = -1; dx <= 7; dx++) {
            const int x = fx + dx;
            const int y = fy + dy;
            if (x < 0 || x >= size || y < 0 || y >= size) {
                continue;
            }
            const int in7 = dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6;
            const int ring = in7 && (dx == 0 || dx == 6 || dy == 0 || dy == 6 ||
                                     (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4));
            set_mod(m, fn, size, x, y, ring, 1);
        }
    }
}

/** 功能图形: 时序 -> 定位角 (后画, 覆盖重叠) -> 对位 -> 格式区预留 */
static void draw_functions(uint8_t *m, uint8_t *fn, int size, int ver)
{
    for (int i = 0; i < size; i++) {
        set_mod(m, fn, size, i, 6, i % 2 == 0, 1);
        set_mod(m, fn, size, 6, i, i % 2 == 0, 1);
    }
    draw_finder(m, fn, size, 0, 0);
    draw_finder(m, fn, size, size - 7, 0);
    draw_finder(m, fn, size, 0, size - 7);

    const int centers[2] = {6, size - 7};
    const int nc = ver >= 2 ? 2 : 1;
    for (int cy = 0; cy < nc; cy++) {
        for (int cx = 0; cx < nc; cx++) {
            if (nc == 2) {
                /* 与定位角重叠的三处跳过 (V2-V4 只剩右下一枚) */
                if ((cx == 0 && cy == 0) || (cx == 0 && cy == 1) || (cx == 1 && cy == 0)) {
                    continue;
                }
            } else {
                continue; /* V1 无对位图案 */
            }
            for (int dy = -2; dy <= 2; dy++) {
                for (int dx = -2; dx <= 2; dx++) {
                    const int adx = dx < 0 ? -dx : dx;
                    const int ady = dy < 0 ? -dy : dy;
                    const int cheb = adx > ady ? adx : ady;
                    set_mod(m, fn, size, centers[cx] + dx, centers[cy] + dy,
                            cheb != 1, 1);
                }
            }
        }
    }

    /* 格式信息区 + 恒黑模块: 先占位 (码字蛇形放置跳过), 值在掩码后写入 */
    for (int i = 0; i < 9; i++) {
        fn[i * size + 8] = 1;
        fn[8 * size + i] = 1;
    }
    fn[7 * size + 8] = 1;
    for (int i = 0; i < 8; i++) {
        fn[8 * size + (size - 1 - i)] = 1;
        fn[(size - 1 - i) * size + 8] = 1;
    }
    fn[8 * size + (size - 8)] = 1;
}

int qr_encode(const char *text, uint8_t *matrix, size_t cap)
{
    if (!s_gf_ready) {
        gf_init();
    }
    const size_t len = text ? strlen(text) : 0;
    if (!text || len == 0) {
        return 0;
    }

    /* 选版本: 4(模式) + 8(计数) + 8n(数据) + 4(终止符) <= 数据区位数 */
    int ver = 0;
    for (int i = 0; i < 4; i++) {
        if (4 + 8 + 8 * (int)len + 4 <= k_cap[i].data_cw * 8) {
            ver = i + 1;
            break;
        }
    }
    if (ver == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        if ((unsigned char)text[i] >= 0x80) {
            return 0; /* byte 模式计数位按 8 位仅对 ASCII 成立 */
        }
    }

    const int size = 17 + 4 * ver;
    if (cap < (size_t)(size * size)) {
        return 0;
    }
    const int data_cw = k_cap[ver - 1].data_cw;
    const int ecc_cw = k_cap[ver - 1].ecc_cw;

    /* ---- 数据码字: 模式/计数/数据/终止符 + EC/11 填充 ---- */
    uint8_t cw[MAX_CW];
    memset(cw, 0, sizeof(cw));
    int bitpos = 0;
    const int total_bits = data_cw * 8;
    /* 模式 4 位 + 计数 8 位 + 数据 (MSB 在前逐位写入) */
    for (int b = 3; b >= 0; b--) {
        if (bitpos < total_bits) {
            cw[bitpos / 8] |= (uint8_t)(((4u >> b) & 1u) << (7 - bitpos % 8));
        }
        bitpos++;
    }
    for (int b = 7; b >= 0; b--) {
        if (bitpos < total_bits) {
            cw[bitpos / 8] |= (uint8_t)((((uint32_t)len >> b) & 1u) << (7 - bitpos % 8));
        }
        bitpos++;
    }
    for (size_t i = 0; i < len; i++) {
        for (int b = 7; b >= 0; b--) {
            if (bitpos >= total_bits) {
                break;
            }
            cw[bitpos / 8] |= (uint8_t)((((uint32_t)(unsigned char)text[i] >> b) & 1u)
                                        << (7 - bitpos % 8));
            bitpos++;
        }
    }
    for (int b = 0; b < 4 && bitpos < total_bits; b++) {
        bitpos++; /* 终止符 0: cw 已清零 */
    }
    bitpos = (bitpos + 7) / 8 * 8;
    for (int i = 0xEC, p = bitpos / 8; p < data_cw; p++) {
        cw[p] = (uint8_t)i;
        i = (i == 0xEC) ? 0x11 : 0xEC;
    }
    rs_encode(cw, data_cw, ecc_cw, cw + data_cw);

    /* ---- 功能图形 + 码字蛇形放置 + 掩码 0 + 格式信息 ---- */
    uint8_t fn[QR_MAX_MODULES * QR_MAX_MODULES];
    memset(fn, 0, sizeof(fn));
    memset(matrix, 0, sizeof(uint8_t) * (size_t)(size * size));
    draw_functions(matrix, fn, size, ver);

    int bi = 0;
    const int cw_bits = (data_cw + ecc_cw) * 8;
    for (int right = size - 1; right >= 1; right -= 2) {
        if (right == 6) {
            right = 5;
        }
        for (int vert = 0; vert < size; vert++) {
            for (int j = 0; j < 2; j++) {
                const int x = right - j;
                const int upward = ((right + 1) & 2) == 0;
                const int y = upward ? size - 1 - vert : vert;
                if (!fn[y * size + x] && bi < cw_bits) {
                    const int bit = (cw[bi / 8] >> (7 - bi % 8)) & 1;
                    matrix[y * size + x] = (uint8_t)bit;
                    bi++;
                }
            }
        }
    }

    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            if (!fn[y * size + x] && (x + y) % 2 == 0) {
                matrix[y * size + x] ^= 1;
            }
        }
    }

    /* 格式信息: ECC-M(00) + 掩码 0 -> BCH(0x537) 再异或 0x5412 */
    const uint32_t fmt = 0x5412;
    for (int i = 0; i < 6; i++) {
        matrix[i * size + 8] = (fmt >> i) & 1u;
    }
    matrix[7 * size + 8] = (fmt >> 6) & 1u;
    matrix[8 * size + 8] = (fmt >> 7) & 1u;
    matrix[8 * size + 7] = (fmt >> 8) & 1u;
    for (int i = 9; i < 15; i++) {
        matrix[8 * size + (14 - i)] = (fmt >> i) & 1u;
    }
    for (int i = 0; i < 8; i++) {
        matrix[8 * size + (size - 1 - i)] = (fmt >> i) & 1u;
    }
    for (int i = 8; i < 15; i++) {
        matrix[(size - 15 + i) * size + 8] = (fmt >> i) & 1u;
    }
    matrix[(size - 8) * size + 8] = 1; /* 恒黑模块: 列 8, 行 size-8 */

    return size;
}
