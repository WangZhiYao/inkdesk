/**
 * @file weather_gzip.h
 * @brief gzip 解压 (zlib inflate); 成功时输出 NUL 结尾, 失败清空输出。
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

esp_err_t weather_gzip_decompress(const uint8_t *input, size_t input_size, char *output,
                                  size_t output_capacity, size_t *output_size);
