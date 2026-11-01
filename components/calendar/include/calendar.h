/**
 * @file calendar.h
 * @brief 农历与二十四节气 (纯逻辑, 不依赖 ESP-IDF, 可在主机端单测)。
 *
 * 农历: 1900-2099 年查表换算 (与常见中文日历库同一张年表)。
 * 节气: 用太阳视黄经判定 —— 黄经每 15° 一个节气, 以北京时间当天结束时刻
 *       所处的区间为准, 因此节气当天即显示新节气; 一个节气统辖约 15 天,
 *       "第几天" 从交节当天 (第 1 天) 起算。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int year;   /* 农历年 */
    int month;  /* 1..12 */
    int day;    /* 1..30 */
    bool leap;  /* 闰月 */
} lunar_date_t;

/** 公历 -> 农历; 超出 1900..2099 返回 false */
bool lunar_from_solar(int year, int month, int day, lunar_date_t *out);

/** 格式化为 "九月廿二" / "闰二月初一"; 缓冲区不足时截断 */
void lunar_format(const lunar_date_t *date, char *buf, size_t cap);

/** 当天所处的节气名 (如 "霜降"), 参数为公历日期; 失败返回 NULL */
const char *solar_term_of_day(int year, int month, int day);

/** 同 solar_term_of_day, 并把该节气的第几天 (交节当天为 1) 写入 *day_index;
 *  day_index 可为 NULL。失败返回 NULL。 */
const char *solar_term_of_day_idx(int year, int month, int day, int *day_index);

#ifdef __cplusplus
}
#endif
