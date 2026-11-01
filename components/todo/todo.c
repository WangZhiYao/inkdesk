/**
 * @file todo.c
 * @brief 待办编解码与 textarea 文本互转 (纯逻辑, 无 ESP 依赖, 主机端可测)。
 */
#include "todo.h"

#include <stdio.h>
#include <string.h>

#define TODO_VERSION 1
#define TODO_HDR_LEN 2
#define TODO_REC_HDR 2

size_t todo_encode(const todo_list_t *l, uint8_t *buf, size_t cap)
{
    if (!l || !buf || l->count > TODO_ITEMS_MAX) {
        return 0;
    }
    size_t need = TODO_HDR_LEN;
    for (uint8_t i = 0; i < l->count; i++) {
        need += TODO_REC_HDR + strlen(l->items[i].text);
    }
    if (cap < need) {
        return 0;
    }

    size_t o = 0;
    buf[o++] = TODO_VERSION;
    buf[o++] = l->count;
    for (uint8_t i = 0; i < l->count; i++) {
        const size_t len = strlen(l->items[i].text);
        buf[o++] = l->items[i].done ? 1 : 0;
        buf[o++] = (uint8_t)len;
        memcpy(buf + o, l->items[i].text, len);
        o += len;
    }
    return o;
}

bool todo_decode(const uint8_t *buf, size_t len, todo_list_t *l)
{
    if (!l) {
        return false;
    }
    memset(l, 0, sizeof(*l));
    if (!buf || len < TODO_HDR_LEN || buf[0] != TODO_VERSION || buf[1] > TODO_ITEMS_MAX) {
        return false;
    }

    const uint8_t count = buf[1];
    size_t o = TODO_HDR_LEN;
    for (uint8_t i = 0; i < count; i++) {
        if (o + TODO_REC_HDR > len) {
            return false;
        }
        const uint8_t flags = buf[o];
        const uint8_t tlen = buf[o + 1];
        o += TODO_REC_HDR;
        if (tlen == 0 || tlen > TODO_TEXT_MAX - 1 || o + tlen > len) {
            return false;
        }
        l->items[i].done = (flags & 1u) != 0;
        memcpy(l->items[i].text, buf + o, tlen);
        l->items[i].text[tlen] = '\0';
        o += tlen;
    }
    if (o != len) {
        return false; /* 尾部多余字节: 整体拒绝, 宁可空也不要脏数据 */
    }
    l->count = count;
    return true;
}

/* ---------------- textarea 文本 <-> 列表 ---------------- */

/** 行首空白前移 b: 空格/制表符 */
static size_t skip_lead(const char *s, size_t b, size_t e)
{
    while (b < e && (s[b] == ' ' || s[b] == '\t')) {
        b++;
    }
    return b;
}

/** 行尾空白回退 e: 空格/制表符/全角空格 U+3000 (E3 80 80) */
static size_t skip_trail(const char *s, size_t b, size_t e)
{
    while (e > b) {
        if (s[e - 1] == ' ' || s[e - 1] == '\t') {
            e--;
        } else if (e - b >= 3 && (unsigned char)s[e - 3] == 0xE3 &&
                   (unsigned char)s[e - 2] == 0x80 && (unsigned char)s[e - 1] == 0x80) {
            e -= 3;
        } else {
            break;
        }
    }
    return e;
}

bool todo_parse_text(const char *text, todo_list_t *l, char *err, size_t err_cap)
{
    if (!l) {
        return false;
    }
    memset(l, 0, sizeof(*l));
    if (err && err_cap > 0) {
        err[0] = '\0';
    }
    if (!text) {
        text = "";
    }

    const char *p = text;
    uint8_t n = 0;
    for (;;) {
        const char *nl = strchr(p, '\n');
        size_t e = nl ? (size_t)(nl - p) : strlen(p);
        if (e > 0 && p[e - 1] == '\r') {
            e--; /* CRLF 行尾 */
        }

        size_t b = skip_lead(p, 0, e);

        /* "x " 前缀先于行尾裁剪: "x " 单独一行 = 完成的空条目, 跳过;
         * "x" 不带空格是普通条目。 */
        bool done = false;
        if (e - b >= 2 && (p[b] == 'x' || p[b] == 'X') && p[b + 1] == ' ') {
            done = true;
            b = skip_lead(p, b + 2, e);
        }

        e = skip_trail(p, b, e);

        if (e > b) {
            if (n >= TODO_ITEMS_MAX) {
                if (err && err_cap > 0) {
                    snprintf(err, err_cap, "待办最多 %d 条，请删掉一些再保存", TODO_ITEMS_MAX);
                }
                return false;
            }
            const size_t tlen = e - b;
            if (tlen > TODO_TEXT_MAX - 1) {
                if (err && err_cap > 0) {
                    snprintf(err, err_cap, "第 %d 条太长（最多 28 个汉字）", n + 1);
                }
                return false;
            }
            l->items[n].done = done;
            memcpy(l->items[n].text, p + b, tlen);
            l->items[n].text[tlen] = '\0';
            n++;
        }

        if (!nl) {
            break;
        }
        p = nl + 1;
    }
    l->count = n;
    return true;
}

void todo_format_text(const todo_list_t *l, char *buf, size_t cap)
{
    if (!buf || cap == 0) {
        return;
    }
    buf[0] = '\0';
    if (!l) {
        return;
    }

    size_t o = 0;
    for (uint8_t i = 0; i < l->count && i < TODO_ITEMS_MAX; i++) {
        if (i > 0 && o + 1 < cap) {
            buf[o++] = '\n';
        }
        if (l->items[i].done && o + 2 < cap) {
            buf[o++] = 'x';
            buf[o++] = ' ';
        }
        size_t len = strlen(l->items[i].text);
        if (len > cap - o - 1) {
            len = cap - o - 1;
        }
        memcpy(buf + o, l->items[i].text, len);
        o += len;
        buf[o] = '\0';
    }
}
