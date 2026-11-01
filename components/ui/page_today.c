/**
 * @file page_today.c
 * @brief 首页: 对齐 eink-dashboard 的 dashboard.html 版式。
 *
 * 800x480, body padding 14 / gap 14, 白卡片 + 黑标题条 + #a0a0a0 灰底
 * (1bpp 用 37.5% Bayer 抖动近似)。
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "layout.h"
#include "qr.h"
#include "ui.h"
#include "ui_util.h"

static const char *const k_week[] = {"星期日", "星期一", "星期二", "星期三",
                                     "星期四", "星期五", "星期六"};

/* ---------------- 基础排版 ---------------- */

static void text_at(canvas_t *c, int x, int y, const char *s, const font_t *f, int black)
{
    cv_text(c, x, y, s, f, black);
}

static void text_right(canvas_t *c, int right, int y, const char *s, const font_t *f, int black)
{
    cv_text(c, right - cv_text_w(s, f), y, s, f, black);
}

static void text_center(canvas_t *c, int cx, int y, const char *s, const font_t *f, int black)
{
    cv_text(c, cx - cv_text_w(s, f) / 2, y, s, f, black);
}

/** 按最大宽度截断 UTF-8 文本 (按整字截, 不拆字节) */
static void fit_copy(char *dst, size_t cap, const char *src, const font_t *f, int max_w)
{
    size_t n = 0;
    int w = 0;
    const char *p = src;
    while (*p) {
        const char *next = p;
        uint32_t cp = utf8_next(&next);
        int gw = 0;
        int gh = 0;
        if (!font_glyph(f, cp, &gw, &gh)) {
            gw = f->px / 2;
        }
        if (w + gw > max_w) {
            break;
        }
        size_t len = (size_t)(next - p);
        if (n + len + 1 > cap) {
            break;
        }
        memcpy(dst + n, p, len);
        n += len;
        w += gw;
        p = next;
    }
    dst[n] = '\0';
}

/* ---------------- 分隔点排版 ----------------
 * 字库里的 "·" 在 14px 下只有 2px, 太不显眼; 这里把 " · " 拆开,
 * 用 5px 实心圆点重画, 间距固定。 */

#define SEP_R   2 /* 半径 2 -> 5x5 */
#define SEP_GAP 6 /* 点两侧留白 */

/** 5x5 分隔圆点: 行宽 3/5/5/5/3。cv_fill_circle(r=2) 在像素网格上是
 *  菱形, 小字下容易被看成方块, 这里去掉四角画成圆点。 */
static void sep_dot(canvas_t *c, int cx, int cy, int black)
{
    for (int dy = -SEP_R; dy <= SEP_R; dy++) {
        const int half = (dy == -SEP_R || dy == SEP_R) ? SEP_R - 1 : SEP_R;
        for (int dx = -half; dx <= half; dx++) {
            cv_pixel(c, cx + dx, cy + dy, black);
        }
    }
}

static int sep_text_w(const char *s, const font_t *f)
{
    int total = 0;
    const char *p = s;
    const size_t sep_len = strlen(" · ");
    while (1) {
        const char *sep = strstr(p, " · ");
        const char *end = sep ? sep : p + strlen(p);
        char buf[160];
        size_t len = (size_t)(end - p);
        if (len >= sizeof(buf)) len = sizeof(buf) - 1;
        memcpy(buf, p, len);
        buf[len] = '\0';
        total += cv_text_w(buf, f);
        if (!sep) break;
        total += SEP_GAP * 2 + SEP_R * 2 + 1;
        p = sep + sep_len;
    }
    return total;
}

static void draw_sep_text(canvas_t *c, int x, int y, const char *s, const font_t *f, int black)
{
    const char *p = s;
    const size_t sep_len = strlen(" · ");
    const int dot_cy = y + (f->px * 4) / 5;
    while (1) {
        const char *sep = strstr(p, " · ");
        const char *end = sep ? sep : p + strlen(p);
        char buf[160];
        size_t len = (size_t)(end - p);
        if (len >= sizeof(buf)) len = sizeof(buf) - 1;
        memcpy(buf, p, len);
        buf[len] = '\0';
        cv_text(c, x, y, buf, f, black);
        x += cv_text_w(buf, f);
        if (!sep) break;
        x += SEP_GAP;
        sep_dot(c, x + SEP_R, dot_cy, black);
        x += SEP_R * 2 + 1 + SEP_GAP;
        p = sep + sep_len;
    }
}

static void sep_text_right(canvas_t *c, int right, int y, const char *s, const font_t *f, int black)
{
    draw_sep_text(c, right - sep_text_w(s, f), y, s, f, black);
}

/* ---------------- 卡片 ---------------- */

static void card(canvas_t *c, int x, int y, int w, int h)
{
    cv_round_rect(c, x, y, w, h, LAYOUT_CARD_R, 0);
}

static void titlebar(canvas_t *c, int x, int y, int w, const char *title)
{
    const int h = LAYOUT_TITLEBAR_H;
    cv_round_rect(c, x, y, w, h, LAYOUT_CARD_R, 1);
    cv_fill_rect(c, x, y + h - LAYOUT_CARD_R, w, LAYOUT_CARD_R, 1);
    /* .hd { padding:9px 14px; font:700 16px; letter-spacing:1px } */
    cv_text_track(c, x + 14, y + 8, title, layout_font_title(), 0, 1);
}

/* ---------------- 二维码 ----------------
 * 配置页/配网页左侧的大二维码: 纯黑白 (不用灰阶), 保证扫描对比度。
 * 静区 4 模块; 卡内可用宽 278px, 29 模块 (V3) 用 7px/模, 更大版本降 6px。 */

/* 二维码静区顶边到卡片顶边的距离: 标题条 41px + 留白 39px。
 * 与设计稿 docs/redesign/render_screen.py 的 ly + TITLE_H + 39 一致;
 * 图注再压在二维码底边下 12px (见两处调用点)。 */
#define QR_TOP_INSET (LAYOUT_TITLEBAR_H + 39)

/** 在 (card_x, card_w) 居中的水平位置、顶边 y 画二维码, 返回底边 y;
 *  编码失败返回 0 (调用方退化为提示文字)。 */
static int draw_qr_centered(canvas_t *c, int card_x, int card_w, int y, const char *text)
{
    uint8_t m[QR_MAX_MODULES * QR_MAX_MODULES];
    const int n = qr_encode(text, m, sizeof(m));
    if (n <= 0) {
        return 0;
    }
    const int scale = (n + 8) * 7 <= card_w - 32 ? 7 : 6;
    const int total = (n + 8) * scale;
    const int x = card_x + (card_w - total) / 2;
    cv_fill_rect(c, x, y, total, total, 0); /* 静区白底 */
    for (int my = 0; my < n; my++) {
        for (int mx = 0; mx < n; mx++) {
            if (m[my * n + mx]) {
                cv_fill_rect(c, x + (mx + 4) * scale, y + (my + 4) * scale, scale, scale, 1);
            }
        }
    }
    return y + total;
}

/* ---------------- 天气图标 ---------------- */

static void line_w(canvas_t *c, float x0, float y0, float x1, float y1, int w, int black)
{
    for (int i = 0; i < w; i++) {
        cv_line(c, (int)lroundf(x0), (int)lroundf(y0) + i, (int)lroundf(x1), (int)lroundf(y1) + i,
                black);
    }
}

static void icon_sun(canvas_t *c, float cx, float cy, float r, int black)
{
    for (int i = 0; i < 8; i++) {
        float a = (float)i * 3.14159265f / 4.0f;
        line_w(c, cx + cosf(a) * r * 1.6f, cy + sinf(a) * r * 1.6f, cx + cosf(a) * r * 2.2f,
               cy + sinf(a) * r * 2.2f, 2, black);
    }
    cv_fill_circle(c, (int)lroundf(cx), (int)lroundf(cy), (int)lroundf(r), black);
}

static void icon_cloud(canvas_t *c, float cx, float cy, float s, int black)
{
    cv_fill_circle(c, (int)lroundf(cx - 0.22f * s), (int)lroundf(cy + 0.04f * s),
                   (int)lroundf(0.17f * s), black);
    cv_fill_circle(c, (int)lroundf(cx - 0.06f * s), (int)lroundf(cy - 0.12f * s),
                   (int)lroundf(0.24f * s), black);
    cv_fill_circle(c, (int)lroundf(cx + 0.14f * s), (int)lroundf(cy - 0.08f * s),
                   (int)lroundf(0.20f * s), black);
    cv_fill_circle(c, (int)lroundf(cx + 0.26f * s), (int)lroundf(cy + 0.06f * s),
                   (int)lroundf(0.15f * s), black);
    cv_fill_rect(c, (int)lroundf(cx - 0.22f * s), (int)lroundf(cy + 0.02f * s),
                 (int)lroundf(0.60f * s), (int)lroundf(0.22f * s), black);
}

static void icon_wx(canvas_t *c, const char *cond, int x, int y, int size, int black)
{
    float s = (float)size;
    float cx = (float)x + s * 0.5f;
    float cy = (float)y + s * 0.5f;

    if (strstr(cond, "雷")) {
        icon_cloud(c, cx, (float)y + s * 0.40f, s * 0.82f, black);
        line_w(c, (float)x + s * 0.55f, (float)y + s * 0.62f, (float)x + s * 0.42f,
               (float)y + s * 0.82f, 2, black);
        line_w(c, (float)x + s * 0.42f, (float)y + s * 0.82f, (float)x + s * 0.53f,
               (float)y + s * 0.81f, 2, black);
        line_w(c, (float)x + s * 0.53f, (float)y + s * 0.81f, (float)x + s * 0.44f,
               (float)y + s * 0.97f, 2, black);
    } else if (strstr(cond, "雪") || strstr(cond, "冰")) {
        icon_cloud(c, cx, (float)y + s * 0.42f, s * 0.82f, black);
        for (int i = -1; i <= 1; i++) {
            float bx = (float)x + s * (0.5f + (float)i * 0.20f);
            float by = (float)y + s * 0.82f;
            line_w(c, bx - s * 0.07f, by, bx + s * 0.07f, by, 2, black);
            line_w(c, bx, by - s * 0.07f, bx, by + s * 0.07f, 2, black);
        }
    } else if (strstr(cond, "雨")) {
        icon_cloud(c, cx, (float)y + s * 0.42f, s * 0.82f, black);
        for (int i = -1; i <= 1; i++) {
            float bx = (float)x + s * (0.5f + (float)i * 0.20f);
            line_w(c, bx + s * 0.04f, (float)y + s * 0.72f, bx - s * 0.05f, (float)y + s * 0.93f, 2,
                   black);
        }
    } else if (strstr(cond, "雾") || strstr(cond, "霾")) {
        icon_cloud(c, cx, (float)y + s * 0.34f, s * 0.80f, black);
        for (int i = 0; i < 3; i++) {
            float yy = (float)y + s * (0.70f + 0.14f * (float)i);
            line_w(c, (float)x + s * (0.16f + 0.04f * (float)i), yy,
                   (float)x + s * (0.84f - 0.08f * (float)i), yy, 2, black);
        }
    } else if (strstr(cond, "阴")) {
        icon_cloud(c, cx, cy + s * 0.06f, s * 0.86f, black);
    } else if (strstr(cond, "云")) {
        icon_sun(c, (float)x + s * 0.34f, (float)y + s * 0.22f, s * 0.115f, black);
        icon_cloud(c, (float)x + s * 0.60f, (float)y + s * 0.74f, s * 0.86f, black);
    } else {
        icon_sun(c, cx, cy, s * 0.20f, black);
    }
}

/* ---------------- 页面各卡片 ---------------- */

static void draw_top(canvas_t *c, const ui_state_t *st)
{
    char buf[96];
    const font_t *clock = layout_font_clock();
    const font_t *display = layout_font_display();
    const font_t *title = layout_font_title();
    const font_t *body = layout_font_body();

    card(c, LAYOUT_TOP_X, LAYOUT_TOP_Y, LAYOUT_TOP_W, LAYOUT_TOP_H);

    /* .clk { font:800 62px; line-height:.9; letter-spacing:-2px } */
    if (st->time_valid) {
        snprintf(buf, sizeof(buf), "%02d:%02d", st->now.tm_hour, st->now.tm_min);
    } else {
        snprintf(buf, sizeof(buf), "--:--");
    }
    cv_text_track(c, LAYOUT_TOP_X + 15, 18, buf, clock, 1, -2);

    /* 日期行: 15px 灰字 —— 周六 · 2026.10.31 · 农历九月廿二 · 霜降 第9天 */
    if (st->time_valid) {
        size_t used =
            (size_t)snprintf(buf, sizeof(buf), "%s · %04d.%02d.%02d", k_week[st->now.tm_wday % 7],
                             st->now.tm_year + 1900, st->now.tm_mon + 1, st->now.tm_mday);
        if (st->lunar[0] && used < sizeof(buf)) {
            used += (size_t)snprintf(buf + used, sizeof(buf) - used, " · 农历%s", st->lunar);
        }
        if (st->term[0] && used < sizeof(buf)) {
            snprintf(buf + used, sizeof(buf) - used, " · %s", st->term);
        }
    } else {
        snprintf(buf, sizeof(buf), "时间未同步");
    }
    draw_sep_text(c, LAYOUT_TOP_X + 15, 96, buf, body, 1);

    /* 右上: 图标 + 26px 温度 + 15px 天气 + 两行 13px 灰字 */
    const int right = LAYOUT_TOP_X + LAYOUT_TOP_W - 15;
    char cond[32];
    char condline[80];
    char temp[16];
    char meta[64];

    if (st->wx_now_valid) {
        fit_copy(cond, sizeof(cond), st->wx_now.condition, title, 150);
        snprintf(temp, sizeof(temp), "%.0f°", st->wx_now.temperature_c);
    } else {
        snprintf(cond, sizeof(cond), "%s", st->wx_configured ? "天气获取失败" : "天气未配置");
        snprintf(temp, sizeof(temp), "--°");
    }
    if (!st->wx_configured) {
        snprintf(meta, sizeof(meta), "长按 左+右 配置天气");
    } else {
        char feels[16] = "--";
        if (st->wx_now_valid && st->wx_now.feels_valid) {
            snprintf(feels, sizeof(feels), "%.0f°", st->wx_now.feels_like_c);
        }
        size_t used = (size_t)snprintf(meta, sizeof(meta), "体感 %s", feels);
        if (st->air_valid) {
            used += (size_t)snprintf(meta + used, sizeof(meta) - used, " · AQI %d", st->air.aqi);
        } else {
            used += (size_t)snprintf(meta + used, sizeof(meta) - used, " · AQI --");
        }
        if (st->wx_daily_valid && st->wx_day_count > 0 && st->wx_days[0].rain_chance >= 0) {
            snprintf(meta + used, sizeof(meta) - used, " · 降水概率 %d%%",
                     st->wx_days[0].rain_chance);
        }
    }

    if (st->wx_place[0]) {
        snprintf(condline, sizeof(condline), "%s · %s", st->wx_place, cond);
    } else {
        snprintf(condline, sizeof(condline), "%s", cond);
    }

    int temp_w = cv_text_w(temp, display);
    int icon_x = right - temp_w - 8 - 36;
    icon_wx(c, st->wx_now_valid ? st->wx_now.condition : cond, icon_x, 32, 36, 1);
    text_right(c, right, 28, temp, display, 1);
    sep_text_right(c, right, 74, condline, title, 1);
    sep_text_right(c, right, 100, meta, body, 1);
}

static void draw_forecast(canvas_t *c, const ui_state_t *st)
{
    const font_t *title = layout_font_title();
    const font_t *body = layout_font_body();
    const int cx[3] = {67, 144, 221};
    char buf[32];

    card(c, LAYOUT_FC_X, LAYOUT_FC_Y, LAYOUT_FC_W, LAYOUT_FC_H);
    titlebar(c, LAYOUT_FC_X, LAYOUT_FC_Y, LAYOUT_FC_W, "天气预报");

    for (int i = 0; i < 3; i++) {
        const char *day = i == 0 ? "今天" : i == 1 ? "明天" : "后天";
        text_center(c, cx[i], 194, day, title, 1);

        if (st->wx_daily_valid && i < st->wx_day_count) {
            const weather_day_t *d = &st->wx_days[i];
            char cond[24];
            fit_copy(cond, sizeof(cond), d->condition, body, 70);
            icon_wx(c, d->condition, cx[i] - 18, 218, 36, 1);
            text_center(c, cx[i], 253, cond, body, 1);
            snprintf(buf, sizeof(buf), "%.0f°", d->high_c);
            text_center(c, cx[i], 272, buf, title, 1);
            snprintf(buf, sizeof(buf), "%.0f°", d->low_c);
            text_center(c, cx[i], 295, buf, body, 1);
        } else {
            icon_wx(c, "", cx[i] - 18, 218, 36, 1);
            text_center(c, cx[i], 253, "--", body, 1);
            text_center(c, cx[i], 272, "--", title, 1);
            text_center(c, cx[i], 295, "--", body, 1);
        }
    }
}

static void draw_status(canvas_t *c, const ui_state_t *st)
{
    const font_t *title = layout_font_title();
    char buf[32];

    card(c, LAYOUT_ST_X, LAYOUT_ST_Y, LAYOUT_ST_W, LAYOUT_ST_H);
    titlebar(c, LAYOUT_ST_X, LAYOUT_ST_Y, LAYOUT_ST_W, "状态");

    if (!st->wifi_ok) {
        snprintf(buf, sizeof(buf), "Wi-Fi 离线");
    } else if (!st->sntp_ok) {
        snprintf(buf, sizeof(buf), "时间未同步");
    } else {
        snprintf(buf, sizeof(buf), "Wi-Fi 在线");
    }
    text_center(c, LAYOUT_ST_X + LAYOUT_ST_W / 2, 387, buf, title, 1);
}

static void draw_todo(canvas_t *c, const ui_state_t *st)
{
    const font_t *title = layout_font_title();

    card(c, LAYOUT_MAIN_X, LAYOUT_MAIN_Y, LAYOUT_MAIN_W, LAYOUT_MAIN_H);
    titlebar(c, LAYOUT_MAIN_X, LAYOUT_MAIN_Y, LAYOUT_MAIN_W, "待办");

    if (st->todos.count == 0) {
        text_at(c, LAYOUT_MAIN_X + 14, 197, "暂无待办", title, 1);
        return;
    }

    /* 勾选框 13px + 正文, 行距 26: 8 行占 197..395, 卡片高到 420 放得下。
     * 16px 字库行盒高 24, 汉字墨迹在 y+5..y+20 (中心约 y+12.5),
     * 勾选框按此居中 (中心 y+12), 否则框会浮在文字上方。 */
    const int n = st->todos.count > TODO_ITEMS_MAX ? TODO_ITEMS_MAX : st->todos.count;
    for (int i = 0; i < n; i++) {
        const todo_item_t *it = &st->todos.items[i];
        const int y = 197 + i * 26;
        cv_frame(c, LAYOUT_MAIN_X + 14, y + 6, 13, 13, 1);
        if (it->done) {
            cv_fill_rect(c, LAYOUT_MAIN_X + 17, y + 9, 7, 7, 1);
        }
        text_at(c, LAYOUT_MAIN_X + 36, y, it->text, title, 1);
        if (it->done) {
            /* 删除线: 正文中部一道黑杠, 覆盖在黑字上仍连贯 */
            int w = cv_text_w(it->text, title);
            const int max_w = LAYOUT_MAIN_W - 36 - 14;
            if (w > max_w) {
                w = max_w;
            }
            cv_fill_level_rect(c, LAYOUT_MAIN_X + 35, y + 12, w, 3, 0);
        }
    }
}

/** 字节数 -> "28.4GB" / "512MB": >=1GB 保留一位小数, 否则取整 MB */
static void format_capacity(char *dst, size_t cap, uint64_t bytes)
{
    const uint64_t mb = 1024ULL * 1024ULL;
    const uint64_t gb = 1024ULL * mb;
    if (bytes >= gb) {
        const uint64_t tenths = (bytes * 10 + gb / 2) / gb;
        snprintf(dst, cap, "%u.%uGB", (unsigned)(tenths / 10), (unsigned)(tenths % 10));
    } else {
        snprintf(dst, cap, "%uMB", (unsigned)((bytes + mb / 2) / mb));
    }
}

/** 底栏右端: [SD 卡剩余 28.4GB ·] 电量 82% / 充电中 / 已充满; 没插卡时只显示电量 */
static void draw_bar_right(canvas_t *c, const ui_bar_t *bar)
{
    const font_t *body = layout_font_body();
    char buf[80];
    char tail[32];
    switch (bar->chg_state) {
    case CHG_PRECHARGE:
    case CHG_FAST:
        snprintf(tail, sizeof(tail), "充电中");
        break;
    case CHG_DONE:
        snprintf(tail, sizeof(tail), "已充满");
        break;
    default:
        snprintf(tail, sizeof(tail), "电量 %d%%", bar->battery_pct);
        break;
    }
    if (bar->sd_valid) {
        char cap_buf[24];
        format_capacity(cap_buf, sizeof(cap_buf), bar->sd_free_bytes);
        snprintf(buf, sizeof(buf), "SD 卡剩余 %s · %s", cap_buf, tail);
    } else {
        snprintf(buf, sizeof(buf), "%s", tail);
    }
    sep_text_right(c, LAYOUT_BAR_X + LAYOUT_BAR_W - 15, 438, buf, body, 1);
}

/* ---------------- 页面入口 ---------------- */

void page_today(canvas_t *c, const ui_state_t *st)
{
    cv_fill_level(c, LAYOUT_BG_LEVEL); /* 浅灰背景 (4 级灰阶) */

    draw_top(c, st);
    draw_forecast(c, st);
    draw_status(c, st);
    draw_todo(c, st);
    ui_bottom_bar(c, st);
}

/* 配网页沿用同一套卡片, 保持整机观感一致 */
void page_provision(canvas_t *c, const char *ap_name, const char *ip, const ui_bar_t *bar)
{
    const font_t *title = layout_font_title();
    const font_t *body = layout_font_body();
    char buf[96];

    cv_fill_level(c, LAYOUT_BG_LEVEL); /* 浅灰背景 (4 级灰阶) */

    /* 左栏: 二维码直达配网页 (captive portal 弹不出来时的手动入口) */
    card(c, LAYOUT_TOP_X, LAYOUT_TOP_Y, 310, 404);
    titlebar(c, LAYOUT_TOP_X, LAYOUT_TOP_Y, 310, "扫码配网");
    snprintf(buf, sizeof(buf), "http://%s/", ip ? ip : "192.168.4.1");
    const int qy = draw_qr_centered(c, LAYOUT_TOP_X, 310, LAYOUT_TOP_Y + QR_TOP_INSET, buf);
    text_center(c, LAYOUT_TOP_X + 155, qy > 0 ? qy + 12 : 200, "扫码进入配网页", body, 1);

    /* 右栏上: 连接指引 */
    card(c, 338, 14, 448, 150);
    titlebar(c, 338, 14, 448, "连接 Wi-Fi");
    text_at(c, 353, 68, "手机连接下面的 Wi-Fi", body, 1);
    fit_copy(buf, sizeof(buf), ap_name ? ap_name : "", title, 418);
    text_at(c, 353, 94, buf, title, 1);
    text_at(c, 353, 132, "开放网络, 无需密码", body, 1);

    /* 右栏下: 步骤 */
    card(c, 338, 178, 448, 240);
    titlebar(c, 338, 178, 448, "步骤");
    text_at(c, 353, 232, "1. 手机连接左侧的 Wi-Fi", body, 1);
    text_at(c, 353, 264, "2. 自动弹出配网页, 也可扫码进入", body, 1);
    text_at(c, 353, 296, "3. 选择家里网络并填写密码", body, 1);
    text_at(c, 353, 328, "4. 保存后设备自动重启并联网", body, 1);
    draw_sep_text(c, 353, 370, "无操作 5 分钟自动退出 · 可随时重试", body, 1);

    card(c, LAYOUT_BAR_X, LAYOUT_BAR_Y, LAYOUT_BAR_W, LAYOUT_BAR_H);
    draw_bar_right(c, bar);
}

void page_provision_closed(canvas_t *c, const char *hint, const ui_bar_t *bar)
{
    const font_t *title = layout_font_title();
    const font_t *body = layout_font_body();

    cv_fill_level(c, LAYOUT_BG_LEVEL); /* 浅灰背景 (4 级灰阶) */

    card(c, LAYOUT_TOP_X, LAYOUT_TOP_Y, LAYOUT_TOP_W, LAYOUT_TOP_H);
    titlebar(c, LAYOUT_TOP_X, LAYOUT_TOP_Y, LAYOUT_TOP_W, "配网已关闭");
    text_at(c, LAYOUT_TOP_X + 15, 64, "没有设备连接, 已退出配网模式", body, 1);

    card(c, LAYOUT_FC_X, 142, 772, 150);
    titlebar(c, LAYOUT_FC_X, 142, 772, "下一步");
    text_at(c, LAYOUT_FC_X + 15, 196, hint ? hint : "按 KEY0 重新开启配网", title, 1);

    card(c, LAYOUT_BAR_X, LAYOUT_BAR_Y, LAYOUT_BAR_W, LAYOUT_BAR_H);
    draw_bar_right(c, bar);
}

void page_config_mode(canvas_t *c, const char *ap_name, const char *ssid, const char *url,
                      const ui_bar_t *bar)
{
    const font_t *title = layout_font_title();
    const font_t *body = layout_font_body();
    char name[64];

    cv_fill_level(c, LAYOUT_BG_LEVEL); /* 浅灰背景 (4 级灰阶) */

    /* 左栏: 扫码打开面板 (URL 带一次性令牌, 扫码即达) */
    card(c, LAYOUT_TOP_X, LAYOUT_TOP_Y, 310, 404);
    titlebar(c, LAYOUT_TOP_X, LAYOUT_TOP_Y, 310, "打开面板");
    const int qy =
        draw_qr_centered(c, LAYOUT_TOP_X, 310, LAYOUT_TOP_Y + QR_TOP_INSET, url ? url : "");
    text_center(c, LAYOUT_TOP_X + 155, qy > 0 ? qy + 12 : 200, "手机扫码, 直接打开面板", body,
                1);

    /* 右栏上: 怎么连 */
    card(c, 338, 14, 448, 150);
    titlebar(c, 338, 14, 448, "连接方式");
    if (ap_name) {
        text_at(c, 353, 68, "手机连接下面的 Wi-Fi", body, 1);
        fit_copy(name, sizeof(name), ap_name, title, 418);
        text_at(c, 353, 94, name, title, 1);
        text_at(c, 353, 132, "开放网络, 连上后自动弹出面板", body, 1);
    } else {
        text_at(c, 353, 68, "手机 / 电脑连接同一 Wi-Fi", body, 1);
        fit_copy(name, sizeof(name), ssid ? ssid : "", title, 418);
        text_at(c, 353, 94, name, title, 1);
        text_at(c, 353, 132, "设备已联网, 扫码即可打开", body, 1);
    }

    /* 右栏中: 面板地址 (扫码失败的手动兜底) */
    card(c, 338, 178, 448, 112);
    titlebar(c, 338, 178, 448, "面板地址");
    char buf[96];
    fit_copy(buf, sizeof(buf), url ? url : "", title, 418);
    text_at(c, 353, 234, buf, title, 1);
    text_at(c, 353, 262, "扫码打不开时, 浏览器手动输入上面的地址", body, 1);

    /* 右栏下: 面板能改什么 + 怎么退 */
    card(c, 338, 304, 448, 114);
    titlebar(c, 338, 304, 448, "可修改 / 退出");
    draw_sep_text(c, 353, 356, "待办 · 天气 · 夜间免刷 · 网络 · 系统", body, 1);
    draw_sep_text(c, 353, 384, "长按 左+右 退出 · 无操作 5 分钟自动退出", body, 1);

    card(c, LAYOUT_BAR_X, LAYOUT_BAR_Y, LAYOUT_BAR_W, LAYOUT_BAR_H);
    draw_bar_right(c, bar);
}

void page_config_closed(canvas_t *c, const char *hint, const ui_bar_t *bar)
{
    const font_t *title = layout_font_title();
    const font_t *body = layout_font_body();

    cv_fill_level(c, LAYOUT_BG_LEVEL); /* 浅灰背景 (4 级灰阶) */

    card(c, LAYOUT_TOP_X, LAYOUT_TOP_Y, LAYOUT_TOP_W, LAYOUT_TOP_H);
    titlebar(c, LAYOUT_TOP_X, LAYOUT_TOP_Y, LAYOUT_TOP_W, "配置模式失败");
    text_at(c, LAYOUT_TOP_X + 15, 64, "配置模式没有正常启动", body, 1);

    card(c, LAYOUT_FC_X, 142, 772, 150);
    titlebar(c, LAYOUT_FC_X, 142, 772, "下一步");
    text_at(c, LAYOUT_FC_X + 15, 196, hint ? hint : "长按 左+右 重新进入配置", title, 1);

    card(c, LAYOUT_BAR_X, LAYOUT_BAR_Y, LAYOUT_BAR_W, LAYOUT_BAR_H);
    draw_bar_right(c, bar);
}
