/**
 * @file test_calendar.c
 * @brief 农历换算与二十四节气 (太阳黄经) 的主机端测试。
 */
#include <string.h>

#include "calendar.h"
#include "test_util.h"

static void expect_lunar(int y, int m, int d, int ly, int lm, int ld, int leap, const char *text)
{
    lunar_date_t out;
    char buf[32];

    CHECK(lunar_from_solar(y, m, d, &out));
    CHECK(out.year == ly);
    CHECK(out.month == lm);
    CHECK(out.day == ld);
    CHECK(out.leap == (leap != 0));

    lunar_format(&out, buf, sizeof(buf));
    CHECK(strcmp(buf, text) == 0);
}

static void test_lunar_dates(void)
{
    /* 春节 */
    expect_lunar(2024, 2, 10, 2024, 1, 1, 0, "正月初一");
    expect_lunar(2025, 1, 29, 2025, 1, 1, 0, "正月初一");
    expect_lunar(2026, 2, 17, 2026, 1, 1, 0, "正月初一");

    /* 闰月 */
    expect_lunar(2023, 3, 22, 2023, 2, 1, 1, "闰二月初一");
    expect_lunar(2025, 7, 25, 2025, 6, 1, 1, "闰六月初一");

    /* 中秋 */
    expect_lunar(2025, 10, 6, 2025, 8, 15, 0, "八月十五");

    /* 页面样例: 2026.10.31 = 九月廿二, 次日廿三 */
    expect_lunar(2026, 10, 31, 2026, 9, 22, 0, "九月廿二");
    expect_lunar(2026, 11, 1, 2026, 9, 23, 0, "九月廿三");
}

static void test_lunar_format(void)
{
    char buf[32];
    lunar_date_t d = {2026, 9, 10, false};
    lunar_format(&d, buf, sizeof(buf));
    CHECK(strcmp(buf, "九月初十") == 0);

    d.day = 20;
    lunar_format(&d, buf, sizeof(buf));
    CHECK(strcmp(buf, "九月二十") == 0);

    d.day = 30;
    lunar_format(&d, buf, sizeof(buf));
    CHECK(strcmp(buf, "九月三十") == 0);

    d.month = 1;
    d.day = 11;
    lunar_format(&d, buf, sizeof(buf));
    CHECK(strcmp(buf, "正月十一") == 0);

    d.day = 21;
    lunar_format(&d, buf, sizeof(buf));
    CHECK(strcmp(buf, "正月廿一") == 0);

    d.day = 29;
    lunar_format(&d, buf, sizeof(buf));
    CHECK(strcmp(buf, "正月廿九") == 0);
}

static void test_solar_terms(void)
{
    /* 节气当天切换: 2026 芒种 6/5, 霜降 10/23, 立冬 11/7, 冬至 12/22 */
    CHECK(strcmp(solar_term_of_day(2026, 6, 4), "小满") == 0);
    CHECK(strcmp(solar_term_of_day(2026, 6, 5), "芒种") == 0);
    CHECK(strcmp(solar_term_of_day(2026, 10, 22), "寒露") == 0);
    CHECK(strcmp(solar_term_of_day(2026, 10, 23), "霜降") == 0);
    CHECK(strcmp(solar_term_of_day(2026, 10, 31), "霜降") == 0);
    CHECK(strcmp(solar_term_of_day(2026, 11, 7), "立冬") == 0);
    CHECK(strcmp(solar_term_of_day(2026, 12, 21), "大雪") == 0);
    CHECK(strcmp(solar_term_of_day(2026, 12, 22), "冬至") == 0);

    /* 2024 立春 / 2025 清明 */
    CHECK(strcmp(solar_term_of_day(2024, 2, 4), "立春") == 0);
    CHECK(strcmp(solar_term_of_day(2025, 4, 4), "清明") == 0);
}

static void expect_term_idx(int y, int m, int d, const char *text, int idx)
{
    int day = 0;
    const char *t = solar_term_of_day_idx(y, m, d, &day);
    CHECK(t != NULL);
    CHECK(strcmp(t, text) == 0);
    CHECK(day == idx);
}

static void test_solar_term_index(void)
{
    /* 交节当天为第 1 天; 2026 立冬 11/7 ~ 11/21, 小雪 11/22 起 */
    expect_term_idx(2026, 11, 6, "霜降", 15);
    expect_term_idx(2026, 11, 7, "立冬", 1);
    expect_term_idx(2026, 11, 14, "立冬", 8);
    expect_term_idx(2026, 11, 21, "立冬", 15);
    expect_term_idx(2026, 11, 22, "小雪", 1);
    expect_term_idx(2026, 12, 6, "小雪", 15);
    expect_term_idx(2026, 12, 22, "冬至", 1);
    /* 跨年: 2027-01-04 仍是冬至 (2026-12-22 起第 14 天) */
    expect_term_idx(2027, 1, 4, "冬至", 14);
    expect_term_idx(2027, 1, 5, "小寒", 1);
    /* day_index 允许为 NULL */
    CHECK(strcmp(solar_term_of_day_idx(2026, 10, 31, NULL), "霜降") == 0);
}

static void run_tests(void)
{
    test_lunar_dates();
    test_lunar_format();
    test_solar_terms();
    test_solar_term_index();
}

TEST_MAIN()
