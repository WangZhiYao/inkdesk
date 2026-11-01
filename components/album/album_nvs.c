/**
 * @file album_nvs.c
 * @brief 相册切换间隔的 NVS 存取 (命名空间 "album", 与 wx/sys/todo 同风格)。
 */
#include "album.h"

#include "esp_check.h"
#include "nvs.h"

#define ALBUM_NVS_NS      "album"
#define ALBUM_NVS_REFRESH "interval_min"
#define ALBUM_NVS_PLAY    "play_src"

#define ALBUM_MIN_MIN 1
#define ALBUM_MIN_MAX 1440

int album_interval_min(int fallback_min)
{
    if (fallback_min < ALBUM_MIN_MIN || fallback_min > ALBUM_MIN_MAX) {
        fallback_min = 10;
    }
    nvs_handle_t h;
    uint16_t v = 0;
    if (nvs_open(ALBUM_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        esp_err_t err = nvs_get_u16(h, ALBUM_NVS_REFRESH, &v);
        nvs_close(h);
        if (err == ESP_OK && v >= ALBUM_MIN_MIN && v <= ALBUM_MIN_MAX) {
            return v;
        }
    }
    return fallback_min;
}

esp_err_t album_save_interval_min(int min)
{
    if (min < ALBUM_MIN_MIN || min > ALBUM_MIN_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(ALBUM_NVS_NS, NVS_READWRITE, &h), "album", "nvs open");
    esp_err_t err = nvs_set_u16(h, ALBUM_NVS_REFRESH, (uint16_t)min);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

album_play_t album_play_source(void)
{
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open(ALBUM_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        esp_err_t err = nvs_get_u8(h, ALBUM_NVS_PLAY, &v);
        nvs_close(h);
        if (err == ESP_OK && v <= (uint8_t)ALBUM_PLAY_INT) {
            return (album_play_t)v;
        }
    }
    return ALBUM_PLAY_AUTO;
}

esp_err_t album_save_play_source(album_play_t src)
{
    if ((int)src < (int)ALBUM_PLAY_AUTO || (int)src > (int)ALBUM_PLAY_INT) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(ALBUM_NVS_NS, NVS_READWRITE, &h), "album", "nvs open");
    esp_err_t err = nvs_set_u8(h, ALBUM_NVS_PLAY, (uint8_t)src);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}
