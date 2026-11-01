/**
 * @file esp_err.h
 * @brief 主机测试用的极简 esp_err.h: 类型 + 主机侧被测代码用到的错误码。
 *        数值与 ESP-IDF 保持一致, 便于与固件侧行为对照。
 */
#pragma once

typedef int esp_err_t;

#define ESP_OK 0
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_FAIL 0xffffffff
#define ESP_ERR_INVALID_RESPONSE 0x109
