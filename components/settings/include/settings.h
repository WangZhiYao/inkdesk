/**
 * @file settings.h
 * @brief 设备配置网页 (按需启动): QWeather Key/Host/坐标/地点/刷新间隔 +
 *        刷新计划 (全天定时 / 活跃时段 / 仅手动).
 *
 * 运行期只在长按左+右进入配置模式时启动; 平时不跑 HTTP server.
 * 存储: NVS "wx" 命名空间 (与 weather_cfg_load 共用).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "schedule.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 刷新间隔上下限 (分钟). */
#define SETTINGS_REFRESH_MIN_MIN 1
#define SETTINGS_REFRESH_MIN_MAX 1440

/** 出厂默认刷新间隔 (分钟). 配置页写入 NVS "wx"/refresh_min 后以 NVS 为准,
 *  这里只是擦除 flash / 首次开机时的兜底值。 */
#define SETTINGS_REFRESH_MIN_DEFAULT 10

/* ---- 系统设置 (NVS "sys"), 配置页"系统"卡片 ---- */

/** 时区偏移范围 (分钟, 东为正): -12:00 .. +14:00, 默认 +8:00. */
#define SETTINGS_TZ_MIN_MIN (-12 * 60)
#define SETTINGS_TZ_MAX_MIN (14 * 60)
#define SETTINGS_TZ_DEFAULT_MIN (8 * 60)

/** NTP 服务器默认值 (配置页可改, 存 NVS "sys"/ntp). */
#define SETTINGS_NTP_DEFAULT "ntp.aliyun.com"

/** 低电量阈值 (%) 范围与默认值: 低于它时缩短配网/配置窗口. */
#define SETTINGS_LOW_BATT_MIN     5
#define SETTINGS_LOW_BATT_MAX     50
#define SETTINGS_LOW_BATT_DEFAULT 20

/** 启动配置网页 HTTP server (幂等). 调用前 AP 或 STA 已由 wifi_mgr 拉起. */
esp_err_t settings_portal_start(void);

/** 面板页顶部状态条: ap_mode = 热点直连 (否则 STA 已联网), 电池百分比
 *  未知传负值。须在 settings_portal_start() 之前调用 (页面按此渲染)。 */
void settings_set_panel_status(bool ap_mode, int battery_pct);

/** 配置窗口参数 (秒), 供 /status 给页面算倒计时: idle_s = 空闲关闭阈值,
 *  cap_s = 硬上限。真正决定何时退出的是 app_main 的循环, 这里只做上报;
 *  不调用时按 300 s / 3600 s 兜底。须在 settings_portal_start() 之前调用
 *  (portal_start 记录窗口起点)。 */
void settings_set_session_window(uint32_t idle_s, uint32_t cap_s);

/** 是否有相册上传正在处理。配置模式在到点退出前检查它, 避免把一次
 *  TMP -> INK 的写入从中间切断。 */
bool settings_album_busy(void);

/** 本次配置会话的一次性访问令牌 (8 个十六进制字符)。
 *  每次 settings_portal_start 重新生成; 所有页面/表单都要求
 *  ?t=<token> —— STA 模式下局域网里的任意客户端不能直接改配置,
 *  令牌只印在设备屏幕显示的 URL 上。启动门户后调用。 */
const char *settings_portal_token(void);

/** 距最后一次 HTTP 请求是否已超过 idle_ms (server 未启动返回 false). */
bool settings_idle_ms(uint32_t idle_ms);

/** 运行时刷新间隔 (分钟): NVS "wx"/"refresh_min" > default_min, 夹在 1..1440. */
int settings_refresh_min(int default_min);

/** 保存运行时刷新间隔 (1..1440 分钟). */
esp_err_t settings_save_refresh_min(int min);

/** 读取刷新计划 (总是成功: 未配置/非法项内部归一为全天定时, 窗口槽位置空). */
void settings_schedule(sched_t *out);

/** 保存刷新计划。窗口槽位 set=false 时擦除对应 NVS 键; mode 取
 *  sched_mode_t 枚举值, 越界返回 ESP_ERR_INVALID_ARG。 */
esp_err_t settings_save_schedule(const sched_t *s);

/** 时区偏移 (分钟, 东为正). 未配置或越界时返回 SETTINGS_TZ_DEFAULT_MIN. */
int settings_tz_offset_min(void);

/** 保存时区偏移; 范围外返回 ESP_ERR_INVALID_ARG. */
esp_err_t settings_save_tz_offset_min(int minutes);

/** 把已保存的时区写进 TZ 环境变量 (setenv + tzset).
 *  必须在 NVS 初始化之后、第一次读 RTC/localtime 之前调用. */
void settings_apply_tz(void);

/** 读取 NTP 服务器名到 out (总以 NUL 结尾, 未配置用默认值), 返回长度. */
size_t settings_ntp_host(char *out, size_t cap);

/** 保存 NTP 服务器名; 空/过长/含非法字符返回 ESP_ERR_INVALID_ARG. */
esp_err_t settings_save_ntp_host(const char *host);

/** 低电量阈值 (%). 未配置或越界时返回 SETTINGS_LOW_BATT_DEFAULT. */
int settings_low_batt_pct(void);

/** 保存低电量阈值; 范围外返回 ESP_ERR_INVALID_ARG. */
esp_err_t settings_save_low_batt_pct(int pct);

#ifdef __cplusplus
}
#endif
