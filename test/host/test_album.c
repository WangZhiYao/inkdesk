/** 主机端单测: .ink 容器纯逻辑 + 目录枚举加载 (临时目录里造真实文件)。 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "album.h"

static void write_file(const char *path, const uint8_t *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    assert(f);
    assert(fwrite(data, 1, len, f) == len);
    fclose(f);
}

/** 8x2 的最小合法 .ink: 头 + stride(2) * h(2) 像素, 像素填 level 字节 */
static void make_ink(uint8_t *buf, size_t *len, uint8_t level_byte)
{
    memcpy(buf, "INK1", 4);
    buf[4] = 8;
    buf[5] = 0;
    buf[6] = 2;
    buf[7] = 0;
    buf[8] = 0;
    buf[9] = 0;
    buf[10] = 0;
    buf[11] = 0;
    memset(buf + 12, level_byte, 4); /* 8*2/4 = 4 字节像素 */
    *len = 16;
}

static void test_header(void)
{
    uint8_t buf[16];
    size_t len = 0;
    make_ink(buf, &len, 0x1B);
    int w = 0;
    int h = 0;
    assert(album_ink_header_ok(buf, len, &w, &h));
    assert(w == 8 && h == 2);

    /* 坏 magic / 截断 / 宽高越界 */
    buf[0] = 'X';
    assert(!album_ink_header_ok(buf, len, &w, &h));
    buf[0] = 'I';
    assert(!album_ink_header_ok(buf, 11, &w, &h));
    buf[5] = 0x10; /* w = 0x1008 > 4096 */
    assert(!album_ink_header_ok(buf, len, &w, &h));
    buf[5] = 0;
    /* 宽高指针可为 NULL */
    assert(album_ink_header_ok(buf, len, NULL, NULL));
}

static void test_name(void)
{
    assert(album_name_is_ink("0001.INK"));
    assert(album_name_is_ink("trip.ink"));
    assert(album_name_is_ink("A.InK"));
    assert(!album_name_is_ink("photo.png"));
    assert(!album_name_is_ink("ink"));
    assert(!album_name_is_ink(".ink")); /* 主名不能为空 */
    assert(!album_name_is_ink(""));
    assert(!album_name_is_ink(NULL));
}

static void test_cursor(void)
{
    assert(album_cursor_next(-1, 3) == 0); /* 掉电后第一次刷新 -> 第 0 张 */
    assert(album_cursor_next(0, 3) == 1);
    assert(album_cursor_next(2, 3) == 0); /* 环绕 */
    assert(album_cursor_next(5, 3) == 0);
    assert(album_cursor_next(0, 0) == -1); /* 没有照片 */

    assert(album_cursor_show(-1, 3) == 0); /* 首次翻入 -> 第 0 张 */
    assert(album_cursor_show(1, 3) == 1);  /* 保留上次的 */
    assert(album_cursor_show(9, 3) == 2);  /* 照片变少时夹回范围 */
    assert(album_cursor_show(0, 0) == -1);
}

static char s_dir[128];

static void test_fs_setup(void)
{
    snprintf(s_dir, sizeof(s_dir), "/tmp/inkdesk_album_test.%d", (int)getpid());
    assert(mkdir(s_dir, 0755) == 0);
}

static void test_fs_cleanup(void)
{
    /* rmtree 不引入: 测试进程退出由 /tmp 回收, 这里只删已知文件 */
    char path[192];
    static const char *const names[] = {"0001.INK", "0002.INK", "0010.INK", "zz.ink", "note.txt"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", s_dir, names[i]);
        remove(path);
    }
    rmdir(s_dir);
}

static void test_fs(void)
{
    uint8_t ink[16];
    size_t len = 0;
    char path[192];

    /* 空目录: 没有照片, 加载失败 */
    assert(!album_dir_has_photos(s_dir));
    uint8_t fb[4];
    assert(album_load_index(s_dir, 0, fb, sizeof(fb), 8, 2) == -1);

    /* 0001=0x00 (黑) 0002=0x55 0010=0xAA; zz.ink 与 note.txt 混入 */
    make_ink(ink, &len, 0x00);
    snprintf(path, sizeof(path), "%s/0001.INK", s_dir);
    write_file(path, ink, len);
    make_ink(ink, &len, 0x55);
    snprintf(path, sizeof(path), "%s/0002.INK", s_dir);
    write_file(path, ink, len);
    make_ink(ink, &len, 0xAA);
    snprintf(path, sizeof(path), "%s/0010.INK", s_dir);
    write_file(path, ink, len);
    snprintf(path, sizeof(path), "%s/zz.ink", s_dir);
    write_file(path, ink, len); /* 排在数字后面 */
    snprintf(path, sizeof(path), "%s/note.txt", s_dir);
    write_file(path, ink, len); /* 不是照片 */

    assert(album_dir_has_photos(s_dir));

    /* 顺序 = 文件名字节序: 0001, 0002, 0010, zz -> 4 张 */
    uint8_t px[4];
    assert(album_load_index(s_dir, 0, px, sizeof(px), 8, 2) == 0);
    assert(px[0] == 0x00);
    assert(album_load_index(s_dir, 1, px, sizeof(px), 8, 2) == 1);
    assert(px[0] == 0x55);
    assert(album_load_index(s_dir, 2, px, sizeof(px), 8, 2) == 2); /* 0010 排 0002 后 */
    assert(px[0] == 0xAA);
    assert(album_load_index(s_dir, 3, px, sizeof(px), 8, 2) == 3);
    assert(px[0] == 0xAA);                                          /* zz.ink 也是 0xAA 的内容 */
    assert(album_load_index(s_dir, 4, px, sizeof(px), 8, 2) == 0);  /* 取模环绕 */
    assert(album_load_index(s_dir, -1, px, sizeof(px), 8, 2) == 3); /* 负下标同取模 */

    /* 0002 损坏 (截断): 请求第 1 张 -> 跳到 0010 (显示下标 2) */
    snprintf(path, sizeof(path), "%s/0002.INK", s_dir);
    write_file(path, ink, 7);
    assert(album_load_index(s_dir, 1, px, sizeof(px), 8, 2) == 2);
    assert(px[0] == 0xAA);

    /* fb 容量不足 -> 加载失败 */
    assert(album_load_index(s_dir, 0, px, 3, 8, 2) == -1);

    /* 不存在的目录 */
    assert(!album_dir_has_photos("/tmp/inkdesk_album_test.nope"));
    assert(album_load_index("/tmp/inkdesk_album_test.nope", 0, px, sizeof(px), 8, 2) == -1);
}

static void test_play_dir(void)
{
    /* 自动: SD 优先, 无 SD 退机身, 两处皆无 -> NULL */
    assert(strcmp(album_play_dir(ALBUM_PLAY_AUTO, true, false), ALBUM_DIR_SD) == 0);
    assert(strcmp(album_play_dir(ALBUM_PLAY_AUTO, true, true), ALBUM_DIR_SD) == 0);
    assert(strcmp(album_play_dir(ALBUM_PLAY_AUTO, false, true), ALBUM_DIR_INT) == 0);
    assert(album_play_dir(ALBUM_PLAY_AUTO, false, false) == NULL);
    /* 指定源: 不可用即 NULL, 不退到另一边 */
    assert(strcmp(album_play_dir(ALBUM_PLAY_SD, true, false), ALBUM_DIR_SD) == 0);
    assert(album_play_dir(ALBUM_PLAY_SD, false, true) == NULL);
    assert(strcmp(album_play_dir(ALBUM_PLAY_INT, false, true), ALBUM_DIR_INT) == 0);
    assert(album_play_dir(ALBUM_PLAY_INT, true, false) == NULL);
    /* 越界枚举值按自动处理 */
    assert(strcmp(album_play_dir((album_play_t)99, true, false), ALBUM_DIR_SD) == 0);
}

static void test_next_number(void)
{
    char path[192];
    /* 目录不存在 -> 1 (首次写入前建目录); 空目录行为与之相同 */
    assert(album_next_number("/tmp/inkdesk_album_test.nope") == 1);

    /* test_fs 留下 0001/0010 (0002 被截断但主名仍是编号) + zz.ink:
     * 最大编号 10 -> 11; zz.ink 不参与续编 */
    assert(album_next_number(s_dir) == 11);

    /* 编满: 9999 之后返回 0 */
    snprintf(path, sizeof(path), "%s/9999.INK", s_dir);
    write_file(path, (const uint8_t *)"x", 1);
    assert(album_next_number(s_dir) == 0);
    remove(path);

    /* 5 位数字 / 3 位数字都不算编号文件 */
    snprintf(path, sizeof(path), "%s/12345.INK", s_dir);
    write_file(path, (const uint8_t *)"x", 1);
    snprintf(path, sizeof(path), "%s/123.INK", s_dir);
    write_file(path, (const uint8_t *)"x", 1);
    assert(album_next_number(s_dir) == 11);
    snprintf(path, sizeof(path), "%s/12345.INK", s_dir);
    remove(path);
    snprintf(path, sizeof(path), "%s/123.INK", s_dir);
    remove(path);
}

/* album_list 回调收集器 */
static char s_list_names[8][16];
static size_t s_list_sizes[8];
static int s_list_n;

static void list_cb(const char *name, size_t size, void *ctx)
{
    (void)ctx;
    if (s_list_n < 8) {
        snprintf(s_list_names[s_list_n], sizeof(s_list_names[0]), "%s", name);
        s_list_sizes[s_list_n] = size;
    }
    s_list_n++;
}

static void test_list(void)
{
    s_list_n = 0;
    /* 目录里现有 0001/0010/zz + 被截断的 0002 (test_fs 的残留, 主名仍在):
     * 字节序排列, 截断文件照常列出 (由加载端跳过) */
    const int n = album_list(s_dir, list_cb, NULL);
    assert(n == 4);
    assert(s_list_n == 4);
    assert(strcmp(s_list_names[0], "0001.INK") == 0);
    assert(strcmp(s_list_names[1], "0002.INK") == 0);
    assert(strcmp(s_list_names[2], "0010.INK") == 0);
    assert(strcmp(s_list_names[3], "zz.ink") == 0);
    assert(s_list_sizes[0] == 16); /* 完整 8x2 .ink */
    assert(s_list_sizes[1] == 7);  /* test_fs 截断的那个 */
    assert(s_list_sizes[2] == 16);
    /* 不存在的目录 */
    assert(album_list("/tmp/inkdesk_album_test.nope", list_cb, NULL) == -1);
    /* cb 为 NULL: 只数个数 */
    assert(album_list(s_dir, NULL, NULL) == 4);
}

static void test_tmp_cleanup(void)
{
    uint8_t ink[16];
    size_t len = 0;
    char path[192];
    make_ink(ink, &len, 0x00);

    /* 面板上传的临时名要被清掉, 用户自己的 draft.tmp 不动 */
    snprintf(path, sizeof(path), "%s/0007.TMP", s_dir);
    write_file(path, ink, len);
    snprintf(path, sizeof(path), "%s/draft.tmp", s_dir);
    write_file(path, ink, len);

    assert(album_remove_tmp(s_dir) == 1);
    snprintf(path, sizeof(path), "%s/0007.TMP", s_dir);
    assert(access(path, F_OK) != 0);
    snprintf(path, sizeof(path), "%s/draft.tmp", s_dir);
    assert(access(path, F_OK) == 0);
    remove(path);

    assert(album_remove_tmp("/tmp/inkdesk_album_test.nope") == -1);
}

static void test_bmp(void)
{
    uint8_t ink[16];
    size_t len = 0;
    make_ink(ink, &len, 0x1B); /* 每字节 01 10 11 00 -> 级 0,1,2,3,0,1,2,3 */

    /* 只算长度: 54 头 + 1024 调色板 + 8x2 行 (8 已 4 对齐) */
    const size_t want = 54 + 1024 + 8 * 2;
    assert(album_ink_to_bmp(ink, len, NULL, 0) == want);

    static uint8_t bmp[54 + 1024 + 8 * 2];
    assert(album_ink_to_bmp(ink, len, bmp, sizeof(bmp)) == want);
    /* 文件头 */
    assert(bmp[0] == 'B' && bmp[1] == 'M');
    assert(bmp[2] == (want & 0xFF) && bmp[3] == (want >> 8) && bmp[4] == 0 && bmp[5] == 0);
    assert(bmp[10] == (1078 & 0xFF) && bmp[11] == (1078 >> 8)); /* 数据偏移 */
    /* 信息头: 40 / 8 宽 / 负高 top-down / 8bpp */
    const uint8_t *info = bmp + 14;
    assert(info[4] == 8 && info[5] == 0 && info[6] == 0 && info[7] == 0);
    assert(info[8] == (uint8_t)-2 && info[9] == 0xFF && info[10] == 0xFF && info[11] == 0xFF);
    assert(info[14] == 8 && info[15] == 0);
    /* 调色板 4 级灰: 0/85/170/255, BGR0 */
    assert(bmp[54] == 0 && bmp[55] == 0 && bmp[56] == 0);
    assert(bmp[58] == 85 && bmp[59] == 85 && bmp[60] == 85);
    assert(bmp[62] == 170 && bmp[63] == 170 && bmp[64] == 170);
    assert(bmp[66] == 255 && bmp[67] == 255 && bmp[68] == 255);
    /* 像素: 0x1B = 0,1,2,3 重复两遍 (MSB 先) */
    const uint8_t *px = bmp + 1078;
    for (int i = 0; i < 8; i++) {
        assert(px[i] == (uint8_t)(i % 4));
    }
    assert(px[8] == 0 && px[9] == 1 && px[10] == 2 && px[11] == 3); /* 第二行 */

    /* 容量不足 -> 0 不写; 坏头/坏长度 -> 0 */
    assert(album_ink_to_bmp(ink, len, bmp, want - 1) == 0);
    assert(album_ink_to_bmp(ink, len - 1, bmp, sizeof(bmp)) == 0);
    ink[0] = 'X';
    assert(album_ink_to_bmp(ink, len, bmp, sizeof(bmp)) == 0);
    ink[0] = 'I';

    /* 宽度非 4 倍数: 行补齐 (5x1 -> 行 8 字节) */
    uint8_t ink5[14];
    memcpy(ink5, "INK1", 4);
    ink5[4] = 5; ink5[5] = 0; ink5[6] = 1; ink5[7] = 0;
    memset(ink5 + 8, 0, 4);
    ink5[12] = 0x1B; /* 0,1,2,3,(0) */
    assert(album_ink_to_bmp(ink5, sizeof(ink5), NULL, 0) == 54 + 1024 + 8);
}

int main(void)
{
    test_header();
    test_name();
    test_cursor();
    test_play_dir();
    test_fs_setup();
    test_fs();
    test_next_number();
    test_list();
    test_tmp_cleanup();
    test_bmp();
    test_fs_cleanup();
    printf("album: all tests passed\n");
    return 0;
}
