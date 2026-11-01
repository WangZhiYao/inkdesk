/**
 * @file todo_nvs.c
 * @brief 待办列表的 NVS 存取: 读失败/坏数据回空列表, 写 = 单 blob 原子替换。
 */
#include "todo.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "todo";

#define TODO_NVS_NS  "todo"
#define TODO_NVS_KEY "items"

esp_err_t todo_load(todo_list_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    nvs_handle_t h;
    if (nvs_open(TODO_NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return ESP_OK; /* namespace/key 不存在 = 空列表, 首次使用的正常路径 */
    }

    uint8_t buf[TODO_BLOB_MAX];
    size_t len = sizeof(buf);
    esp_err_t err = nvs_get_blob(h, TODO_NVS_KEY, buf, &len);
    nvs_close(h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "todo read: %s", esp_err_to_name(err));
        return ESP_OK; /* 读不出来不挡刷屏 */
    }

    todo_list_t tmp;
    if (!todo_decode(buf, len, &tmp)) {
        ESP_LOGW(TAG, "todo blob 不可读 (len=%u), 丢弃", (unsigned)len);
        if (nvs_open(TODO_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
            (void)nvs_erase_key(h, TODO_NVS_KEY); /* 擦掉脏数据, 下次保存写干净的 v1 */
            (void)nvs_commit(h);
            nvs_close(h);
        }
        return ESP_OK;
    }
    *out = tmp;
    return ESP_OK;
}

esp_err_t todo_save(const todo_list_t *list)
{
    if (!list || list->count > TODO_ITEMS_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t buf[TODO_BLOB_MAX];
    size_t len = todo_encode(list, buf, sizeof(buf));
    if (len == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(TODO_NVS_NS, NVS_READWRITE, &h), TAG, "nvs open");
    esp_err_t err = nvs_set_blob(h, TODO_NVS_KEY, buf, len);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "todo write: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "saved %u items (%u bytes)", (unsigned)list->count, (unsigned)len);
    return ESP_OK;
}
