/**
 * @file page_wx.c
 * @brief 天气详情页: 天气面板(现在 + 未来 24 小时) -> 8 格指标阵列 -> 底栏。
 *
 * 800x480 上 62px 数字只有 102px 宽, 单独占一张 772px 的卡会显得空, 所以
 * "现在" 和 "接下来 24 小时" 是同一条温度主线, 合在一个面板里 (与主页同一
 * 卡片语言, 14px 边距):
 *   - 面板 290px:
 *       黑标题条: 地点 · 天气 (白字) | 空气 + 首要污染物 (白字, 右端)
 *       实况行: 62px 大温度 + 70px 天气图标 (墨迹底边都落在 y=128),
 *             右侧三个 "14px 标签 + 26px 数值" 统计格 (体感 / 今日 / 明日)
 *             右端对齐并均匀铺开, 把这一行一直填到面板右缘
 *       逐小时: 16px 小节标题 + 右端 14px 摘要句, 正文是温度曲线 + 降水柱
 *             (柱子落在一条浅灰轴上, 只对 >=30% 的时段标数字);
 *             逐小时不可用时同一位子降级成三日趋势
 *   - 指标阵列 100px: 风/湿度/气压/能见度/紫外线/露点/云量/距日落,
 *     统一 "标签 + 数值" 两行单元格, 浅灰十字线分隔
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "layout.h"
#include "ui.h"
#include "ui_util.h"

/* ---------------- 小工具 ---------------- */

/** "06:13" -> 上午分钟数; 解析失败返回 -1 */
static int hhmm_min(const char *s)
{
    if (!s || strlen(s) < 5 || s[2] != ':') return -1;
    int h = (s[0] - '0') * 10 + (s[1] - '0');
    int m = (s[3] - '0') * 10 + (s[4] - '0');
    if (h < 0 || h > 23 || m < 0 || m > 59) return -1;
    return h * 60 + m;
}

/** 污染物 code -> 显示名 (PM2.5/PM10/O3/NO2/SO2/CO), 未知原样返回 */
static const char *pollutant_name(const char *code)
{
    if (strcmp(code, "pm2p5") == 0) return "PM2.5";
    if (strcmp(code, "pm10") == 0) return "PM10";
    if (strcmp(code, "o3") == 0) return "O3";
    if (strcmp(code, "no2") == 0) return "NO2";
    if (strcmp(code, "so2") == 0) return "SO2";
    if (strcmp(code, "co") == 0) return "CO";
    return code;
}

/* ---------------- 面板上段: 实况 ---------------- */

/** 面板上段三段式: 地点/空气 -> 大温度+图标 -> 天气/体感/今日范围 */
static void draw_now(canvas_t *c, const ui_state_t *st)
{
    const font_t *clock = layout_font_clock();
    const font_t *display = layout_font_display();
    const font_t *body = layout_font_body();

    /* 第 1 段: 黑标题条 = 地点 (白字) | 空气 (右侧白字) */
    char place[40];
    ui_fit_copy(place, sizeof(place), st->wx_place, body, 140);
    char bar_title[128];
    if (st->wx_now_valid) {
        snprintf(bar_title, sizeof(bar_title), "%s · %s", place[0] ? place : "天气",
                 st->wx_now.condition);
    } else {
        snprintf(bar_title, sizeof(bar_title), "%s", place[0] ? place : "天气");
    }
    ui_titlebar(c, 14, 14, 772, bar_title);
    char air[96];
    if (st->air_valid) {
        snprintf(air, sizeof(air), "空气 %d %s", st->air.aqi, st->air.category);
        if (st->air.primary_valid) {
            char seg[40];
            snprintf(seg, sizeof(seg), " · %s %.0f", pollutant_name(st->air.primary_code),
                     st->air.primary_conc);
            if (cv_text_w(air, body) + cv_text_w(seg, body) <= 300) {
                strncat(air, seg, sizeof(air) - strlen(air) - 1);
            }
        }
    } else {
        snprintf(air, sizeof(air), "空气 --");
    }
    ui_sep_text_right(c, 757, 27, air, body, 0);

    /* 第 2 段: 62px 温度 + 64px 图标, 只有两个大件, 墨迹底边齐平 */
    char temp[16];
    if (st->wx_now_valid) {
        snprintf(temp, sizeof(temp), "%.0f°", st->wx_now.temperature_c);
        cv_text_track(c, 29, 56, temp, clock, 1, -2);
        ui_icon_wx(c, st->wx_now.condition, 29 + cv_text_w(temp, clock) + 18, 66, 70, 1);
    } else {
        snprintf(temp, sizeof(temp), "--°");
        ui_text_at(c, 29, 80, temp, display, 1);
    }

    /* 第 3 段: 三个统计格 (明日 / 今日 / 体感): 14px 标签压在 26px 数值上,
     * 右端对齐并均匀铺开, 把温度行右侧到面板右缘这一段填满。 */
    {
        char v_tmw[24];
        char v_today[24];
        char v_feels[24];
        if (st->wx_daily_valid && st->wx_day_count > 1) {
            snprintf(v_tmw, sizeof(v_tmw), "%.0f°~%.0f°", st->wx_days[1].low_c,
                     st->wx_days[1].high_c);
        } else {
            snprintf(v_tmw, sizeof(v_tmw), "--");
        }
        if (st->wx_daily_valid && st->wx_day_count > 0) {
            snprintf(v_today, sizeof(v_today), "%.0f°~%.0f°", st->wx_days[0].low_c,
                     st->wx_days[0].high_c);
        } else {
            snprintf(v_today, sizeof(v_today), "--");
        }
        if (st->wx_now_valid && st->wx_now.feels_valid) {
            snprintf(v_feels, sizeof(v_feels), "%.0f°", st->wx_now.feels_like_c);
        } else {
            snprintf(v_feels, sizeof(v_feels), "--");
        }
        static const char *const labels[3] = {"体感", "今日", "明日"};
        const char *const values[3] = {v_feels, v_today, v_tmw};
        const int rights[3] = {420, 590, 757};
        for (int i = 0; i < 3; i++) {
            /* 标签压在数值正中上方, 而不是贴着右缘 */
            const int vw = cv_text_w(values[i], display);
            const int lw = cv_text_w(labels[i], body);
            ui_text_right(c, rights[i] - (vw - lw) / 2, 88, labels[i], body, 1);
            ui_text_right(c, rights[i], 98, values[i], display, 1);
        }
    }
}

/* ---------------- 中卡: 24 小时曲线 ---------------- */

/** 摘要句: 降水峰值时段 或 无降水温度区间 (ASCII 连字符, 字库没有 en-dash) */
static void build_summary(char *buf, size_t cap, const weather_hourly_t *h, int n)
{
    int peak = 0;
    int peak_i = 0;
    for (int i = 0; i < n; i++) {
        if (h[i].pop > peak) {
            peak = h[i].pop;
            peak_i = i;
        }
    }
    if (peak >= 30) {
        int s = peak_i, e = peak_i;
        while (s > 0 && h[s - 1].pop >= 30) s--;
        while (e + 1 < n && h[e + 1].pop >= 30) e++;
        snprintf(buf, cap, "%02d-%02d 时降水概率最高 %d%%，出门带伞", h[s].hour, h[e].hour, peak);
    } else {
        float lo = h[0].temp_c;
        float hi = lo; /* 最小/最大值均以首元素为种子 */
        for (int i = 1; i < n; i++) {
            if (h[i].temp_c < lo) lo = h[i].temp_c;
            if (h[i].temp_c > hi) hi = h[i].temp_c;
        }
        snprintf(buf, cap, "未来 %d 小时无降水，气温 %.0f-%.0f°", n, lo, hi);
    }
}

/** 折线在 x∈[x0,x1] 区间内的最高点 (屏幕 y 最小), 用于把数值标签放到曲线上方 */
static float curve_top_y(const float *pts, int n, int px0, int px1, int x0, int x1)
{
    float top = 1e9f;
    for (int i = 0; i + 1 < n; i++) {
        const int xa = px0 + (px1 - px0) * i / (n - 1);
        const int xb = px0 + (px1 - px0) * (i + 1) / (n - 1);
        if (xb < x0 || xa > x1) {
            continue;
        }
        const int ca = xa < x0 ? x0 : xa;
        const int cb = xb > x1 ? x1 : xb;
        const float ya = pts[i] + (pts[i + 1] - pts[i]) * (float)(ca - xa) / (float)(xb - xa);
        const float yb = pts[i] + (pts[i + 1] - pts[i]) * (float)(cb - xa) / (float)(xb - xa);
        if (ya < top) top = ya;
        if (yb < top) top = yb;
    }
    return top;
}

static void draw_hourly(canvas_t *c, const ui_state_t *st)
{
    const font_t *body = layout_font_body();

    /* 面板内的小节标题 (不再是黑标题条, 避免卡中卡) */
    const font_t *title = layout_font_title();
    ui_text_at(c, 29, 166, "未来 24 小时", title, 1);

    const weather_hourly_t *h = st->wx_hours;
    const int n = st->wx_hour_count;

    char summary[96];
    build_summary(summary, sizeof(summary), h, n);
    ui_text_right(c, 757, 168, summary, body, 1);

    const int px0 = 60, px1 = 760;
    const int py_top = 196, py_bot = 238;
    /* 柱形底边 270、最高 22px: 数字与曲线圆点互不侵犯 */
    const int bar_base = 270;
    const int bar_max_h = 22;

    for (int i = 0; i < 4; i++) {
        const int yy = py_top + (py_bot - py_top) * i / 3;
        for (int xx = px0; xx <= px1; xx += 2) cv_set_level(c, xx, yy, 2);
    }
    /* 降水柱的轴: 一条浅灰细线, 让柱子有落点, 不然 24 根短柱会显得零散 */
    for (int xx = px0; xx <= px1; xx++) cv_set_level(c, xx, bar_base + 1, 2);

    /* 温度范围 -> y 映射 (上下各留 1 度, 防止除零) */
    float tlo = h[0].temp_c;
    float thi = tlo; /* 最小/最大值均以首元素为种子 */
    for (int i = 1; i < n; i++) {
        if (h[i].temp_c < tlo) tlo = h[i].temp_c;
        if (h[i].temp_c > thi) thi = h[i].temp_c;
    }
    tlo -= 1.0f;
    thi += 1.0f;
    const float span = thi - tlo > 0.5f ? thi - tlo : 0.5f;

    float pts[WEATHER_HOURLY_MAX];
    for (int i = 0; i < n; i++) {
        pts[i] = (float)(py_bot + 4) - (h[i].temp_c - tlo) / span * (float)(py_bot - py_top - 20);
        if (i > 0) {
            ui_line_w(c, (float)(px0 + (px1 - px0) * (i - 1) / (n - 1)), pts[i - 1],
                      (float)(px0 + (px1 - px0) * i / (n - 1)), pts[i], 2, 1);
        }
    }

    /* 午夜分隔: 第一条 next_day 处画虚线 + "明天" */
    for (int i = 1; i < n; i++) {
        if (h[i].next_day && !h[i - 1].next_day) {
            const int mid_x = px0 + (px1 - px0) * i / (n - 1);
            for (int yy = 186; yy <= 296; yy += 4) cv_set_level(c, mid_x, yy, 1);
            cv_fill_level_rect(c, mid_x - 16, 188, 32, 20, 3);
            ui_text_center(c, mid_x, 189, "明天", body, 1);
            break;
        }
    }

    for (int i = 0; i < n; i++) {
        const int xx = px0 + (px1 - px0) * i / (n - 1);
        cv_fill_circle(c, xx, (int)lroundf(pts[i]), 3, 1);
        if (i % 3 == 0) {
            char tl[12];
            snprintf(tl, sizeof(tl), "%.0f°", h[i].temp_c);
            const int tw = cv_text_w(tl, body);
            const int lx = xx - tw / 2;
            /* 标签放在这段曲线最高点的上方 (留 5px 墨迹空隙), 而不是
             * 固定偏移: 起伏较大时固定偏移会让折线/格线穿过文字。 */
            const int top = (int)lroundf(curve_top_y(pts, n, px0, px1, lx, lx + tw));
            int ly = top - 24; /* 数字墨迹在 22px 行盒的 y+6..y+16, 留 5px 空隙 */
            if (ly < 196) {
                ly = 196; /* 别压到上方的 "明天" 行 */
            }
            /* 只抹掉墨迹附近的浅灰格线 (行盒上下各有 5px 空白, 不用全抹),
             * 标签整体在曲线上方, 不会擦掉曲线和圆点。 */
            cv_fill_level_rect(c, lx - 2, ly + 4, tw + 4, 16, 3);
            ui_text_at(c, lx, ly, tl, body, 1);
        }
        const int pop = h[i].pop;
        const int bh = pop > 0 ? pop * bar_max_h / 100 : 0;
        if (bh > 0) {
            /* 7px 窄柱: 比宽条更像柱子, 不会糊成一排短横线 */
            const int bar_top = bar_base - bh;
            cv_fill_level_rect(c, xx - 3, bar_top, 7, bh, 1);
            if (pop >= 30) {
                /* 数字优先放柱子上方; 会压到折线/圆点时下移一档, 还放不下就不画
                 * (柱高本身已经表达了量级), 宁可少一个数字也不让墨迹叠在一起。 */
                char rl[12];
                snprintf(rl, sizeof(rl), "%d", pop);
                const int dot_bottom = (int)lroundf(pts[i]) + 4;
                int ly = bar_top - 21;
                if (ly + 6 <= dot_bottom) {
                    ly = bar_top - 18;
                }
                if (ly + 6 > dot_bottom && ly + 16 < bar_top) {
                    ui_text_center(c, xx, ly, rl, body, 1);
                }
            }
        }
        /* "现在" 与整点标签同字号, 否则这一行会一大一小 */
        if (i == 0) {
            ui_text_center(c, xx, 276, "现在", body, 1);
        } else if (i % 3 == 0) {
            char hl[12];
            snprintf(hl, sizeof(hl), "%02d", h[i].hour);
            ui_text_center(c, xx, 276, hl, body, 1);
        }
    }
}

/** 降级: 逐小时不可用时, 同一张卡画三日趋势 (数据来自现有 daily) */
static void draw_daily_fallback(canvas_t *c, const ui_state_t *st)
{
    const font_t *title = layout_font_title();
    const font_t *body = layout_font_body();

    /* 三日降级不单起小节标题: 今天/明天/后天 自解释, 高度留给图标和温度条 */

    static const char *const days[3] = {"今天", "明天", "后天"};
    const int n = st->wx_day_count > 3 ? 3 : (st->wx_daily_valid ? st->wx_day_count : 0);

    /* 日报也没有时别留一张空卡 */
    if (n <= 0) {
        const char *msg = "暂无预报数据 · 等下一次联网更新";
        ui_draw_sep_text(c, 400 - ui_sep_text_w(msg, body) / 2, 210, msg, body, 1);
        return;
    }

    /* 三日公共温度刻度 */
    float g_lo = 100, g_hi = -100;
    for (int i = 0; i < n; i++) {
        if (st->wx_days[i].low_c < g_lo) g_lo = st->wx_days[i].low_c;
        if (st->wx_days[i].high_c > g_hi) g_hi = st->wx_days[i].high_c;
    }
    if (g_hi - g_lo < 4.0f) {
        const float mid = (g_lo + g_hi) / 2.0f;
        g_lo = mid - 2.0f;
        g_hi = mid + 2.0f;
    }
    const float span = g_hi - g_lo;

    for (int i = 0; i < n; i++) {
        const weather_day_t *d = &st->wx_days[i];
        const int cx = 143 + i * 257;
        ui_text_center(c, cx, 172, days[i], title, 1);
        /* 图标顶边留到 196: 太阳光芒会画到图标框上方约 3%, 别顶到日期 */
        ui_icon_wx(c, d->condition, cx - 20, 201, 40, 1);

        /* 天气 + 降水概率并作一行 */
        char cond[40];
        char base[24];
        ui_fit_copy(base, sizeof(base), d->condition, body, 100);
        if (d->rain_chance >= 0) {
            snprintf(cond, sizeof(cond), "%s · %d%%", base, d->rain_chance);
        } else {
            snprintf(cond, sizeof(cond), "%s · --", base);
        }
        ui_draw_sep_text(c, cx - ui_sep_text_w(cond, body) / 2, 250, cond, body, 1);

        /* 高低温范围条: 整条浅灰, 当日区间黑 */
        const int tb_x = cx - 72, tb_y = 276, tb_w = 144;
        cv_fill_level_rect(c, tb_x, tb_y, tb_w, 6, 2);
        const int x0 = tb_x + (int)((d->low_c - g_lo) / span * (tb_w - 4));
        const int x1 = tb_x + (int)((d->high_c - g_lo) / span * (tb_w - 4));
        cv_fill_rect(c, x0, tb_y, x1 - x0 + 4, 6, 1);
        char t[16];
        snprintf(t, sizeof(t), "%.0f°", d->low_c);
        ui_text_right(c, tb_x - 10, 271, t, title, 1);
        snprintf(t, sizeof(t), "%.0f°", d->high_c);
        ui_text_at(c, tb_x + tb_w + 10, 271, t, title, 1);
    }
}

/* ---------------- 底部: 8 格指标阵列 ---------------- */

/** 单元格: 左上 14px 标签, 左下 16px 加粗数值 (列宽 193, 行高 50) */
static void grid_cell(canvas_t *c, int col, int row, const char *label, const char *value)
{
    const font_t *title = layout_font_title();
    const font_t *body = layout_font_body();
    const int x = 14 + col * (772 / 4) + 14;
    const int y = 318 + row * 50;
    ui_text_at(c, x, y + 4, label, body, 1);
    ui_text_at(c, x, y + 27, value, title, 1);
}

static void draw_grid(canvas_t *c, const ui_state_t *st)
{
    const font_t *title = layout_font_title();

    ui_card(c, 14, 318, 772, 100);
    /* 竖线 (列间) + 横线 (行间), 浅灰 1px; 横竖都用实线, 免得一格实一格虚 */
    for (int i = 1; i < 4; i++) {
        for (int y = 320; y < 416; y++) cv_set_level(c, 14 + i * (772 / 4), y, 2);
    }
    for (int x = 18; x < 782; x++) cv_set_level(c, x, 368, 2);

    char v[40];

    /* 第 1 行: 风 / 湿度 / 气压 / 能见度 */
    if (st->wx_now_valid && st->wx_now.wind_valid) {
        snprintf(v, sizeof(v), "%s风 %d 级", ui_wind_dir_name(st->wx_now.wind_deg),
                 st->wx_now.wind_scale);
    } else {
        snprintf(v, sizeof(v), "--");
    }
    grid_cell(c, 0, 0, "风", v);
    if (st->wx_now_valid && st->wx_now.wind_valid) {
        /* 箭头画在数值右侧, 与文字同中线 (指向风的去向) */
        const int vx = 28 + cv_text_w(v, title);
        ui_wind_arrow(c, vx + 14, 318 + 27 + 10, st->wx_now.wind_deg, 1);
    }

    if (st->wx_now_valid && st->wx_now.humidity_valid) {
        snprintf(v, sizeof(v), "%d%%", st->wx_now.humidity_pct);
    } else {
        snprintf(v, sizeof(v), "--");
    }
    grid_cell(c, 1, 0, "湿度", v);

    if (st->wx_now_valid && st->wx_now.pressure_valid) {
        snprintf(v, sizeof(v), "%d hPa", st->wx_now.pressure_hpa);
    } else {
        snprintf(v, sizeof(v), "--");
    }
    grid_cell(c, 2, 0, "气压", v);

    if (st->wx_now_valid && st->wx_now.vis_valid) {
        snprintf(v, sizeof(v), "%d km", (st->wx_now.vis_m + 500) / 1000);
    } else {
        snprintf(v, sizeof(v), "--");
    }
    grid_cell(c, 3, 0, "能见度", v);

    /* 第 2 行: 紫外线 / 露点 / 云量 / 距日落 (空气在 hero 右下) */
    if (st->wx_now_valid && st->wx_now.uv_valid) {
        snprintf(v, sizeof(v), "%s", ui_uv_level(st->wx_now.uv_index));
    } else {
        snprintf(v, sizeof(v), "--");
    }
    grid_cell(c, 0, 1, "紫外线", v);

    if (st->wx_now_valid && st->wx_now.dew_valid) {
        snprintf(v, sizeof(v), "%d°", st->wx_now.dew_c);
    } else {
        snprintf(v, sizeof(v), "--");
    }
    grid_cell(c, 1, 1, "露点", v);

    if (st->wx_now_valid && st->wx_now.cloud_valid) {
        snprintf(v, sizeof(v), "%d%%", st->wx_now.cloud_pct);
    } else {
        snprintf(v, sizeof(v), "--");
    }
    grid_cell(c, 2, 1, "云量", v);

    /* 距日落/日出倒计时: 日出日落本体已在底栏, 这里只放倒计时 */
    const char *cd_label = "距日落";
    char cd[32] = "--";
    const weather_day_t *today =
        (st->wx_daily_valid && st->wx_day_count > 0) ? &st->wx_days[0] : NULL;
    if (today && st->time_valid) {
        const int now_min = st->now.tm_hour * 60 + st->now.tm_min;
        const int sunset = hhmm_min(today->sunset);
        if (sunset >= 0 && now_min < sunset) {
            const int d = sunset - now_min;
            snprintf(cd, sizeof(cd), "%d 小时 %d 分", d / 60, d % 60);
        } else {
            const weather_day_t *tmw =
                (st->wx_daily_valid && st->wx_day_count > 1) ? &st->wx_days[1] : today;
            const int sunrise = hhmm_min(tmw->sunrise);
            if (sunrise >= 0) {
                const int d = sunrise + 1440 - now_min;
                snprintf(cd, sizeof(cd), "%d 小时 %d 分", d / 60, d % 60);
                cd_label = "距日出";
            }
        }
    }
    grid_cell(c, 3, 1, cd_label, cd);
}

/* ---------------- 页面入口 ---------------- */

void page_wx(canvas_t *c, const ui_state_t *st)
{
    cv_fill_level(c, LAYOUT_BG_LEVEL);
    /* "现在" 和 "接下来 24 小时" 是同一条温度主线, 合在一个面板里: 800x480 下
     * 62px 数字单独占一张 772px 的卡会显得空, 面板一高, 周围就是构图留白。 */
    ui_card(c, 14, 14, 772, 290);
    draw_now(c, st);
    /* 少于 6 小时画出来只是一条通栏直线, 不如直接降级到三日趋势 */
    if (st->wx_hourly_valid && st->wx_hour_count >= 6) {
        draw_hourly(c, st);
    } else {
        draw_daily_fallback(c, st);
    }
    draw_grid(c, st);
    ui_bottom_bar(c, st);
}
