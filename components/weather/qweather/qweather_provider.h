/**
 * @file qweather_provider.h
 * @brief 和风 provider 导出与配置校验 (仅注册表引用, 上层走 vtable)。
 */
#pragma once

#include "weather.h"

extern const weather_provider_t qweather_provider;

/* 配置校验: api_key / host / 经纬度格式 */
bool qw_config_valid(const weather_cfg_t *cfg);
