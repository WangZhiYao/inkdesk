#include "schedule.h"

#include <stddef.h>

#define DAY_S (24 * 60 * 60)

/* 窗口槽位是否可用 (set 且边界合法且起止不同) */
static bool win_ok(const sched_window_t *w)
{
    return w->set && w->start_min >= 0 && w->start_min < 24 * 60 && w->end_min >= 0 &&
           w->end_min < 24 * 60 && w->start_min != w->end_min;
}

/** wday 归一到 0..6 (0=周日); 越界值按周日兜底 */
static int norm_wday(int wday)
{
    if (wday < 0 || wday > 6) {
        return 0;
    }
    return wday;
}

/** 该星期几用哪组窗口: 周一..周五 -> weekday, 周六/周日 -> weekend */
static const sched_window_t *windows_for(const sched_t *s, int wday)
{
    return (wday >= 1 && wday <= 5) ? s->weekday : s->weekend;
}

/* 窗口的绝对秒区间 (今天 = 第 0 天): [start_abs, end_abs)。
 * 跨午夜 (end <= start) 的窗口延到次日, 两天可能同为工作日或跨组切换,
 * 均按"起始日"的组归属展开。 */
typedef struct {
    int start_abs;
    int end_abs;
} span_t;

static bool win_span(int day, const sched_window_t *w, span_t *out)
{
    if (!win_ok(w)) {
        return false;
    }
    int start_s = w->start_min * 60;
    int end_s = w->end_min * 60;
    if (end_s <= start_s) {
        end_s += DAY_S; /* 跨午夜 */
    }
    out->start_abs = day * DAY_S + start_s;
    out->end_abs = day * DAY_S + end_s;
    return true;
}

/** 枚举 [from_day, to_day] 里所有有效窗口的绝对秒区间, 按 start_abs 升序
 *  (插入排序, 最多 2*天数 <= 18 项)。返回写入的个数。 */
static int collect_spans(const sched_t *s, int wday0, int from_day, int to_day, span_t *spans,
                         int cap)
{
    int n = 0;
    wday0 = norm_wday(wday0);
    for (int day = from_day; day <= to_day; day++) {
        const sched_window_t *ws = windows_for(s, norm_wday((wday0 + day) % 7));
        for (int i = 0; i < SCHED_WINDOWS_MAX; i++) {
            span_t sp;
            if (n < cap && win_span(day, &ws[i], &sp)) {
                int j = n;
                while (j > 0 && spans[j - 1].start_abs > sp.start_abs) {
                    spans[j] = spans[j - 1];
                    j--;
                }
                spans[j] = sp;
                n++;
            }
        }
    }
    return n;
}

int sched_next_wake_s(int now_sec, int wday, int refresh_min, const sched_t *s)
{
    const int normal = (refresh_min > 0 ? refresh_min : 1) * 60;

    if (!s || s->mode == SCHED_MODE_ALWAYS) {
        return normal;
    }
    if (s->mode == SCHED_MODE_MANUAL) {
        return -1;
    }
    if (s->mode != SCHED_MODE_WINDOWS) { /* 脏值按全天定时兜底 */
        return normal;
    }

    now_sec = ((now_sec % DAY_S) + DAY_S) % DAY_S;

    /* 昨天的跨午夜尾巴也算"当前在窗口内", 前瞻 7 天必覆盖下一个窗口
     * (周模式 7 天重复, 任一组非空则 7 天内必出现)。 */
    span_t spans[SCHED_WINDOWS_MAX * 9];
    const int n = collect_spans(s, wday, -1, 7, spans, (int)(sizeof(spans) / sizeof(spans[0])));
    if (n == 0) {
        return -1; /* 一个可用窗口都没有: 等同仅手动 */
    }

    const int now_abs = now_sec;
    const int cand = now_abs + normal;

    bool now_active = false;
    bool cand_active = false;
    for (int i = 0; i < n && !(now_active && cand_active); i++) {
        now_active = now_active || (spans[i].start_abs <= now_abs && now_abs < spans[i].end_abs);
        cand_active = cand_active || (spans[i].start_abs <= cand && cand < spans[i].end_abs);
    }

    /* 在窗口内且下一次刷新仍在 (可能另一个) 窗口内: 按间隔 */
    if (now_active && cand_active) {
        return normal;
    }

    /* 其余情况 (当前在窗口外, 或下一次刷新会落出活跃时间): 睡到下一个窗口开始 */
    for (int i = 0; i < n; i++) {
        if (spans[i].start_abs > now_abs) {
            return spans[i].start_abs - now_abs;
        }
    }
    return -1; /* 不会发生 (7 天前瞻 + 周重复), 兜底为不定时唤醒 */
}
