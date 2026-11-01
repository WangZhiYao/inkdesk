/**
 * @file album_fs.c
 * @brief SD/主机通用的相册目录枚举与 .ink 加载 (纯 POSIX, 主机端可测)。
 *
 * 枚举规则: 目录下所有 *.ink (主名非空, 扩展不分大小写) 按文件名字节序
 * 排序, 序号即播放顺序 —— 工具输出的 NNNN.INK 零填充命名天然稳定。
 * 不打日志: 结果由调用方 (app_main) 记录, 便于主机端单测。
 */
#include "album.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define ALBUM_PATH_MAX 320 /* 目录前缀 + FAT 最长文件名 */

static char *dup_str(const char *s)
{
    const size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) {
        memcpy(p, s, n);
    }
    return p;
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/** 收集 dir 下全部照片文件名 (调用方 free_names 释放); 失败返回 NULL。 */
static char **collect_names(const char *dir, int *count)
{
    DIR *d = opendir(dir);
    if (!d) {
        return NULL;
    }
    char **names = NULL;
    int n = 0;
    int cap = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_type == DT_DIR || !album_name_is_ink(ent->d_name)) {
            continue;
        }
        if (n == cap) {
            const int new_cap = cap ? cap * 2 : 16;
            char **grown = realloc(names, (size_t)new_cap * sizeof(*names));
            if (!grown) {
                goto fail;
            }
            names = grown;
            cap = new_cap;
        }
        char *copy = dup_str(ent->d_name);
        if (!copy) {
            goto fail;
        }
        names[n++] = copy;
    }
    closedir(d);
    if (n > 1) {
        qsort(names, (size_t)n, sizeof(*names), cmp_str);
    }
    *count = n;
    return names;

fail:
    closedir(d);
    for (int i = 0; i < n; i++) {
        free(names[i]);
    }
    free(names);
    return NULL;
}

static void free_names(char **names, int count)
{
    if (!names) {
        return;
    }
    for (int i = 0; i < count; i++) {
        free(names[i]);
    }
    free(names);
}

bool album_dir_has_photos(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return false;
    }
    bool found = false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_type != DT_DIR && album_name_is_ink(ent->d_name)) {
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

/** 文件名是否是 "NNNN.INK" (主名恰好 4 位数字): 续编号只认工具/面板的
 *  命名, 用户手拷的 trip.ink 参与播放但不参与续编。 */
static bool name_is_numbered(const char *name)
{
    if (strlen(name) != 8 || !album_name_is_ink(name)) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        if (name[i] < '0' || name[i] > '9') {
            return false;
        }
    }
    return true;
}

int album_next_number(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return 1;
    }
    int mx = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_type == DT_DIR || !name_is_numbered(ent->d_name)) {
            continue;
        }
        const int v = (ent->d_name[0] - '0') * 1000 + (ent->d_name[1] - '0') * 100 +
                      (ent->d_name[2] - '0') * 10 + (ent->d_name[3] - '0');
        if (v > mx) {
            mx = v;
        }
    }
    closedir(d);
    return mx >= 9999 ? 0 : mx + 1;
}

static char lower_ascii(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/** 面板上传的临时名: 恰好 4 位数字 + ".TMP" (大小写不敏感). */
static bool name_is_tmp_numbered(const char *name)
{
    if (strlen(name) != 8) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        if (name[i] < '0' || name[i] > '9') {
            return false;
        }
    }
    return lower_ascii(name[4]) == '.' && lower_ascii(name[5]) == 't' &&
           lower_ascii(name[6]) == 'm' && lower_ascii(name[7]) == 'p';
}

int album_remove_tmp(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return -1;
    }
    int n = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_type == DT_DIR || !name_is_tmp_numbered(ent->d_name)) {
            continue;
        }
        char path[ALBUM_PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name) >= (int)sizeof(path)) {
            continue;
        }
        if (remove(path) == 0) {
            n++;
        }
    }
    closedir(d);
    return n;
}

int album_list(const char *dir, void (*cb)(const char *name, size_t size, void *ctx), void *ctx)
{
    int n = 0;
    char **names = collect_names(dir, &n);
    if (!names) {
        return -1;
    }
    for (int i = 0; i < n; i++) {
        size_t size = 0;
        char path[ALBUM_PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/%s", dir, names[i]) < (int)sizeof(path)) {
            struct stat st;
            if (stat(path, &st) == 0 && st.st_size > 0) {
                size = (size_t)st.st_size;
            }
        }
        if (cb) {
            cb(names[i], size, ctx);
        }
    }
    free_names(names, n);
    return n;
}

/** 读单个 .ink: 头合法 + 宽高匹配 + 文件恰好是头+像素, 像素直拷进 fb。 */
static bool load_one(const char *path, uint8_t *fb, size_t fb_cap, int w, int h)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    bool ok = false;
    uint8_t hdr[ALBUM_INK_HDR_BYTES];
    int fw = 0;
    int fh = 0;
    const size_t pixels = (size_t)album_ink_stride(w) * (size_t)h;
    if (pixels <= fb_cap && fread(hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
        album_ink_header_ok(hdr, sizeof(hdr), &fw, &fh) && fw == w && fh == h) {
        /* 文件长度必须恰好 = 头 + 像素: 拒收截断或塞了别的东西的文件 */
        long size = 0;
        if (fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) > 0 &&
            (size_t)size == ALBUM_INK_HDR_BYTES + pixels &&
            fseek(f, (long)ALBUM_INK_HDR_BYTES, SEEK_SET) == 0 &&
            fread(fb, 1, pixels, f) == pixels) {
            ok = true;
        }
    }
    fclose(f);
    return ok;
}

int album_load_index(const char *dir, int idx, uint8_t *fb, size_t fb_cap, int w, int h)
{
    if (!dir || !fb || w <= 0 || h <= 0) {
        return -1;
    }
    int n = 0;
    char **names = collect_names(dir, &n);
    if (!names || n == 0) {
        free_names(names, n);
        return -1;
    }
    int k = idx % n;
    if (k < 0) {
        k += n;
    }
    int shown = -1;
    for (int t = 0; t < n && shown < 0; t++) {
        int i = k + t;
        if (i >= n) {
            i -= n;
        }
        char path[ALBUM_PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/%s", dir, names[i]) < (int)sizeof(path) &&
            load_one(path, fb, fb_cap, w, h)) {
            shown = i;
        }
    }
    free_names(names, n);
    return shown;
}
