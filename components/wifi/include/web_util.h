/**
 * @file web_util.h
 * @brief 配网/配置页共用的纯 Web 工具 (static inline, 无 ESP 依赖).
 *        html/json 转义: 源串超长时截断, 调用方缓冲按最坏情况给足;
 *        urldecode / form_field: 值放不下或转义非法一律返回 -1,
 *        不静默截断 (截掉的尾巴会被当成合法值存进 NVS)。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* 转义 & < > " ', 防注入 */
static inline size_t web_html_escape(const char *in, char *out, size_t out_len)
{
    size_t o = 0;
    for (const char *p = in; *p && o + 8 < out_len; p++) {
        switch (*p) {
        case '&':
            memcpy(&out[o], "&amp;", 5);
            o += 5;
            break;
        case '<':
            memcpy(&out[o], "&lt;", 4);
            o += 4;
            break;
        case '>':
            memcpy(&out[o], "&gt;", 4);
            o += 4;
            break;
        case '"':
            memcpy(&out[o], "&quot;", 6);
            o += 6;
            break;
        case '\'':
            memcpy(&out[o], "&#39;", 5);
            o += 5;
            break;
        default:
            out[o++] = *p;
        }
    }
    out[o] = '\0';
    return o;
}

/* JSON 字符串转义: " 和 \ 加反斜杠, 控制字符丢弃 */
static inline size_t web_json_escape(const char *in, char *out, size_t out_len)
{
    size_t o = 0;
    for (const char *p = in; *p && o + 6 < out_len; p++) {
        if (*p == '"' || *p == '\\') {
            out[o++] = '\\';
        } else if ((unsigned char)*p < 0x20) {
            continue;
        }
        out[o++] = *p;
    }
    out[o] = '\0';
    return o;
}

/* urldecode: '+' -> 空格, %XX 解码; 返回写出长度。
 * 值放不下目标缓冲、转义非法 (%zz / 孤立 '%' / %00) 一律 -1:
 * 静默截断会让调用方把缺了尾巴的密码/Key 当合法值保存。 */
static inline int web_urldecode(const char *in, size_t in_len, char *out, size_t out_len)
{
    size_t o = 0;
    if (out_len == 0) {
        return -1;
    }
    for (size_t i = 0; i < in_len; i++) {
        if (o + 1 >= out_len) {
            return -1; /* 输出区满而输入未尽 */
        }
        if (in[i] == '+') {
            out[o++] = ' ';
        } else if (in[i] == '%') {
            if (i + 2 >= in_len) {
                return -1; /* 截断的转义 (尾部孤立 '%') */
            }
            int hex = 0;
            for (int k = 1; k <= 2; k++) {
                char c = in[i + k];
                hex <<= 4;
                if (c >= '0' && c <= '9')
                    hex |= c - '0';
                else if (c >= 'a' && c <= 'f')
                    hex |= c - 'a' + 10;
                else if (c >= 'A' && c <= 'F')
                    hex |= c - 'A' + 10;
                else
                    return -1;
            }
            if (hex == 0) {
                return -1; /* %00 解出 NUL 会截断字段, 拒绝 */
            }
            out[o++] = (char)hex;
            i += 2;
        } else {
            out[o++] = in[i];
        }
    }
    out[o] = '\0';
    return (int)o;
}

/* 在 urlencoded body 里定位字段值的原始 (未解码) 区间; 未找到返回 NULL */
static inline const char *web_form_find_value(const char *body, const char *name, size_t *raw_len)
{
    const size_t nlen = strlen(name);
    const char *p = body;
    while ((p = strstr(p, name)) != NULL) {
        if ((p == body || p[-1] == '&') && p[nlen] == '=') {
            const char *start = p + nlen + 1;
            const char *end = strchr(start, '&');
            *raw_len = end ? (size_t)(end - start) : strlen(start);
            return start;
        }
        p += nlen;
    }
    return NULL;
}

/* 字段是否出现在 body 里 (只查名字, 不解码)。
 * 与 web_form_field 的 -1 组合可以区分 "字段缺失" 与 "值过长/非法被拒"。 */
static inline bool web_form_has_field(const char *body, const char *name)
{
    size_t raw_len = 0;
    return web_form_find_value(body, name, &raw_len) != NULL;
}

/* 从 urlencoded body 里取字段; 返回解出的长度, -1 = 没有或值放不下/非法 */
static inline int web_form_field(const char *body, const char *name, char *out, size_t out_len)
{
    size_t raw_len = 0;
    const char *value = web_form_find_value(body, name, &raw_len);
    if (!value) {
        return -1;
    }
    return web_urldecode(value, raw_len, out, out_len);
}
