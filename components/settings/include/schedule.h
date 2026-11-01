/**
 * @file schedule.h
 * @brief 刷新计划的纯逻辑 (不依赖 NVS/HTTP, 主机端可测).
 *
 * 三种模式:
 *  - 全天定时: 昼夜按刷新间隔唤醒 (与旧"夜间免刷"关闭时一致)
 *  - 活跃时段: 只在配置的窗口内按间隔刷新, 窗口外睡到下一个窗口开始
 *  - 仅手动:   不定时唤醒, 按键才刷新
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SCHED_MODE_ALWAYS = 0,  /* 全天定时 */
    SCHED_MODE_WINDOWS = 1, /* 活跃时段 */
    SCHED_MODE_MANUAL = 2,  /* 仅手动 */
} sched_mode_t;

/** 每组 (工作日 / 周末) 最多几段; 配置页可增删, 上限只是数组与 NVS 键编号的边界。 */
#define SCHED_WINDOWS_MAX 8

typedef struct {
    bool set;      /* false = 该槽位未配置 */
    int start_min; /* 当天 0 点起的分钟数 0..1439 */
    int end_min;   /* 0..1439, 与 start_min 不同; 小于开始 = 跨午夜 */
} sched_window_t;

typedef struct {
    sched_mode_t mode;
    sched_window_t weekday[SCHED_WINDOWS_MAX]; /* 周一..周五共用 */
    sched_window_t weekend[SCHED_WINDOWS_MAX]; /* 周六/周日共用 */
} sched_t;

/** 返回下一次定时唤醒距现在的秒数。
 *
 *  - 全天定时: 返回 refresh_min*60
 *  - 仅手动:   返回 -1 (不定时唤醒)
 *  - 活跃时段:
 *      当前在窗口内且按间隔的下一次刷新仍落在某窗口内 -> 返回 refresh_min*60;
 *      否则睡到下一个窗口开始的秒数 (可能跨午夜/跨到下周, 周中->周末按组切换)。
 *      两组窗口全部无效/为空时返回 -1 (等同仅手动)。
 *      间隔大于窗口长度时, 每个窗口至少在开始时刻刷一次。
 *  模式为未知脏值时按全天定时处理; 越界的窗口槽位被忽略。
 *
 *  @param now_sec     本地时间当天 0 点起的秒数 (0..86399, 越界按取模归一)
 *  @param wday        星期几, 与 struct tm.tm_wday 同源: 0=周日 .. 6=周六
 *  @param refresh_min 自动刷新间隔 (分钟, <=0 按 1 处理)
 */
int sched_next_wake_s(int now_sec, int wday, int refresh_min, const sched_t *s);

#ifdef __cplusplus
}
#endif
