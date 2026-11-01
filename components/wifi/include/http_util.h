/**
 * @file http_util.h
 * @brief 配网门户 / 设备面板网页共用的 httpd 工具 (static inline)。
 *        空闲打点与 POST body 读取原本在 portal.c / settings.c 各有一份,
 *        行为还不一致 (一个静默截断超长表单、一个超时死循环), 统一在这里。
 *        纯 Web 逻辑 (转义/表单解析) 仍在 web_util.h, 主机端可测。
 */
#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_timer.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------- 空闲打点 (uint32 ms, 回绕安全) ---------------- */

static inline uint32_t httpd_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/** 每个 handler 入口调一次: 有请求就说明用户还在操作 */
static inline void httpd_touch(_Atomic uint32_t *last_req_ms)
{
    atomic_store(last_req_ms, httpd_now_ms());
}

/** 距最后一次请求是否已超过 idle_ms */
static inline bool httpd_idle_for_ms(_Atomic uint32_t *last_req_ms, uint32_t idle_ms)
{
    uint32_t last = atomic_load(last_req_ms);
    return (uint32_t)(httpd_now_ms() - last) >= idle_ms;
}

/* ---------------- 收发 ---------------- */

static inline esp_err_t httpd_send_str(httpd_req_t *req, const char *s)
{
    return httpd_resp_send_chunk(req, s, strlen(s));
}

/** 空闲/断流客户端收 body 的累计上限: esp_http_server 单 worker 顺序执行
 *  handler, 只按"每次 recv 超时就重试"会永远重试下去, 冻结整个门户。 */
#define HTTPD_BODY_TIMEOUT_MS 10000

/** 读 POST body 到 body (NUL 结尾)。
 *  body 为空或 >= cap-1 返回 ESP_ERR_INVALID_SIZE (不静默截断: 表单被
 *  截掉尾巴后解析出的密码/Key 是错的); 断流由累计超时兜底。 */
static inline esp_err_t httpd_read_body(httpd_req_t *req, char *body, size_t cap)
{
    if (req->content_len <= 0 || req->content_len >= (int)cap) {
        return ESP_ERR_INVALID_SIZE;
    }
    const int64_t deadline_us = esp_timer_get_time() + (int64_t)HTTPD_BODY_TIMEOUT_MS * 1000;
    const int want = (int)req->content_len;
    int got = 0;
    while (got < want) {
        int r = httpd_req_recv(req, body + got, want - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (esp_timer_get_time() >= deadline_us) {
                return ESP_ERR_TIMEOUT;
            }
            continue;
        }
        if (r <= 0) {
            return ESP_FAIL;
        }
        got += r;
    }
    body[got] = '\0';
    return ESP_OK;
}

/** 读 POST body 的原始字节 (二进制安全, 不补 NUL)。
 *  调用方先看 content_len 分配缓冲再整段读入; 与 httpd_read_body 同样的
 *  断流超时兜底。content_len 与 len 不一致直接拒绝。 */
static inline esp_err_t httpd_read_body_bin(httpd_req_t *req, void *buf, size_t len)
{
    if (len == 0 || (size_t)req->content_len != len) {
        return ESP_ERR_INVALID_SIZE;
    }
    const int64_t deadline_us = esp_timer_get_time() + (int64_t)HTTPD_BODY_TIMEOUT_MS * 1000;
    char *p = buf;
    size_t got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, p + got, (int)(len - got));
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (esp_timer_get_time() >= deadline_us) {
                return ESP_ERR_TIMEOUT;
            }
            continue;
        }
        if (r <= 0) {
            return ESP_FAIL;
        }
        got += (size_t)r;
    }
    return ESP_OK;
}

#ifdef __cplusplus
}
#endif
