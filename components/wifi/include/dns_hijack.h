/**
 * @file dns_hijack.h
 * @brief SoftAP DNS 劫持: 把手机探测域名全部解析到 AP 自己的 IP,
 *        配合 HTTP 302 触发"需要登录"门户. 配网与配置模式共用.
 */
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 启动 DNS 劫持任务 (幂等). 调用前 AP netif 必须已创建并启动. */
esp_err_t wifi_dns_hijack_start(void);

#ifdef __cplusplus
}
#endif
