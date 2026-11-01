/**
 * @file cfg.c
 * @brief 天气配置加载/保存。配置只存 NVS ("wx" 命名空间), 由配置页写入;
 *        固件不内置 Key/Host/坐标, 未配置时相当于天气功能关闭。
 */
#include "weather.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_check.h"
#include "esp_log.h"
#include "nvs.h"

#define WX_NVS_NS "wx"

static const char *TAG = "wx_cfg";

/* 用户常贴完整 URL 进 host 字段: 容忍 scheme 前缀与首尾斜杠,
 * 域名合法性仍由 provider 的 validate 把关 */
static void strip_host(const char *in, char *out, size_t cap)
{
    const char *p = in;
    if (strncmp(p, "https://", 8) == 0) {
        p += 8;
    } else if (strncmp(p, "http://", 7) == 0) {
        p += 7;
    }
    while (*p == '/') {
        p++;
    }
    size_t len = strlen(p);
    while (len > 0 && p[len - 1] == '/') {
        len--;
    }
    if (len >= cap) {
        len = cap - 1;
    }
    memcpy(out, p, len);
    out[len] = '\0';
}

/* NVS 读字符串; 返回 key 是否存在。存在但为空串也要如实返回,
 * 这样 Key 可以被显式清空 (禁用天气)。 */
static bool nvs_str(nvs_handle_t h, const char *key, char *out, size_t cap)
{
    out[0] = '\0';
    size_t len = cap;
    return nvs_get_str(h, key, out, &len) == ESP_OK;
}

bool weather_cfg_load(weather_cfg_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->provider = WEATHER_PROVIDER_DEFAULT;

    /* 编译期没有默认值: 未配置时字段为空, 页面提示去配置页填写 (NVS "wx") */
    nvs_handle_t h;
    if (nvs_open(WX_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        char v[256];
        if (nvs_str(h, "provider", v, sizeof(v)) && v[0]) {
            out->provider = atoi(v);
        }
        /* Key 允许空串: 表示用户在配置页清除了 Key (禁用天气) */
        if (nvs_str(h, "key", v, sizeof(v))) {
            strlcpy(out->api_key, v, sizeof(out->api_key));
        }
        if (nvs_str(h, "host", v, sizeof(v)) && v[0]) {
            strlcpy(out->api_host, v, sizeof(out->api_host));
        }
        if (nvs_str(h, "lat", v, sizeof(v)) && v[0]) {
            strlcpy(out->latitude, v, sizeof(out->latitude));
        }
        if (nvs_str(h, "lon", v, sizeof(v)) && v[0]) {
            strlcpy(out->longitude, v, sizeof(out->longitude));
        }
        /* 地点允许空串: 配置页清空后页面就不显示地点 */
        if (nvs_str(h, "place", v, sizeof(v))) {
            strlcpy(out->location, v, sizeof(out->location));
        }
        nvs_close(h);
    }

    char raw[64];
    strlcpy(raw, out->api_host, sizeof(raw));
    strip_host(raw, out->api_host, sizeof(out->api_host));

    const weather_provider_t *p = weather_provider_get(out->provider);
    if (!p) {
        ESP_LOGW(TAG, "unknown provider %d", out->provider);
        return false;
    }
    return p->validate(out);
}

esp_err_t weather_cfg_save(const weather_cfg_t *cfg)
{
    if (!cfg) {
        return ESP_ERR_INVALID_ARG;
    }

    weather_cfg_t c = *cfg;
    char raw[64];
    strlcpy(raw, c.api_host, sizeof(raw));
    strip_host(raw, c.api_host, sizeof(c.api_host));

    const weather_provider_t *p = weather_provider_get(c.provider);
    if (!p) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Key 为空表示禁用天气, 允许保存; 有 Key 时必须通过 provider 校验 */
    if (c.api_key[0] && !p->validate(&c)) {
        ESP_LOGW(TAG, "reject invalid weather config");
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(WX_NVS_NS, NVS_READWRITE, &h), TAG, "nvs open");
    char provider[16];
    snprintf(provider, sizeof(provider), "%d", c.provider);
    esp_err_t err = nvs_set_str(h, "provider", provider);
    if (err == ESP_OK) {
        err = nvs_set_str(h, "key", c.api_key);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(h, "host", c.api_host);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(h, "lat", c.latitude);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(h, "lon", c.longitude);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(h, "place", c.location);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}
