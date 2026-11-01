/**
 * @file qweather_parse.h
 * @brief 和风 v1 JSON 解析 (实况 / 逐日 / 空气 / 逐小时), 失败返回 ESP_ERR_INVALID_RESPONSE。
 */
#pragma once

#include "weather.h"

esp_err_t qweather_parse_current_json(const char *json, weather_current_t *out);
esp_err_t qweather_parse_daily_json(const char *json, weather_day_t *out, size_t capacity,
                                    size_t *count);

/** 空气质量 v1: indexes[] 里取 cn-mee 的 AQI / category / 首要污染物 */
esp_err_t qweather_parse_air_json(const char *json, weather_air_t *out);

/** 逐小时 v1: hours[] -> 温度/降水概率/天气文本, 至少一条成功才算有效 */
esp_err_t qweather_parse_hourly_json(const char *json, weather_hourly_t *out, size_t capacity,
                                     size_t *count);
