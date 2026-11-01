#include "qweather_provider.h"

#include <stdio.h>
#include <string.h>
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "qweather_parse.h"
#include "weather_gzip.h"

static const char *TAG = "qweather";

/* 解析失败时打响应体片段: 服务端错误码 (401/404 等) 在 body 里, 否则只能瞎猜 */
#define QW_LOG_BODY(json) ESP_LOGW(TAG, "body: %.160s", (json) ? (json) : "(null)")

#define QW_COMPRESSED_MAX     (16u * 1024u)
#define QW_JSON_MAX           (32u * 1024u)
#define QW_CONNECT_TIMEOUT_MS 10000
#define QW_READ_TIMEOUT_MS    15000

typedef struct {
    uint8_t *data;
    size_t size;
} response_buffer_t;

/* 收包缓冲放 static: 单实例串行使用, 省 2KB 任务栈给 TLS 握手 */
static uint8_t s_chunk[2048];

/* 响应体解码: gzip 魔数 1f 8b 才解压; 服务器不理 Accept-Encoding 回明文时按原文处理 */
static esp_err_t decode_body(const uint8_t *data, size_t size, char **json_out)
{
    if (size >= 2 && data[0] == 0x1f && data[1] == 0x8b) {
        char *json = malloc(QW_JSON_MAX + 1);
        if (!json) return ESP_ERR_NO_MEM;
        size_t json_size = 0;
        esp_err_t err = weather_gzip_decompress(data, size, json, QW_JSON_MAX + 1, &json_size);
        if (err != ESP_OK) {
            free(json);
            return err;
        }
        *json_out = json;
        return ESP_OK;
    }
    if (size > QW_JSON_MAX) return ESP_ERR_INVALID_SIZE;
    char *json = malloc(size + 1);
    if (!json) return ESP_ERR_NO_MEM;
    memcpy(json, data, size);
    json[size] = '\0';
    *json_out = json;
    return ESP_OK;
}

static esp_err_t fetch_json(const weather_cfg_t *config, const char *path, char **json_out)
{
    if (!qw_config_valid(config) || !path || !json_out) return ESP_ERR_INVALID_ARG;
    *json_out = NULL;

    char url[320];
    int n = snprintf(url, sizeof(url), "https://%s%s", config->api_host, path);
    if (n < 0 || (size_t)n >= sizeof(url)) return ESP_ERR_INVALID_SIZE;

    response_buffer_t response = {.data = malloc(QW_COMPRESSED_MAX)};
    if (!response.data) return ESP_ERR_NO_MEM;
    esp_http_client_config_t http_config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = QW_CONNECT_TIMEOUT_MS,
        .disable_auto_redirect = true,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 2048,
    };
    esp_http_client_handle_t client = esp_http_client_init(&http_config);
    if (!client) {
        free(response.data);
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = esp_http_client_set_header(client, "X-QW-Api-Key", config->api_key);
    if (err == ESP_OK) err = esp_http_client_set_header(client, "Accept-Encoding", "gzip");
    if (err == ESP_OK) err = esp_http_client_open(client, 0);
    if (err == ESP_OK) err = esp_http_client_set_timeout_ms(client, QW_READ_TIMEOUT_MS);
    int status = 0;
    if (err == ESP_OK) {
        int64_t content_length = esp_http_client_fetch_headers(client);
        status = esp_http_client_get_status_code(client);
        if (content_length > QW_COMPRESSED_MAX) err = ESP_ERR_INVALID_SIZE;
    }
    /* 先读完 body 再判状态码: 错误响应带 code/message, 不读就只能瞎猜 */
    while (err == ESP_OK) {
        int read = esp_http_client_read(client, (char *)s_chunk, sizeof(s_chunk));
        if (read < 0) {
            err = ESP_FAIL;
            break;
        }
        if (read == 0) break;
        if ((size_t)read > QW_COMPRESSED_MAX - response.size) {
            err = ESP_ERR_INVALID_SIZE;
            break;
        }
        memcpy(response.data + response.size, s_chunk, (size_t)read);
        response.size += (size_t)read;
    }
    esp_http_client_cleanup(client);
    if (err != ESP_OK) {
        free(response.data);
        return err;
    }
    if (status < 200 || status >= 300) {
        char *json = NULL;
        if (decode_body(response.data, response.size, &json) == ESP_OK) {
            QW_LOG_BODY(json);
            free(json);
        }
        free(response.data);
        return ESP_FAIL;
    }

    char *json = NULL;
    err = decode_body(response.data, response.size, &json);
    free(response.data);
    if (err != ESP_OK) {
        return err;
    }
    *json_out = json;
    return ESP_OK;
}

/* 拉 JSON 并交给解析回调; 解析失败时打一段 body 便于定位 */
static esp_err_t fetch_parse(const weather_cfg_t *config, const char *path,
                             esp_err_t (*parse)(const char *json, void *ctx), void *ctx)
{
    char *json = NULL;
    esp_err_t err = fetch_json(config, path, &json);
    if (err == ESP_OK) {
        err = parse(json, ctx);
        if (err != ESP_OK) QW_LOG_BODY(json);
    }
    free(json);
    return err;
}

static esp_err_t parse_current(const char *json, void *ctx)
{
    return qweather_parse_current_json(json, ctx);
}

static esp_err_t parse_air(const char *json, void *ctx)
{
    return qweather_parse_air_json(json, ctx);
}

typedef struct {
    weather_day_t *days;
    size_t capacity;
    size_t *count;
} daily_ctx_t;

static esp_err_t parse_daily(const char *json, void *ctx)
{
    daily_ctx_t *d = ctx;
    return qweather_parse_daily_json(json, d->days, d->capacity, d->count);
}

static esp_err_t fetch_current(const weather_cfg_t *config, weather_current_t *out)
{
    if (!out || !qw_config_valid(config)) return ESP_ERR_INVALID_ARG;
    char path[192];
    int n = snprintf(path, sizeof(path), "/weather/v1/current/%s/%s?lang=zh-hans", config->latitude,
                     config->longitude);
    if (n < 0 || (size_t)n >= sizeof(path)) return ESP_ERR_INVALID_SIZE;
    return fetch_parse(config, path, parse_current, out);
}

static esp_err_t fetch_daily(const weather_cfg_t *config, weather_day_t *out, size_t capacity,
                             size_t *count)
{
    if (!out || !count || !qw_config_valid(config)) return ESP_ERR_INVALID_ARG;
    char path[192];
    int n =
        snprintf(path, sizeof(path), "/weather/v1/daily/%s/%s?days=3&localTime=true&lang=zh-hans",
                 config->latitude, config->longitude);
    if (n < 0 || (size_t)n >= sizeof(path)) return ESP_ERR_INVALID_SIZE;
    daily_ctx_t ctx = {.days = out, .capacity = capacity, .count = count};
    return fetch_parse(config, path, parse_daily, &ctx);
}

static esp_err_t fetch_air(const weather_cfg_t *config, weather_air_t *out)
{
    if (!out || !qw_config_valid(config)) return ESP_ERR_INVALID_ARG;
    char path[192];
    int n = snprintf(path, sizeof(path), "/airquality/v1/current/%s/%s?lang=zh-hans",
                     config->latitude, config->longitude);
    if (n < 0 || (size_t)n >= sizeof(path)) return ESP_ERR_INVALID_SIZE;
    return fetch_parse(config, path, parse_air, out);
}

typedef struct {
    weather_hourly_t *hours;
    size_t capacity;
    size_t *count;
} hourly_ctx_t;

static esp_err_t parse_hourly(const char *json, void *ctx)
{
    hourly_ctx_t *h = ctx;
    return qweather_parse_hourly_json(json, h->hours, h->capacity, h->count);
}

static esp_err_t fetch_hourly(const weather_cfg_t *config, weather_hourly_t *out, size_t capacity,
                              size_t *count)
{
    if (!out || !count || !qw_config_valid(config)) return ESP_ERR_INVALID_ARG;
    char path[192];
    int n =
        snprintf(path, sizeof(path), "/weather/v1/hourly/%s/%s?hours=24&localTime=true&lang=zh-hans",
                 config->latitude, config->longitude);
    if (n < 0 || (size_t)n >= sizeof(path)) return ESP_ERR_INVALID_SIZE;
    hourly_ctx_t ctx = {.hours = out, .capacity = capacity, .count = count};
    return fetch_parse(config, path, parse_hourly, &ctx);
}

const weather_provider_t qweather_provider = {
    .name = "qweather",
    .label = "和风气象 QWeather",
    .validate = qw_config_valid,
    .fetch_current = fetch_current,
    .fetch_daily = fetch_daily,
    .fetch_air = fetch_air,
    .fetch_hourly = fetch_hourly,
};
