#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "calendar.h"

/* 1900..2099 农历年表:
 *   bits[15:4] = 1..12 月是否 30 天; bits[3:0] = 闰月 (0=无); bit16 = 闰月是否 30 天 */
static const uint32_t k_year_info[200] = {
    0x04bd8, 0x04ae0, 0x0a570, 0x054d5, 0x0d260, /* 1900 */
    0x0d950, 0x16554, 0x056a0, 0x09ad0, 0x055d2, /* 1905 */
    0x04ae0, 0x0a5b6, 0x0a4d0, 0x0d250, 0x1d255, /* 1910 */
    0x0b540, 0x0d6a0, 0x0ada2, 0x095b0, 0x14977, /* 1915 */
    0x04970, 0x0a4b0, 0x0b4b5, 0x06a50, 0x06d40, /* 1920 */
    0x1ab54, 0x02b60, 0x09570, 0x052f2, 0x04970, /* 1925 */
    0x06566, 0x0d4a0, 0x0ea50, 0x06e95, 0x05ad0, /* 1930 */
    0x02b60, 0x186e3, 0x092e0, 0x1c8d7, 0x0c950, /* 1935 */
    0x0d4a0, 0x1d8a6, 0x0b550, 0x056a0, 0x1a5b4, /* 1940 */
    0x025d0, 0x092d0, 0x0d2b2, 0x0a950, 0x0b557, /* 1945 */
    0x06ca0, 0x0b550, 0x15355, 0x04da0, 0x0a5d0, /* 1950 */
    0x14573, 0x052b0, 0x0a9a8, 0x0e950, 0x06aa0, /* 1955 */
    0x0aea6, 0x0ab50, 0x04b60, 0x0aae4, 0x0a570, /* 1960 */
    0x05260, 0x0f263, 0x0d950, 0x05b57, 0x056a0, /* 1965 */
    0x096d0, 0x04dd5, 0x04ad0, 0x0a4d0, 0x0d4d4, /* 1970 */
    0x0d250, 0x0d558, 0x0b540, 0x0b5a0, 0x195a6, /* 1975 */
    0x095b0, 0x049b0, 0x0a974, 0x0a4b0, 0x0b27a, /* 1980 */
    0x06a50, 0x06d40, 0x0af46, 0x0ab60, 0x09570, /* 1985 */
    0x04af5, 0x04970, 0x064b0, 0x074a3, 0x0ea50, /* 1990 */
    0x06b58, 0x05ac0, 0x0ab60, 0x096d5, 0x092e0, /* 1995 */
    0x0c960, 0x0d954, 0x0d4a0, 0x0da50, 0x07552, /* 2000 */
    0x056a0, 0x0abb7, 0x025d0, 0x092d0, 0x0cab5, /* 2005 */
    0x0a950, 0x0b4a0, 0x0baa4, 0x0ad50, 0x055d9, /* 2010 */
    0x04ba0, 0x0a5b0, 0x15176, 0x052b0, 0x0a930, /* 2015 */
    0x07954, 0x06aa0, 0x0ad50, 0x05b52, 0x04b60, /* 2020 */
    0x0a6e6, 0x0a4e0, 0x0d260, 0x0ea65, 0x0d530, /* 2025 */
    0x05aa0, 0x076a3, 0x096d0, 0x04afb, 0x04ad0, /* 2030 */
    0x0a4d0, 0x1d0b6, 0x0d250, 0x0d520, 0x0dd45, /* 2035 */
    0x0b5a0, 0x056d0, 0x055b2, 0x049b0, 0x0a577, /* 2040 */
    0x0a4b0, 0x0aa50, 0x1b255, 0x06d20, 0x0ada0, /* 2045 */
    0x14b63, 0x09370, 0x049f8, 0x04970, 0x064b0, /* 2050 */
    0x168a6, 0x0ea50, 0x06aa0, 0x1a6c4, 0x0aae0, /* 2055 */
    0x092e0, 0x0d2e3, 0x0c960, 0x0d557, 0x0d4a0, /* 2060 */
    0x0da50, 0x05d55, 0x056a0, 0x0a6d0, 0x055d4, /* 2065 */
    0x052d0, 0x0a9b8, 0x0a950, 0x0b4a0, 0x0b6a6, /* 2070 */
    0x0ad50, 0x055a0, 0x0aba4, 0x0a5b0, 0x052b0, /* 2075 */
    0x0b273, 0x06930, 0x07337, 0x06aa0, 0x0ad50, /* 2080 */
    0x14b55, 0x04b60, 0x0a570, 0x054e4, 0x0d160, /* 2085 */
    0x0e968, 0x0d520, 0x0daa0, 0x16aa6, 0x056d0, /* 2090 */
    0x04ae0, 0x0a9d4, 0x0a2d0, 0x0d150, 0x0f252, /* 2095 */
};

#define LUNAR_EPOCH_YEAR 1900
#define LUNAR_YEARS      200

/* 公历日 -> 距 1970-01-01 的天数 (Howard Hinnant civil_from_days 的逆) */
static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

/* days_from_civil 的逆: 距 1970-01-01 的天数 -> 公历日 */
static void civil_from_days(int64_t z, int *y, int *m, int *d)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yy = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned dd = doy - (153 * mp + 2) / 5 + 1;
    unsigned mm = mp + (mp < 10 ? 3 : -9);
    *y = (int)(yy + (mm <= 2));
    *m = (int)mm;
    *d = (int)dd;
}

static int lunar_month_days(uint32_t info, int month)
{
    return 29 + (int)((info >> (16 - month)) & 1u);
}

static int lunar_leap_days(uint32_t info)
{
    return 29 + (int)((info >> 16) & 1u);
}

static int lunar_year_days(uint32_t info)
{
    int days = 0;
    for (int m = 1; m <= 12; m++) {
        days += lunar_month_days(info, m);
    }
    if ((info & 0xFu) != 0) {
        days += lunar_leap_days(info);
    }
    return days;
}

bool lunar_from_solar(int year, int month, int day, lunar_date_t *out)
{
    if (!out || year < 1900 || year > 2099 || month < 1 || month > 12 || day < 1 || day > 31) {
        return false;
    }

    int64_t offset = days_from_civil(year, month, day) - days_from_civil(1900, 1, 31);
    if (offset < 0) {
        return false;
    }

    int idx = 0;
    while (idx < LUNAR_YEARS) {
        int yd = lunar_year_days(k_year_info[idx]);
        if (offset < yd) {
            break;
        }
        offset -= yd;
        idx++;
    }
    if (idx >= LUNAR_YEARS) {
        return false;
    }

    uint32_t info = k_year_info[idx];
    int leap = (int)(info & 0xFu);

    for (int m = 1; m <= 12; m++) {
        int days = lunar_month_days(info, m);
        if (offset < days) {
            out->year = LUNAR_EPOCH_YEAR + idx;
            out->month = m;
            out->day = (int)offset + 1;
            out->leap = false;
            return true;
        }
        offset -= days;

        if (leap == m) {
            days = lunar_leap_days(info);
            if (offset < days) {
                out->year = LUNAR_EPOCH_YEAR + idx;
                out->month = m;
                out->day = (int)offset + 1;
                out->leap = true;
                return true;
            }
            offset -= days;
        }
    }
    return false;
}

static const char *const k_month_names[12] = {"正月", "二月", "三月", "四月", "五月", "六月",
                                              "七月", "八月", "九月", "十月", "冬月", "腊月"};
static const char *const k_day_digits[9] = {"一", "二", "三", "四", "五", "六", "七", "八", "九"};

void lunar_format(const lunar_date_t *date, char *buf, size_t cap)
{
    if (!buf || cap == 0) {
        return;
    }
    if (!date || date->month < 1 || date->month > 12 || date->day < 1 || date->day > 30) {
        buf[0] = '\0';
        return;
    }

    char day[16];
    int d = date->day;
    if (d == 10) {
        snprintf(day, sizeof(day), "初十");
    } else if (d == 20) {
        snprintf(day, sizeof(day), "二十");
    } else if (d == 30) {
        snprintf(day, sizeof(day), "三十");
    } else if (d < 10) {
        snprintf(day, sizeof(day), "初%s", k_day_digits[d - 1]);
    } else if (d < 20) {
        snprintf(day, sizeof(day), "十%s", k_day_digits[d - 11]);
    } else {
        snprintf(day, sizeof(day), "廿%s", k_day_digits[d - 21]);
    }

    snprintf(buf, cap, "%s%s%s", date->leap ? "闰" : "", k_month_names[date->month - 1], day);
}

/* ---------------- 二十四节气 ---------------- */

/* 黄经 0° 起: 春分, 清明, 谷雨, ... 惊蛰 */
static const char *const k_term_names[24] = {
    "春分", "清明", "谷雨", "立夏", "小满", "芒种", "夏至", "小暑",
    "大暑", "立秋", "处暑", "白露", "秋分", "寒露", "霜降", "立冬",
    "小雪", "大雪", "冬至", "小寒", "大寒", "立春", "雨水", "惊蛰",
};

static double julian_day(int y, int m, int d)
{
    if (m <= 2) {
        y -= 1;
        m += 12;
    }
    int a = y / 100;
    int b = 2 - a + a / 4;
    return floor(365.25 * (double)(y + 4716)) + floor(30.6001 * (double)(m + 1)) + (double)d +
           (double)b - 1524.5;
}

/* 太阳视黄经 (度), Meeus 低精度公式, 误差 ~0.01° (约 15 分钟) */
static double solar_longitude(double jd)
{
    double t = (jd - 2451545.0) / 36525.0;
    double l0 = 280.46646 + 36000.76983 * t + 0.0003032 * t * t;
    double m = (357.52911 + 35999.05029 * t - 0.0001537 * t * t) * 3.14159265358979323846 / 180.0;
    double c = (1.914602 - 0.004817 * t - 0.000014 * t * t) * sin(m) +
               (0.019993 - 0.000101 * t) * sin(2.0 * m) + 0.000289 * sin(3.0 * m);
    double omega = (125.04 - 1934.136 * t) * 3.14159265358979323846 / 180.0;
    double lambda = l0 + c - 0.00569 - 0.00478 * sin(omega);
    lambda = fmod(lambda, 360.0);
    return lambda < 0.0 ? lambda + 360.0 : lambda;
}

const char *solar_term_of_day(int year, int month, int day)
{
    /* 北京时间 (UTC+8) 当天结束时刻的太阳黄经 */
    double jd = julian_day(year, month, day) - 8.0 / 24.0 + 1.0;
    double lambda = solar_longitude(jd);
    int idx = (int)floor(lambda / 15.0) % 24;
    if (idx < 0) {
        idx += 24;
    }
    return k_term_names[idx];
}

const char *solar_term_of_day_idx(int year, int month, int day, int *day_index)
{
    const char *term = solar_term_of_day(year, month, day);
    if (!term) {
        return NULL;
    }
    /* 节气名变化那天为第 1 天; 节气统辖 14~16 天, 32 为安全上限 */
    int n = 1;
    while (n < 32) {
        int py, pm, pd;
        civil_from_days(days_from_civil(year, month, day) - n, &py, &pm, &pd);
        if (strcmp(solar_term_of_day(py, pm, pd), term) != 0) {
            break;
        }
        n++;
    }
    if (day_index) {
        *day_index = n;
    }
    return term;
}
