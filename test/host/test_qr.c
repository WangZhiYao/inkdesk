/**
 * @file test_qr.c
 * @brief qr 组件金样测试: 与 docs/redesign/qr.py 同算法生成的矩阵逐位对拍.
 *
 * 金样 (Python 端) 已用 zxing 实机解码验证可扫; C 端只需证明移植无偏差。
 */
#include <stdio.h>
#include <string.h>

#include "qr.h"

typedef struct {
    const char *text;
    int size;
    const char *hex; /* 行优先打包位串, 1=黑 */
} golden_t;

/* 由 docs/redesign/qr.py 生成 (行优先打包, 尾部补 0 到字节边界;
 * Python 端已用 zxing 解码验证可扫) */
static const golden_t k_golden[] = {
    {"A", 21,
     "fe73fc15d06e88bb7485dbacaec11507faafe00300aa3094e21190ba2350c44a6aaa807aabf85df"
     "04bb8bad76dd011aeb22304c46fe8ab80"},
    {"http://192.168.4.1/", 25,
     "fe39bfc15e906e824bb74505dbac7aec119907faaafe009f00aa42093e94185bc92ee28e1f26e1"
     "9b59cfe3a63c6b6e8adeea8733fc004947ff816a7042319ba88f8dd1ee52ebef3304dd9afef2f1"
     "80"},
    {"http://192.168.1.108/?t=9f4c2e77", 29,
     "fe3493fc159fd06e97acbb741e15dbaaa5aec12a3d07faaaafe005dd00aa3b789227191a7f970be"
     "e7892eea1f20d35ac8ee1b4680f207536da9a526be219eb1b3969b90116eb31aeab6404f800662"
     "45ff929eb704fdf1aba826fcdd233e6eeb59d3b0483b8afe96ce580"},
};

static int hexval(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    return c - 'a' + 10;
}

/** 标准十六进制串 (两字符一字节) -> 第 bit_pos 位的值 */
static int golden_bit(const char *hex, int bit_pos)
{
    const int byte = hexval(hex[bit_pos / 8 * 2]) * 16 + hexval(hex[bit_pos / 8 * 2 + 1]);
    return (byte >> (7 - bit_pos % 8)) & 1;
}

int main(void)
{
    int fails = 0;

    for (size_t i = 0; i < sizeof(k_golden) / sizeof(k_golden[0]); i++) {
        const golden_t *g = &k_golden[i];
        uint8_t m[QR_MAX_MODULES * QR_MAX_MODULES];
        const int n = qr_encode(g->text, m, sizeof(m));
        if (n != g->size) {
            printf("FAIL [%s]: size %d != %d\n", g->text, n, g->size);
            fails++;
            continue;
        }
        int bad = -1;
        for (int y = 0; y < n && bad < 0; y++) {
            for (int x = 0; x < n; x++) {
                const int bit_pos = y * n + x;
                if (m[y * n + x] != golden_bit(g->hex, bit_pos)) {
                    bad = y * n + x;
                    break;
                }
            }
        }
        if (bad >= 0) {
            printf("FAIL [%s]: module %d (x=%d y=%d) mismatch\n", g->text, bad, bad % n,
                   bad / n);
            fails++;
        } else {
            printf("ok [%s] V%d (%dx%d)\n", g->text, (n - 17) / 4, n, n);
        }
    }

    /* 容量/入参边界: V4-M 上限 62 字节; 非 ASCII 与空串直接拒绝 */
    char big[70];
    memset(big, 'x', sizeof(big));
    big[62] = '\0';
    uint8_t m[QR_MAX_MODULES * QR_MAX_MODULES];
    if (qr_encode(big, m, sizeof(m)) != 33) {
        printf("FAIL: 62B 应落在 V4 (33)\n");
        fails++;
    }
    big[62] = 'x';
    big[63] = '\0';
    if (qr_encode(big, m, sizeof(m)) != 0) {
        printf("FAIL: 63B 应超容量返回 0\n");
        fails++;
    }
    if (qr_encode("中文", m, sizeof(m)) != 0) {
        printf("FAIL: 非 ASCII 应返回 0\n");
        fails++;
    }
    if (qr_encode("", m, sizeof(m)) != 0 || qr_encode(NULL, m, sizeof(m)) != 0) {
        printf("FAIL: 空串/NULL 应返回 0\n");
        fails++;
    }
    if (qr_encode("A", m, 10) != 0) {
        printf("FAIL: cap 不足应返回 0\n");
        fails++;
    }

    return fails ? 1 : 0;
}
