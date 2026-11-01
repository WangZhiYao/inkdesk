/**
 * @file portal.h
 * @brief SoftAP 配网门户: HTTP 网页 (选网/输密码) + DNS 劫持 (手机自动弹门户)
 *        + 系统联网探测 URL 重定向. 仅配网模式运行, 由 wifi_mgr 拉起.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 启动 HTTP 服务器与 DNS 劫持任务 (幂等). AP 已开时调用.
 */
esp_err_t portal_start(void);

/**
 * @brief 距最后一次 HTTP 请求是否已超过 idle_ms (portal 未启动返回 false).
 *        与 wifi_mgr_ap_client_count() 配合判断配网是否还有人在操作.
 */
bool portal_idle_ms(uint32_t idle_ms);

#ifdef __cplusplus
}
#endif
