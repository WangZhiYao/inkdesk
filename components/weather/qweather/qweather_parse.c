#include "qweather_parse.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"

static const cJSON *get(const cJSON *object, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(object, key);
}

/* v1 成功响应没有 code 字段 (metadata.tag 标识数据); 仅错误响应带 code (401/404...) */
static bool response_ok(const cJSON *root)
{
    const cJSON *code = get(root, "code");
    if (code == NULL) return true;
    if (cJSON_IsString(code) && code->valuestring) return strcmp(code->valuestring, "200") == 0;
    return cJSON_IsNumber(code) && code->valuedouble == 200.0;
}

static bool read_number(const cJSON *object, const char *key, float *out)
{
    const cJSON *value = get(object, key);
    if (cJSON_IsNumber(value)) {
        *out = (float)value->valuedouble;
    } else if (cJSON_IsString(value) && value->valuestring && value->valuestring[0]) {
        char *end = NULL;
        *out = strtof(value->valuestring, &end);
        if (!end || end == value->valuestring || *end) return false;
    } else {
        return false;
    }
    return isfinite(*out);
}

static bool read_text(const cJSON *object, const char *parent, char *out, size_t capacity)
{
    const cJSON *group = get(object, parent);
    const cJSON *text = get(group, "text");
    if (!cJSON_IsString(text) || !text->valuestring) return false;
    size_t length = strlen(text->valuestring);
    if (length == 0 || length >= capacity) return false;
    memcpy(out, text->valuestring, length + 1);
    return true;
}

/* v1 实时天气: 字段在根级 (condition.text / temperature.value), 无 current 包装 */
esp_err_t qweather_parse_current_json(const char *json, weather_current_t *out)
{
    if (!json || !out) return ESP_ERR_INVALID_ARG;
    cJSON *root = cJSON_Parse(json);
    if (!root) return ESP_ERR_INVALID_RESPONSE;
    const cJSON *temperature = get(root, "temperature");
    weather_current_t parsed = {0};
    bool valid = response_ok(root) &&
                 read_text(root, "condition", parsed.condition, sizeof(parsed.condition)) &&
                 read_number(temperature, "value", &parsed.temperature_c);
    float v = 0;
    if (valid && read_number(get(root, "feelsLike"), "value", &v)) {
        parsed.feels_like_c = v;
        parsed.feels_valid = true;
    }
    /* 详情页指标 (全部可选): humidity/cloudCover 为 0..1 小数 */
    if (valid && read_number(root, "humidity", &v) && v >= 0 && v <= 1) {
        parsed.humidity_pct = (int)lroundf(v * 100.0f);
        parsed.humidity_valid = true;
    }
    if (valid && read_number(root, "cloudCover", &v) && v >= 0 && v <= 1) {
        parsed.cloud_pct = (int)lroundf(v * 100.0f);
        parsed.cloud_valid = true;
    }
    const cJSON *wind = get(root, "wind");
    float deg = 0, scale = 0;
    if (valid && read_number(get(wind, "direction"), "degree", &deg) && deg >= 0 && deg <= 359 &&
        read_number(wind, "scale", &scale)) {
        parsed.wind_deg = (int)lroundf(deg);
        parsed.wind_scale = (int)lroundf(scale);
        parsed.wind_valid = true;
    }
    if (valid && read_number(get(root, "pressure"), "value", &v) && v >= 300 && v <= 1100) {
        parsed.pressure_hpa = (int)lroundf(v);
        parsed.pressure_valid = true;
    }
    if (valid && read_number(get(root, "visibility"), "value", &v) && v >= 0) {
        parsed.vis_m = (int)lroundf(v);
        parsed.vis_valid = true;
    }
    if (valid && read_number(get(root, "dewPoint"), "value", &v)) {
        parsed.dew_c = (int)lroundf(v);
        parsed.dew_valid = true;
    }
    if (valid && read_number(root, "uvIndex", &v) && v >= 0 && v <= 15) {
        parsed.uv_index = (int)lroundf(v);
        parsed.uv_valid = true;
    }
    cJSON_Delete(root);
    if (!valid) return ESP_ERR_INVALID_RESPONSE;
    *out = parsed;
    return ESP_OK;
}

/* "2026-10-31T06:13+08:00" -> "06:13" */
static void copy_hhmm(const cJSON *parent, const char *key, char out[8])
{
    out[0] = '\0';
    const cJSON *value = get(parent, key);
    if (!cJSON_IsString(value) || !value->valuestring) return;
    const char *t = strchr(value->valuestring, 'T');
    if (!t || strlen(t + 1) < 5) return;
    const char *p = t + 1;
    for (int i = 0; i < 5; i++) {
        if (i == 2 ? p[i] != ':' : (p[i] < '0' || p[i] > '9')) return;
    }
    memcpy(out, p, 5);
    out[5] = '\0';
}

static bool copy_date(const cJSON *day, char out[WEATHER_DATE_MAX])
{
    const cJSON *date = get(day, "forecastStartTime");
    if (!cJSON_IsString(date) || !date->valuestring || strlen(date->valuestring) < 10) return false;
    const char *s = date->valuestring;
    if (s[4] != '-' || s[7] != '-') return false;
    for (int i = 0; i < 10; ++i) {
        if (i != 4 && i != 7 && (s[i] < '0' || s[i] > '9')) return false;
    }
    memcpy(out, s, 10);
    out[10] = '\0';
    return true;
}

esp_err_t qweather_parse_daily_json(const char *json, weather_day_t *out, size_t capacity,
                                    size_t *count)
{
    if (!json || !out || !count || capacity == 0) return ESP_ERR_INVALID_ARG;
    *count = 0;
    cJSON *root = cJSON_Parse(json);
    if (!root) return ESP_ERR_INVALID_RESPONSE;
    const cJSON *days = get(root, "days");
    bool valid = response_ok(root) && cJSON_IsArray(days);
    size_t parsed_count = 0;
    if (valid) {
        const size_t limit = capacity < WEATHER_DAYS_MAX ? capacity : WEATHER_DAYS_MAX;
        const cJSON *item;
        cJSON_ArrayForEach(item, days)
        {
            /* cppcheck 把 ArrayForEach 宏当单次执行, 误报 limit<0; 此为越界守卫 */
            // cppcheck-suppress unsignedLessThanZero
            if (parsed_count >= limit) break;
            weather_day_t parsed = {0};
            const cJSON *daytime = get(item, "daytime");
            const cJSON *low = get(item, "temperatureMin");
            const cJSON *high = get(item, "temperatureMax");
            parsed.rain_chance = -1;
            if (!copy_date(item, parsed.local_date) ||
                !read_text(daytime, "condition", parsed.condition, sizeof(parsed.condition)) ||
                !read_number(low, "value", &parsed.low_c) ||
                !read_number(high, "value", &parsed.high_c) || parsed.low_c > parsed.high_c) {
                break; /* 坏条目截断后续, 已解析的天数保留 (最后一天缺字段常见) */
            }
            copy_hhmm(get(item, "astro"), "sunrise", parsed.sunrise);
            copy_hhmm(get(item, "astro"), "sunset", parsed.sunset);
            const cJSON *precip = get(daytime, "precipitation");
            float prob = 0;
            if (read_number(precip, "probability", &prob) && prob >= 0 && prob <= 1) {
                parsed.rain_chance = (int)lroundf(prob * 100.0f);
            }
            out[parsed_count++] = parsed;
        }
    }
    cJSON_Delete(root);
    if (!valid || parsed_count == 0) return ESP_ERR_INVALID_RESPONSE;
    *count = parsed_count;
    return ESP_OK;
}

/* 空气质量 v1: indexes[] 里优先取 cn-mee (中国 AQI), 否则取第一个有数值的 */
esp_err_t qweather_parse_air_json(const char *json, weather_air_t *out)
{
    if (!json || !out) return ESP_ERR_INVALID_ARG;
    cJSON *root = cJSON_Parse(json);
    if (!root) return ESP_ERR_INVALID_RESPONSE;

    const cJSON *indexes = get(root, "indexes");
    const cJSON *chosen = NULL;
    if (response_ok(root) && cJSON_IsArray(indexes)) {
        const cJSON *item;
        cJSON_ArrayForEach(item, indexes)
        {
            const cJSON *code = get(item, "code");
            if (cJSON_IsString(code) && code->valuestring &&
                strcmp(code->valuestring, "cn-mee") == 0) {
                chosen = item;
                break;
            }
        }
        if (!chosen) {
            cJSON_ArrayForEach(item, indexes)
            {
                if (cJSON_IsNumber(get(item, "aqi"))) {
                    chosen = item;
                    break;
                }
            }
        }
    }

    weather_air_t parsed = {0};
    bool valid = false;
    if (chosen) {
        const cJSON *aqi = get(chosen, "aqi");
        const cJSON *category = get(chosen, "category");
        if (cJSON_IsNumber(aqi)) {
            parsed.aqi = (int)lroundf((float)aqi->valuedouble);
            valid = true;
        }
        if (cJSON_IsString(category) && category->valuestring) {
            snprintf(parsed.category, sizeof(parsed.category), "%s", category->valuestring);
        }
        /* 首要污染物 code (如 "pm2p5"), 再到 pollutants[] 里找浓度 */
        const cJSON *primary = get(chosen, "primaryPollutant");
        const cJSON *pcode = get(primary, "code");
        if (cJSON_IsString(pcode) && pcode->valuestring && pcode->valuestring[0]) {
            snprintf(parsed.primary_code, sizeof(parsed.primary_code), "%s", pcode->valuestring);
            const cJSON *pollutants = get(root, "pollutants");
            if (cJSON_IsArray(pollutants)) {
                const cJSON *item;
                cJSON_ArrayForEach(item, pollutants)
                {
                    const cJSON *code = get(item, "code");
                    if (cJSON_IsString(code) && code->valuestring &&
                        strcmp(code->valuestring, parsed.primary_code) == 0) {
                        float conc = 0;
                        if (read_number(get(item, "concentration"), "value", &conc)) {
                            parsed.primary_conc = conc;
                            parsed.primary_valid = true;
                        }
                        break;
                    }
                }
            }
        }
    }
    cJSON_Delete(root);
    if (!valid) return ESP_ERR_INVALID_RESPONSE;
    *out = parsed;
    return ESP_OK;
}

/* 逐小时 v1: "2026-11-16T14:00+08:00" -> 小时数; 日期不同则记 next_day */
static bool parse_hour_item(const cJSON *item, const char *first_date, weather_hourly_t *out)
{
    const cJSON *ftime = get(item, "forecastTime");
    if (!cJSON_IsString(ftime) || !ftime->valuestring || strlen(ftime->valuestring) < 13) {
        return false;
    }
    const char *s = ftime->valuestring;
    if (s[4] != '-' || s[7] != '-') return false;
    const char *t = strchr(s, 'T');
    if (!t || t[1] < '0' || t[1] > '9' || t[2] < '0' || t[2] > '9') return false;
    out->hour = (t[1] - '0') * 10 + (t[2] - '0');
    out->next_day = strncmp(s, first_date, 10) != 0;
    out->pop = -1;
    float prob = 0;
    if (read_number(get(item, "precipitation"), "probability", &prob) && prob >= 0 && prob <= 1) {
        out->pop = (int)lroundf(prob * 100.0f);
    }
    return read_text(item, "condition", out->condition, sizeof(out->condition)) &&
           read_number(get(item, "temperature"), "value", &out->temp_c);
}

esp_err_t qweather_parse_hourly_json(const char *json, weather_hourly_t *out, size_t capacity,
                                     size_t *count)
{
    if (!json || !out || !count || capacity == 0) return ESP_ERR_INVALID_ARG;
    *count = 0;
    cJSON *root = cJSON_Parse(json);
    if (!root) return ESP_ERR_INVALID_RESPONSE;
    const cJSON *hours = get(root, "hours");
    bool valid = response_ok(root) && cJSON_IsArray(hours);
    size_t parsed_count = 0;
    if (valid) {
        /* 第一条的日期作为"今天"基准, 拿不到整段拒绝 */
        const cJSON *first = cJSON_GetArrayItem(hours, 0);
        const cJSON *ftime = first ? get(first, "forecastTime") : NULL;
        if (!cJSON_IsString(ftime) || !ftime->valuestring || strlen(ftime->valuestring) < 10) {
            valid = false;
        } else {
            char first_date[11];
            memcpy(first_date, ftime->valuestring, 10);
            first_date[10] = '\0';
            const size_t limit = capacity < WEATHER_HOURLY_MAX ? capacity : WEATHER_HOURLY_MAX;
            const cJSON *item;
            cJSON_ArrayForEach(item, hours)
            {
                /* 同 daily: 越界守卫, cppcheck 宏循环值流误报 */
                // cppcheck-suppress unsignedLessThanZero
                if (parsed_count >= limit) break;
                weather_hourly_t parsed = {0};
                if (!parse_hour_item(item, first_date, &parsed)) {
                    break; /* 坏条目截断, 已解析的保留 */
                }
                out[parsed_count++] = parsed;
            }
        }
    }
    cJSON_Delete(root);
    if (!valid || parsed_count == 0) return ESP_ERR_INVALID_RESPONSE;
    *count = parsed_count;
    return ESP_OK;
}
