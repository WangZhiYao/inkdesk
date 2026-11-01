/**
 * @file ui.h
 * @brief 页面渲染入口。页面只画帧缓冲, 不碰面板与电源。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "canvas.h"
#include "charger_regs.h" /* chg_state_t: 底栏充电状态 (纯枚举, 主机端渲染可用) */
#include "todo.h"
#include "weather.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 底栏右端内容: 电量 (或充电状态), 以及插卡时的 SD 剩余容量 */
typedef struct {
    int battery_pct;
    chg_state_t chg_state;  /* 充电状态; 0 = CHG_IDLE (零初始化即"未充电") */
    bool sd_valid;          /* 本次唤醒挂载 SD 成功, 容量可用 */
    uint64_t sd_free_bytes; /* FATFS 剩余空间, sd_valid 时有效 */
} ui_bar_t;

typedef struct {
    struct tm now;
    bool time_valid;

    float temp_c;
    float rh;
    bool th_valid;

    int battery_mv;
    ui_bar_t bar; /* 底栏: 电量 + (插卡时) SD 剩余容量 */

    /* 网络与天气 */
    bool wifi_ok;       /* 本次唤醒 STA 连上并拿到 IP */
    bool sntp_ok;       /* 本次唤醒 SNTP 对时成功 */
    bool wx_configured; /* 天气配置完整 */
    bool wx_now_valid;
    bool wx_daily_valid;
    weather_current_t wx_now;
    weather_day_t wx_days[WEATHER_DAYS_MAX];
    int wx_day_count;
    char wx_place[32];
    bool air_valid;
    weather_air_t air;

    /* 天气详情页 (page_wx): 逐小时预报, 拉取失败/未实现时置 false, 页面降级 */
    bool wx_hourly_valid;
    weather_hourly_t wx_hours[WEATHER_HOURLY_MAX];
    int wx_hour_count;

    /* 多页面: app_main 写入; 底栏据此画页码点 (count < 2 不画) */
    int page_index;
    int page_count;

    /* 农历与节气 (由 app_main 用 calendar 组件算好) */
    char lunar[24]; /* 如 "九月廿二", 空串表示不可用 */
    char term[20];  /* 当前节气及第几天, 如 "霜降 第9天", 空串表示不可用 */

    /* 待办 (app_main 从 NVS "todo" 读好; 面板页写入) */
    todo_list_t todos;
} ui_state_t;

void page_today(canvas_t *c, const ui_state_t *st);

/** 天气详情页: 逐小时曲线 + 实况指标 + 空气/日照/环境。
 *  逐小时不可用时中卡降级为三日趋势, 其余布局不变。 */
void page_wx(canvas_t *c, const ui_state_t *st);

/** 相册页空态卡 (无卡/无照片/文件全坏)。照片本身由 app_main 从 .ink
 *  直拷进帧缓冲, 不经过页面渲染; files_bad = 有照片但全部加载失败。 */
void page_album_empty(canvas_t *c, const ui_state_t *st, bool files_bad);

/** 配网提示页: 无凭据时显示 AP 名与操作步骤, 引导手机连入配网门户。 */
void page_provision(canvas_t *c, const char *ap_name, const char *ip, const ui_bar_t *bar);

/** 配网超时页: 告知配网已关闭, hint 给下一步动作。 */
void page_provision_closed(canvas_t *c, const char *hint, const ui_bar_t *bar);

/** 设备配置模式页: ap_name 非空走 SoftAP 指引, 为空走 STA (ssid/url) 指引。 */
void page_config_mode(canvas_t *c, const char *ap_name, const char *ssid, const char *url,
                      const ui_bar_t *bar);

/** 配置模式启动失败页 (正常退出直接重启回主页, 不画此页)。 */
void page_config_closed(canvas_t *c, const char *hint, const ui_bar_t *bar);

#ifdef __cplusplus
}
#endif
