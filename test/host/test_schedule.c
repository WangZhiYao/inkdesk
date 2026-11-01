/* 刷新计划纯逻辑单测: 三种模式 / 窗口内外 / 跨午夜 / 工作日-周末切换 /
 * 跨多天睡到下个窗口 / 脏值兜底。与固件共用 components/settings/schedule.c。 */
#include <assert.h>
#include <stdio.h>

#include "schedule.h"

#define SEC(h, m) ((h) * 3600 + (m) * 60)
#define WIN(s, e) \
    { true, (s), (e) }

static sched_t sched_of(sched_mode_t mode, const sched_window_t *wd, int wd_n,
                        const sched_window_t *we, int we_n)
{
    sched_t s = {0};
    s.mode = mode;
    for (int i = 0; i < wd_n && i < SCHED_WINDOWS_MAX; i++) {
        s.weekday[i] = wd[i];
    }
    for (int i = 0; i < we_n && i < SCHED_WINDOWS_MAX; i++) {
        s.weekend[i] = we[i];
    }
    return s;
}

static void test_always_and_manual(void)
{
    const sched_window_t none[1] = {{0}};
    sched_t s = sched_of(SCHED_MODE_ALWAYS, none, 0, none, 0);
    assert(sched_next_wake_s(SEC(12, 0), 3, 10, &s) == 600);
    assert(sched_next_wake_s(SEC(23, 59), 0, 1440, &s) == 86400);

    s.mode = SCHED_MODE_MANUAL;
    /* 仅手动: 有没有窗口都不定时唤醒 */
    assert(sched_next_wake_s(SEC(12, 0), 3, 10, &s) == -1);
    const sched_window_t wd[1] = {WIN(420, 540)};
    s = sched_of(SCHED_MODE_MANUAL, wd, 1, none, 0);
    assert(sched_next_wake_s(SEC(8, 0), 3, 10, &s) == -1);

    /* 模式脏值按全天定时兜底 */
    s = sched_of((sched_mode_t)99, none, 0, none, 0);
    assert(sched_next_wake_s(SEC(8, 0), 3, 30, &s) == 1800);
    assert(sched_next_wake_s(SEC(8, 0), 3, 30, NULL) == 1800);
}

static void test_windows_basic(void)
{
    /* 工作日: 早 07:00-09:00 + 晚 18:00-23:00; 周末: 09:00-22:00 */
    const sched_window_t wd[2] = {WIN(7 * 60, 9 * 60), WIN(18 * 60, 23 * 60)};
    const sched_window_t we[1] = {WIN(9 * 60, 22 * 60)};
    sched_t s = sched_of(SCHED_MODE_WINDOWS, wd, 2, we, 1);

    const int wd_day = 3; /* 周四 */
    assert(sched_next_wake_s(SEC(7, 30), wd_day, 10, &s) == 600);      /* 窗口内, 下次也在 */
    assert(sched_next_wake_s(SEC(8, 55), wd_day, 10, &s) == 32700);    /* 09:05 出窗 -> 睡到 18:00 */
    assert(sched_next_wake_s(SEC(12, 0), wd_day, 10, &s) == 21600);    /* 午间在外 -> 18:00 */
    assert(sched_next_wake_s(SEC(22, 55), wd_day, 10, &s) == 29100);   /* 23:05 出窗 -> 明早 07:00 */
    assert(sched_next_wake_s(SEC(23, 30), wd_day, 10, &s) == 27000);   /* 夜里 -> 明早 07:00 */
    assert(sched_next_wake_s(SEC(9, 0), wd_day, 10, &s) == 32400);     /* 窗口尾边界即出窗 -> 18:00 */

    const int sat = 6;
    assert(sched_next_wake_s(SEC(8, 0), sat, 10, &s) == 3600);   /* 周六用周末组, 09:00 开始 */
    assert(sched_next_wake_s(SEC(21, 55), sat, 10, &s) == 39900); /* 22:05 出窗 -> 周日 09:00 */
    const int sun = 0;
    assert(sched_next_wake_s(SEC(21, 55), sun, 10, &s) == 32700); /* 周日夜 -> 周一 07:00 (换组) */
}

static void test_windows_two_slots_and_far_cand(void)
{
    const sched_window_t none[1] = {{0}};
    /* 候选落进同日第二个窗口: 按间隔刷, 不睡到晚上 */
    const sched_window_t wd2[2] = {WIN(7 * 60, 7 * 60 + 10), WIN(8 * 60, 9 * 60)};
    sched_t s = sched_of(SCHED_MODE_WINDOWS, wd2, 2, none, 0);
    assert(sched_next_wake_s(SEC(7, 5), 2, 60, &s) == 3600); /* 07:05 +60m = 08:05 在窗口二 */

    /* 间隔长于窗口: 每个窗口开始时刷一次, 之后直接睡到下个窗口 */
    const sched_window_t wd1[1] = {WIN(7 * 60, 8 * 60)};
    s = sched_of(SCHED_MODE_WINDOWS, wd1, 1, none, 0);
    assert(sched_next_wake_s(SEC(7, 0), 2, 120, &s) == 86400);  /* 09:00 出窗 -> 明天 07:00 */
    assert(sched_next_wake_s(SEC(7, 30), 2, 120, &s) == 84600); /* 09:30 出窗 -> 明天 07:00 */

    /* 槽位脏值 (start==end / 越界) 被忽略: 只剩无效窗口 = 不定时唤醒 */
    const sched_window_t bad[2] = {WIN(420, 420), WIN(2000, 3000)};
    s = sched_of(SCHED_MODE_WINDOWS, bad, 2, none, 0);
    assert(sched_next_wake_s(SEC(8, 0), 2, 10, &s) == -1);

    /* 两组全空 = 等同仅手动 */
    s = sched_of(SCHED_MODE_WINDOWS, none, 0, none, 0);
    assert(sched_next_wake_s(SEC(8, 0), 2, 10, &s) == -1);
}

static void test_windows_many_slots(void)
{
    const sched_window_t none[1] = {{0}};
    /* 一天 4 段: 06-07 / 09-10 / 12-13 / 20-22 (周四) */
    const sched_window_t wd[4] = {WIN(6 * 60, 7 * 60), WIN(9 * 60, 10 * 60), WIN(12 * 60, 13 * 60),
                                  WIN(20 * 60, 22 * 60)};
    sched_t s = sched_of(SCHED_MODE_WINDOWS, wd, 4, none, 0);

    assert(sched_next_wake_s(SEC(6, 30), 4, 10, &s) == 600);     /* 段内, 下次也在 */
    assert(sched_next_wake_s(SEC(6, 55), 4, 10, &s) == 7500);    /* 07:05 出段 -> 09:00 */
    assert(sched_next_wake_s(SEC(10, 30), 4, 10, &s) == 5400);   /* -> 12:00 */
    assert(sched_next_wake_s(SEC(13, 30), 4, 10, &s) == 23400);  /* -> 20:00 */
    assert(sched_next_wake_s(SEC(22, 30), 4, 10, &s) == 27000);  /* 跨天 -> 次日 06:00 */

    /* 空洞: 只配第 1、3 槽 (第 2 槽未配置), 计算按有效槽位走 */
    sched_t gap = {0};
    gap.mode = SCHED_MODE_WINDOWS;
    gap.weekday[0] = (sched_window_t)WIN(7 * 60, 8 * 60);
    gap.weekday[2] = (sched_window_t)WIN(18 * 60, 19 * 60);
    assert(sched_next_wake_s(SEC(8, 30), 3, 10, &gap) == 34200);  /* -> 18:00 */
    assert(sched_next_wake_s(SEC(19, 30), 3, 10, &gap) == 41400); /* -> 次日 07:00 */

    /* 满 8 段 (上限): 每段 30 分钟, 从 00:00 起每 2 小时一段 */
    sched_t full = {0};
    full.mode = SCHED_MODE_WINDOWS;
    for (int i = 0; i < SCHED_WINDOWS_MAX; i++) {
        full.weekday[i] = (sched_window_t)WIN(i * 120, i * 120 + 30);
    }
    assert(sched_next_wake_s(SEC(14, 10), 2, 10, &full) == 600);   /* 最后一段内 */
    assert(sched_next_wake_s(SEC(14, 35), 2, 10, &full) == 33900); /* 跨天 -> 次日 00:00 */
}

static void test_windows_cross_midnight(void)
{
    const sched_window_t none[1] = {{0}};
    /* 工作日 22:00-01:00 (跨午夜), 周末无窗口 */
    const sched_window_t wd[1] = {WIN(22 * 60, 1 * 60)};
    sched_t s = sched_of(SCHED_MODE_WINDOWS, wd, 1, none, 0);

    const int thu = 4;
    assert(sched_next_wake_s(SEC(23, 30), thu, 10, &s) == 600); /* 窗口内 */
    assert(sched_next_wake_s(SEC(23, 55), thu, 10, &s) == 600); /* 00:05 仍在 (到 01:00) */
    assert(sched_next_wake_s(SEC(0, 30), thu, 10, &s) == 600);  /* 昨天的尾巴仍在 */
    assert(sched_next_wake_s(SEC(0, 55), thu, 10, &s) == 75900); /* 01:05 出窗 -> 当天 22:00 */
    assert(sched_next_wake_s(SEC(12, 0), thu, 10, &s) == 36000); /* 白天 -> 当天 22:00 */

    /* 周六夜里在窗外: 下一个窗口是周一 22:00 (周末组为空) */
    const int sat = 6;
    assert(sched_next_wake_s(SEC(23, 30), sat, 10, &s) == 167400);
}

static void test_windows_weekend_only(void)
{
    const sched_window_t none[1] = {{0}};
    const sched_window_t we[1] = {WIN(9 * 60, 22 * 60)};
    sched_t s = sched_of(SCHED_MODE_WINDOWS, none, 0, we, 1);

    /* 周三中午 -> 直接睡到周六 09:00 (69 小时) */
    assert(sched_next_wake_s(SEC(12, 0), 3, 10, &s) == 248400);
    /* 周日 21:55, 下次 22:05 出窗 -> 下周六 09:00 (131 小时 5 分) */
    assert(sched_next_wake_s(SEC(21, 55), 0, 10, &s) == 471900);
}

int main(void)
{
    test_always_and_manual();
    test_windows_basic();
    test_windows_two_slots_and_far_cand();
    test_windows_many_slots();
    test_windows_cross_midnight();
    test_windows_weekend_only();
    printf("schedule: all tests passed\n");
    return 0;
}
