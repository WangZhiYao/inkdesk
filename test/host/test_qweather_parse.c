/**
 * @file test_qweather_parse.c
 * @brief qweather_parse.c 的 JSON 解析测试 (v1 current / daily / air)。
 *        覆盖正常路径、错误响应、缺字段、坏条目截断、容量上限与注入形态。
 */
#include <math.h>
#include <string.h>

#include "test_util.h"
#include "qweather_parse.h"

static void test_current_ok(void)
{
    weather_current_t cur;
    const char *ok = "{"
                     "\"condition\":{\"text\":\"多云\"},"
                     "\"temperature\":{\"value\":\"25.6\"},"
                     "\"feelsLike\":{\"value\":\"23.1\"}"
                     "}";
    CHECK(qweather_parse_current_json(ok, &cur) == ESP_OK);
    CHECK(strcmp(cur.condition, "多云") == 0);
    CHECK(fabsf(cur.temperature_c - 25.6f) < 0.01f);
    CHECK(cur.feels_valid);
    CHECK(fabsf(cur.feels_like_c - 23.1f) < 0.01f);

    /* 数字形式 (非字符串) 也要接受 */
    const char *ok_num = "{"
                         "\"condition\":{\"text\":\"晴\"},"
                         "\"temperature\":{\"value\":-3.5}"
                         "}";
    CHECK(qweather_parse_current_json(ok_num, &cur) == ESP_OK);
    CHECK(fabsf(cur.temperature_c + 3.5f) < 0.01f);
    CHECK(!cur.feels_valid); /* feelsLike 缺失是可选的 */
}

static void test_current_fail(void)
{
    weather_current_t cur;
    /* 错误响应带 code (v1 仅错误带): 拒绝 */
    CHECK(qweather_parse_current_json("{\"code\":\"401\",\"condition\":{\"text\":\"x\"},"
                                      "\"temperature\":{\"value\":\"1\"}}",
                                      &cur) == ESP_ERR_INVALID_RESPONSE);
    /* code 为数字 200 的形态按成功处理 */
    CHECK(qweather_parse_current_json("{\"code\":200,\"condition\":{\"text\":\"x\"},"
                                      "\"temperature\":{\"value\":\"1\"}}",
                                      &cur) == ESP_OK);
    /* 缺 condition / temperature */
    CHECK(qweather_parse_current_json("{\"temperature\":{\"value\":\"1\"}}", &cur) ==
          ESP_ERR_INVALID_RESPONSE);
    CHECK(qweather_parse_current_json("{\"condition\":{\"text\":\"x\"}}", &cur) ==
          ESP_ERR_INVALID_RESPONSE);
    /* 温度是脏字符串 */
    CHECK(qweather_parse_current_json("{\"condition\":{\"text\":\"x\"},"
                                      "\"temperature\":{\"value\":\"abc\"}}",
                                      &cur) == ESP_ERR_INVALID_RESPONSE);
    /* 非法 JSON */
    CHECK(qweather_parse_current_json("{\"condition\":", &cur) == ESP_ERR_INVALID_RESPONSE);
    CHECK(qweather_parse_current_json(NULL, &cur) == ESP_ERR_INVALID_ARG);
}

static void test_daily(void)
{
    weather_day_t days[WEATHER_DAYS_MAX];
    size_t n = 0;
    const char *ok =
        "{"
        "\"days\":["
        "{\"forecastStartTime\":\"2026-11-14T06:13+08:00\","
        "\"daytime\":{\"condition\":{\"text\":\"小雨\"},\"precipitation\":{\"probability\":0.6}},"
        "\"temperatureMin\":{\"value\":\"11.2\"},\"temperatureMax\":{\"value\":\"18.4\"},"
        "\"astro\":{\"sunrise\":\"2026-11-14T06:31+08:00\",\"sunset\":\"2026-11-14T17:20+08:00\"}},"
        "{\"forecastStartTime\":\"2026-11-15T06:13+08:00\","
        "\"daytime\":{\"condition\":{\"text\":\"晴\"}},"
        "\"temperatureMin\":{\"value\":\"9\"},\"temperatureMax\":{\"value\":\"19\"}}"
        "]}";
    CHECK(qweather_parse_daily_json(ok, days, WEATHER_DAYS_MAX, &n) == ESP_OK);
    CHECK(n == 2);
    CHECK(strcmp(days[0].local_date, "2026-11-14") == 0);
    CHECK(strcmp(days[0].condition, "小雨") == 0);
    CHECK(days[0].rain_chance == 60);
    CHECK(strcmp(days[0].sunrise, "06:31") == 0);
    CHECK(strcmp(days[0].sunset, "17:20") == 0);
    CHECK(days[1].rain_chance == -1);  /* probability 缺失 -> 未知 */
    CHECK(days[1].sunrise[0] == '\0'); /* astro 缺失 -> 空串 */

    /* 容量上限: capacity=1 只收第一天 */
    n = 99;
    CHECK(qweather_parse_daily_json(ok, days, 1, &n) == ESP_OK);
    CHECK(n == 1);

    /* 坏条目 (low > high) 截断后续, 已解析的保留 */
    const char *mid_bad =
        "{"
        "\"days\":["
        "{\"forecastStartTime\":\"2026-11-14T06:13+08:00\","
        "\"daytime\":{\"condition\":{\"text\":\"晴\"}},"
        "\"temperatureMin\":{\"value\":\"10\"},\"temperatureMax\":{\"value\":\"20\"}},"
        "{\"forecastStartTime\":\"2026-11-15T06:13+08:00\","
        "\"daytime\":{\"condition\":{\"text\":\"晴\"}},"
        "\"temperatureMin\":{\"value\":\"30\"},\"temperatureMax\":{\"value\":\"20\"}},"
        "{\"forecastStartTime\":\"2026-11-16T06:13+08:00\","
        "\"daytime\":{\"condition\":{\"text\":\"晴\"}},"
        "\"temperatureMin\":{\"value\":\"8\"},\"temperatureMax\":{\"value\":\"21\"}}"
        "]}";
    n = 99;
    CHECK(qweather_parse_daily_json(mid_bad, days, WEATHER_DAYS_MAX, &n) == ESP_OK);
    CHECK(n == 1);

    /* 第一条就坏 -> 整体失败 */
    const char *first_bad = "{\"days\":[{\"forecastStartTime\":\"2026-11-14\"}]}";
    CHECK(qweather_parse_daily_json(first_bad, days, WEATHER_DAYS_MAX, &n) ==
          ESP_ERR_INVALID_RESPONSE);
    /* days 不是数组 */
    CHECK(qweather_parse_daily_json("{\"days\":{}}", days, WEATHER_DAYS_MAX, &n) ==
          ESP_ERR_INVALID_RESPONSE);
}

static void test_air(void)
{
    weather_air_t air;
    /* 优先 cn-mee, 不是第一个 */
    const char *ok = "{\"indexes\":["
                     "{\"code\":\"us-epa\",\"aqi\":88,\"category\":\"US AQI\"},"
                     "{\"code\":\"cn-mee\",\"aqi\":42,\"category\":\"良\"}"
                     "]}";
    CHECK(qweather_parse_air_json(ok, &air) == ESP_OK);
    CHECK(air.aqi == 42);
    CHECK(strcmp(air.category, "良") == 0);

    /* 没有 cn-mee: 回退到第一个有数值 aqi 的 */
    const char *fallback = "{\"indexes\":[{\"code\":\"us-epa\"},"
                           "{\"code\":\"who\",\"aqi\":77,\"category\":\"Moderate\"}]}";
    CHECK(qweather_parse_air_json(fallback, &air) == ESP_OK);
    CHECK(air.aqi == 77);

    CHECK(qweather_parse_air_json("{\"indexes\":[]}", &air) == ESP_ERR_INVALID_RESPONSE);
    CHECK(qweather_parse_air_json("{}", &air) == ESP_ERR_INVALID_RESPONSE);
}

static void test_current_extras(void)
{
    weather_current_t cur;
    const char *ok = "{"
                     "\"condition\":{\"text\":\"多云\"},"
                     "\"temperature\":{\"value\":\"18.2\"},"
                     "\"humidity\":0.62,"
                     "\"wind\":{\"direction\":{\"degree\":45},\"scale\":2},"
                     "\"pressure\":{\"value\":1012},"
                     "\"visibility\":{\"value\":24000},"
                     "\"dewPoint\":{\"value\":9.4},"
                     "\"uvIndex\":2,"
                     "\"cloudCover\":0.4"
                     "}";
    CHECK(qweather_parse_current_json(ok, &cur) == ESP_OK);
    CHECK(cur.humidity_valid && cur.humidity_pct == 62);
    CHECK(cur.wind_valid && cur.wind_deg == 45 && cur.wind_scale == 2);
    CHECK(cur.pressure_valid && cur.pressure_hpa == 1012);
    CHECK(cur.vis_valid && cur.vis_m == 24000);
    CHECK(cur.dew_valid && cur.dew_c == 9);
    CHECK(cur.uv_valid && cur.uv_index == 2);
    CHECK(cur.cloud_valid && cur.cloud_pct == 40);

    /* 指标全部缺失: 基本字段仍有效, 指标 valid 全 false */
    const char *bare = "{\"condition\":{\"text\":\"晴\"},\"temperature\":{\"value\":\"20\"}}";
    CHECK(qweather_parse_current_json(bare, &cur) == ESP_OK);
    CHECK(!cur.humidity_valid && !cur.wind_valid && !cur.pressure_valid);
    CHECK(!cur.vis_valid && !cur.dew_valid && !cur.uv_valid && !cur.cloud_valid);

    /* 越界湿度 (1.5) 拒绝该指标, 不影响整体 */
    const char *bad_hum = "{\"condition\":{\"text\":\"晴\"},\"temperature\":{\"value\":\"20\"},"
                          "\"humidity\":1.5}";
    CHECK(qweather_parse_current_json(bad_hum, &cur) == ESP_OK);
    CHECK(!cur.humidity_valid);
}

static void test_hourly(void)
{
    weather_hourly_t hours[WEATHER_HOURLY_MAX];
    size_t n = 0;
    const char *ok = "{"
                     "\"hours\":["
                     "{\"forecastTime\":\"2026-11-16T14:00+08:00\","
                     "\"condition\":{\"text\":\"多云\"},\"temperature\":{\"value\":17},"
                     "\"precipitation\":{\"probability\":0.0}},"
                     "{\"forecastTime\":\"2026-11-16T19:00+08:00\","
                     "\"condition\":{\"text\":\"小雨\"},\"temperature\":{\"value\":14},"
                     "\"precipitation\":{\"probability\":0.6}},"
                     "{\"forecastTime\":\"2026-11-17T00:00+08:00\","
                     "\"condition\":{\"text\":\"多云\"},\"temperature\":{\"value\":11}}"
                     "]}";
    CHECK(qweather_parse_hourly_json(ok, hours, WEATHER_HOURLY_MAX, &n) == ESP_OK);
    CHECK(n == 3);
    CHECK(hours[0].hour == 14 && !hours[0].next_day && hours[0].pop == 0);
    CHECK(hours[1].hour == 19 && hours[1].pop == 60);
    CHECK(hours[2].hour == 0 && hours[2].next_day);
    CHECK(hours[2].pop == -1); /* probability 缺失 -> 未知 */
    CHECK(strcmp(hours[1].condition, "小雨") == 0);

    /* 坏条目截断: 第二条温度缺失, 只保留第一条 */
    const char *mid_bad = "{"
                          "\"hours\":["
                          "{\"forecastTime\":\"2026-11-16T14:00+08:00\","
                          "\"condition\":{\"text\":\"多云\"},\"temperature\":{\"value\":17}},"
                          "{\"forecastTime\":\"2026-11-16T15:00+08:00\","
                          "\"condition\":{\"text\":\"多云\"}},"
                          "{\"forecastTime\":\"2026-11-16T16:00+08:00\","
                          "\"condition\":{\"text\":\"多云\"},\"temperature\":{\"value\":18}}"
                          "]}";
    n = 99;
    CHECK(qweather_parse_hourly_json(mid_bad, hours, WEATHER_HOURLY_MAX, &n) == ESP_OK);
    CHECK(n == 1);

    /* 容量上限与空数组 */
    n = 99;
    CHECK(qweather_parse_hourly_json(ok, hours, 2, &n) == ESP_OK);
    CHECK(n == 2);
    CHECK(qweather_parse_hourly_json("{\"hours\":[]}", hours, WEATHER_HOURLY_MAX, &n) ==
          ESP_ERR_INVALID_RESPONSE);
    CHECK(qweather_parse_hourly_json("{\"hours\":{}}", hours, WEATHER_HOURLY_MAX, &n) ==
          ESP_ERR_INVALID_RESPONSE);
    CHECK(qweather_parse_hourly_json(NULL, hours, WEATHER_HOURLY_MAX, &n) == ESP_ERR_INVALID_ARG);
}

static void test_air_primary(void)
{
    weather_air_t air;
    const char *ok = "{\"indexes\":["
                     "{\"code\":\"cn-mee\",\"aqi\":42,\"category\":\"良\","
                     "\"primaryPollutant\":{\"code\":\"pm2p5\"}}],"
                     "\"pollutants\":["
                     "{\"code\":\"pm10\",\"concentration\":{\"value\":26}},"
                     "{\"code\":\"pm2p5\",\"concentration\":{\"value\":12.4}}]}"
                     "}";
    CHECK(qweather_parse_air_json(ok, &air) == ESP_OK);
    CHECK(strcmp(air.primary_code, "pm2p5") == 0);
    CHECK(air.primary_valid && fabsf(air.primary_conc - 12.4f) < 0.01f);

    /* 没有 primaryPollutant / pollutants: code 空串, basic 字段照常 */
    const char *no_primary = "{\"indexes\":[{\"code\":\"cn-mee\",\"aqi\":50,\"category\":\"良\"}]}";
    CHECK(qweather_parse_air_json(no_primary, &air) == ESP_OK);
    CHECK(air.primary_code[0] == '\0' && !air.primary_valid);
}

static void run_tests(void)
{
    test_current_ok();
    test_current_fail();
    test_current_extras();
    test_daily();
    test_air();
    test_air_primary();
    test_hourly();
}

TEST_MAIN()
