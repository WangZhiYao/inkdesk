/**
 * @file wifi_mgr.h
 * @brief WiFi 管理: NVS 凭据 + STA 连接 + 配网 AP 模式.
 *        无凭据 (或强制) 时进配网: 开 SoftAP, 由 portal 模块提供网页.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "esp_wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WIFI_MGR_CONNECTED,    /* STA 已连接 (拿到 IP) */
    WIFI_MGR_FAILED,       /* 连接失败/超时 */
    WIFI_MGR_PROVISIONING, /* 配网模式: AP 已开, portal 运行中 */
    WIFI_MGR_SETUP_AP,     /* 配置模式 AP 已开 (无 portal), 由 settings 提供网页 */
} wifi_mgr_state_t;

/** 初始化 NVS; 可重复调用 (页满或版本不符时自动擦除重建). */
esp_err_t wifi_mgr_nvs_init(void);

/**
 * @brief 初始化 WiFi 并启动. 有凭据且非 force -> STA 连接 (阻塞至多 ~15s);
 *        无凭据、force 或连续失败达阈值 -> 进配网模式 (APSTA, 开放 AP +
 *        portal), 立即返回. 须最先于其他 wifi_mgr 接口调用.
 */
wifi_mgr_state_t wifi_mgr_start(bool force_provisioning);

/**
 * @brief 配置模式: 有凭据先尝试 STA (阻塞至多 ~15s, 不自动进配网);
 *        连不上或没凭据时开配置 AP (inkdesk-cfg-XXXX, 开放, 192.168.4.1).
 *        返回 CONNECTED / SETUP_AP / FAILED, 由调用方启动 settings 网页.
 */
wifi_mgr_state_t wifi_mgr_start_config(void);

/** 是否有已保存的 Wi-Fi 凭据 (不要求当前已连接). */
bool wifi_mgr_has_credentials(void);

/** 当前信号强度 (dBm), 未连接返回 0 */
int wifi_mgr_rssi(void);

/** 已保存/已连接的 SSID (未配置时为空串) */
const char *wifi_mgr_ssid(void);

/** 当前 IP 的字符串形式 (未连接为空串) */
const char *wifi_mgr_ip(void);

/** 当前 AP 名: 配网为 inkdesk-XXXX, 配置模式为 inkdesk-cfg-XXXX (MAC 后两字节) */
const char *wifi_mgr_ap_name(void);

/** 配网 AP 上已关联的客户端数 (0 = 没人连着); 供配网超时判断 */
int wifi_mgr_ap_client_count(void);

/** 保存凭据到 NVS (portal 调用). 保存后由调用方安排重启. */
esp_err_t wifi_mgr_save_credentials(const char *ssid, const char *pass);

/**
 * @brief 读回已保存的密码 (只给"留空 = 沿用当前密码"这类改写场景用).
 *        返回 ESP_ERR_NOT_FOUND = 没有凭据; 开放网络返回 ESP_OK + 空串.
 */
esp_err_t wifi_mgr_get_password(char *out, size_t cap);

/** 扫描周边 AP (阻塞 ~2s), 最多填 max 条, 返回实际条数 */
int wifi_mgr_scan(wifi_ap_record_t *records, int max);

#ifdef __cplusplus
}
#endif
