/**
 * @file test_qweather_config.c
 * @brief 和风配置校验 (host / key / 坐标) 测试。
 */
#include <string.h>

#include "qweather_provider.h"
#include "test_util.h"

static weather_cfg_t base_cfg(void)
{
    weather_cfg_t cfg = {0};
    strcpy(cfg.api_host, "devapi.qweather.com");
    strcpy(cfg.api_key, "0123456789abcdef");
    strcpy(cfg.latitude, "30.29");
    strcpy(cfg.longitude, "120.16");
    return cfg;
}

static void test_valid(void)
{
    weather_cfg_t cfg = base_cfg();
    CHECK(qw_config_valid(&cfg));

    /* 边界坐标可用 */
    strcpy(cfg.latitude, "-90");
    strcpy(cfg.longitude, "180");
    CHECK(qw_config_valid(&cfg));
}

static void test_host(void)
{
    weather_cfg_t cfg = base_cfg();

    cfg.api_host[0] = '\0';
    CHECK(!qw_config_valid(&cfg));

    strcpy(cfg.api_host, "https://devapi.qweather.com");
    CHECK(!qw_config_valid(&cfg)); /* 只能填域名, 不能带 scheme */

    strcpy(cfg.api_host, "-bad.com");
    CHECK(!qw_config_valid(&cfg));

    strcpy(cfg.api_host, "bad-.com");
    CHECK(!qw_config_valid(&cfg));

    strcpy(cfg.api_host, "a..b");
    CHECK(!qw_config_valid(&cfg));

    strcpy(cfg.api_host, "a_b.com");
    CHECK(!qw_config_valid(&cfg));
}

static void test_key(void)
{
    weather_cfg_t cfg = base_cfg();

    cfg.api_key[0] = '\0';
    CHECK(!qw_config_valid(&cfg));

    strcpy(cfg.api_key, "key with space");
    CHECK(!qw_config_valid(&cfg));
}

static void test_coordinates(void)
{
    weather_cfg_t cfg = base_cfg();

    strcpy(cfg.latitude, "91");
    CHECK(!qw_config_valid(&cfg));

    strcpy(cfg.latitude, "abc");
    CHECK(!qw_config_valid(&cfg));

    strcpy(cfg.latitude, "30.29x");
    CHECK(!qw_config_valid(&cfg));

    cfg = base_cfg();
    strcpy(cfg.longitude, "-181");
    CHECK(!qw_config_valid(&cfg));

    cfg = base_cfg();
    strcpy(cfg.longitude, "1e3"); /* 1000 超界 */
    CHECK(!qw_config_valid(&cfg));
}

static void run_tests(void)
{
    test_valid();
    test_host();
    test_key();
    test_coordinates();
}

TEST_MAIN()
