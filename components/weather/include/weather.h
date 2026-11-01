/**
 * @file weather.h
 * @brief 天气子系统对上接口: 统一数据结构 + provider 注册表 + 配置加载。
 *
 * 设计约定:
 *  - ui 层只认 weather_current_t / weather_day_t, 加数据源不碰页面代码
 *  - 每个 provider 一个 C 文件 (HTTP + 解析到统一结构), 注册进 k_providers
 *  - 配置来源: NVS ("wx" 命名空间), 由配置页写入; 固件不内置账号/坐标
 *  - 拉取是同步阻塞的 (唤醒即拉, 拉完刷屏睡觉), 不做后台任务
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WEATHER_TEXT_MAX 48
#define WEATHER_DATE_MAX 12
#define WEATHER_DAYS_MAX 3

typedef struct {
    char condition[WEATHER_TEXT_MAX];
    float temperature_c;
    float feels_like_c;
    bool feels_valid;
    /* 详情页指标: v1 current 本来就返回, 解析按可选字段处理, 缺失置 valid=false */
    int humidity_pct;  /* 0..100 */
    bool humidity_valid;
    int wind_deg;      /* 风的来向 0..359 */
    int wind_scale;    /* 蒲福风级 */
    bool wind_valid;
    int pressure_hpa;  /* 海平面气压 */
    bool pressure_valid;
    int vis_m;         /* 能见度, 米 */
    bool vis_valid;
    int dew_c;         /* 露点, 取整摄氏度 */
    bool dew_valid;
    int uv_index;      /* 0..15 */
    bool uv_valid;
    int cloud_pct;     /* 云量 0..100 */
    bool cloud_valid;
} weather_current_t;

typedef struct {
    char local_date[WEATHER_DATE_MAX];
    char condition[WEATHER_TEXT_MAX];
    float low_c;
    float high_c;
    char sunrise[8]; /* "06:13", 空串=未知 */
    char sunset[8];
    int rain_chance; /* 0..100, -1 = 未知 */
} weather_day_t;

typedef struct {
    int aqi;
    char category[16];
    /* 首要污染物 (详情页显示): code 如 "pm2p5"/"pm10"/"o3", 空串 = 未知 */
    char primary_code[8];
    float primary_conc;    /* 对应污染物浓度 (pm 为 μg/m3, 其余为原始单位) */
    bool primary_valid;
} weather_air_t;

/** 逐小时预报的一条 (详情页曲线用) */
#define WEATHER_HOURLY_MAX 24
typedef struct {
    int hour;            /* 0..23 本地时, 取自 forecastTime */
    bool next_day;       /* 相对第一条跨了午夜 */
    float temp_c;
    int pop;             /* 降水概率 0..100, -1 = 未知 */
    char condition[WEATHER_TEXT_MAX];
} weather_hourly_t;

/* provider 编号: 新增数据源在此追加并在 provider.c 注册表加一行。
 * 编译期默认值取首个实现; NVS "wx"/provider (配置页写入) 可覆盖。 */
#define WEATHER_PROVIDER_QWEATHER 0

#define WEATHER_PROVIDER_DEFAULT WEATHER_PROVIDER_QWEATHER

typedef struct {
    int provider;
    char api_key[256];
    char api_host[64];
    char latitude[64];
    char longitude[64];
    char location[32]; /* 地点名称, 仅显示用 */
} weather_cfg_t;

typedef struct {
    const char *name;  /* 标识 (日志/内部用), ASCII */
    const char *label; /* 配置页"天气数据源"下拉框的显示名 */
    /** 校验配置完整可拉取 (key 格式/坐标/host 等) */
    bool (*validate)(const weather_cfg_t *cfg);
    esp_err_t (*fetch_current)(const weather_cfg_t *cfg, weather_current_t *out);
    esp_err_t (*fetch_daily)(const weather_cfg_t *cfg, weather_day_t *days, size_t cap,
                             size_t *count);
    /** 可选: 空气质量 (AQI). 数据源没实现时留空 */
    esp_err_t (*fetch_air)(const weather_cfg_t *cfg, weather_air_t *out);
    /** 可选: 逐小时预报 (天气详情页). 没实现留空或返回 ESP_ERR_NOT_SUPPORTED,
     *  调用方按"逐小时不可用"降级, 不影响其他数据。 */
    esp_err_t (*fetch_hourly)(const weather_cfg_t *cfg, weather_hourly_t *hours,
                              size_t cap, size_t *count);
} weather_provider_t;

/** 从 NVS ("wx") 载入配置, provider 默认取 WEATHER_PROVIDER_DEFAULT。
 *  返回 false = 当前数据源未配置完整 (如 Key 为空), 调用方显示提示。 */
bool weather_cfg_load(weather_cfg_t *out);

/** 把配置写入 NVS "wx"（Host 会归一化；Key 为空表示禁用天气）。
 *  字段校验失败返回 ESP_ERR_INVALID_ARG，NVS 失败返回对应错误。 */
esp_err_t weather_cfg_save(const weather_cfg_t *cfg);

/** 按编号取 provider (NVS 覆盖了编译期选择时用), 越界返回 NULL。 */
const weather_provider_t *weather_provider_get(int id);

/** 已注册 provider 数量; 配置页用 0..count-1 生成"天气数据源"下拉框。 */
size_t weather_provider_count(void);

#ifdef __cplusplus
}
#endif
