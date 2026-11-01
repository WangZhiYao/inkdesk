/**
 * @file provider.c
 * @brief provider 注册表。新增数据源 = 一个实现文件 + 这里一行。
 */
#include "weather.h"

#include "qweather_provider.h"

extern const weather_provider_t qweather_provider;

static const weather_provider_t *const k_providers[] = {
    [WEATHER_PROVIDER_QWEATHER] = &qweather_provider,
};

#define PROVIDER_COUNT (sizeof(k_providers) / sizeof(k_providers[0]))

const weather_provider_t *weather_provider_get(int id)
{
    if (id < 0 || (size_t)id >= PROVIDER_COUNT) {
        return NULL;
    }
    return k_providers[id];
}

size_t weather_provider_count(void)
{
    return PROVIDER_COUNT;
}
