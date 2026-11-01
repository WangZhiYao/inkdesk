/**
 * @file ui_util.c
 * @brief 页面共享排版原语, 逻辑与 page_today.c 的同名 static 实现一致。
 */
#include "ui_util.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "layout.h"

/* ---------------- 基础排版 ---------------- */

void ui_text_at(canvas_t *c, int x, int y, const char *s, const font_t *f, int black)
{
    cv_text(c, x, y, s, f, black);
}

void ui_text_right(canvas_t *c, int right, int y, const char *s, const font_t *f, int black)
{
    cv_text(c, right - cv_text_w(s, f), y, s, f, black);
}

void ui_text_center(canvas_t *c, int cx, int y, const char *s, const font_t *f, int black)
{
    cv_text(c, cx - cv_text_w(s, f) / 2, y, s, f, black);
}

void ui_fit_copy(char *dst, size_t cap, const char *src, const font_t *f, int max_w)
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

/* ---------------- 分隔点 ----------------
 * 字库里的 "·" 在 14px 下只有 2px, 太不显眼; 把 " · " 拆开用 5px 实心圆点重画。 */

#define SEP_R   2
#define SEP_GAP 6

static void sep_dot(canvas_t *c, int cx, int cy, int black)
{
    for (int dy = -SEP_R; dy <= SEP_R; dy++) {
        const int half = (dy == -SEP_R || dy == SEP_R) ? SEP_R - 1 : SEP_R;
        for (int dx = -half; dx <= half; dx++) {
            cv_pixel(c, cx + dx, cy + dy, black);
        }
    }
}

int ui_sep_text_w(const char *s, const font_t *f)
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

void ui_draw_sep_text(canvas_t *c, int x, int y, const char *s, const font_t *f, int black)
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

void ui_sep_text_right(canvas_t *c, int right, int y, const char *s, const font_t *f, int black)
{
    ui_draw_sep_text(c, right - ui_sep_text_w(s, f), y, s, f, black);
}

/* ---------------- 卡片 ---------------- */

void ui_card(canvas_t *c, int x, int y, int w, int h)
{
    cv_round_rect(c, x, y, w, h, LAYOUT_CARD_R, 0);
}

void ui_titlebar(canvas_t *c, int x, int y, int w, const char *title)
{
    const int h = LAYOUT_TITLEBAR_H;
    cv_round_rect(c, x, y, w, h, LAYOUT_CARD_R, 1);
    cv_fill_rect(c, x, y + h - LAYOUT_CARD_R, w, LAYOUT_CARD_R, 1);
    /* .hd { padding:9px 14px; font:700 16px; letter-spacing:1px } */
    cv_text_track(c, x + 14, y + 8, title, layout_font_title(), 0, 1);
}

void ui_titlebar_right(canvas_t *c, int x, int y, int w, const char *s)
{
    const font_t *body = layout_font_body();
    cv_text(c, x + w - 14 - cv_text_w(s, body), y + 13, s, body, 0);
}

/* ---------------- 图形 ---------------- */

void ui_line_w(canvas_t *c, float x0, float y0, float x1, float y1, int w, int black)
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
        ui_line_w(c, cx + cosf(a) * r * 1.6f, cy + sinf(a) * r * 1.6f, cx + cosf(a) * r * 2.2f,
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

void ui_icon_wx(canvas_t *c, const char *cond, int x, int y, int size, int black)
{
    float s = (float)size;
    float cx = (float)x + s * 0.5f;
    float cy = (float)y + s * 0.5f;

    if (strstr(cond, "雷")) {
        icon_cloud(c, cx, (float)y + s * 0.40f, s * 0.82f, black);
        ui_line_w(c, (float)x + s * 0.55f, (float)y + s * 0.62f, (float)x + s * 0.42f,
                  (float)y + s * 0.82f, 2, black);
        ui_line_w(c, (float)x + s * 0.42f, (float)y + s * 0.82f, (float)x + s * 0.53f,
                  (float)y + s * 0.81f, 2, black);
        ui_line_w(c, (float)x + s * 0.53f, (float)y + s * 0.81f, (float)x + s * 0.44f,
                  (float)y + s * 0.97f, 2, black);
    } else if (strstr(cond, "雪") || strstr(cond, "冰")) {
        icon_cloud(c, cx, (float)y + s * 0.42f, s * 0.82f, black);
        for (int i = -1; i <= 1; i++) {
            float bx = (float)x + s * (0.5f + (float)i * 0.20f);
            float by = (float)y + s * 0.82f;
            ui_line_w(c, bx - s * 0.07f, by, bx + s * 0.07f, by, 2, black);
            ui_line_w(c, bx, by - s * 0.07f, bx, by + s * 0.07f, 2, black);
        }
    } else if (strstr(cond, "雨")) {
        icon_cloud(c, cx, (float)y + s * 0.42f, s * 0.82f, black);
        for (int i = -1; i <= 1; i++) {
            float bx = (float)x + s * (0.5f + (float)i * 0.20f);
            ui_line_w(c, bx + s * 0.04f, (float)y + s * 0.72f, bx - s * 0.05f,
                      (float)y + s * 0.93f, 2, black);
        }
    } else if (strstr(cond, "雾") || strstr(cond, "霾")) {
        icon_cloud(c, cx, (float)y + s * 0.34f, s * 0.80f, black);
        for (int i = 0; i < 3; i++) {
            float yy = (float)y + s * (0.70f + 0.14f * (float)i);
            ui_line_w(c, (float)x + s * (0.16f + 0.04f * (float)i), yy,
                      (float)x + s * (0.84f - 0.08f * (float)i), yy, 2, black);
        }
    } else if (strstr(cond, "阴")) {
        /* 云底压到 0.95*size: 与 多云/雨/晴 的墨迹底边齐平, 否则阴天图标会偏高 */
        icon_cloud(c, cx, cy + s * 0.229f, s * 0.92f, black);
    } else if (strstr(cond, "云")) {
        icon_sun(c, (float)x + s * 0.34f, (float)y + s * 0.22f, s * 0.115f, black);
        icon_cloud(c, (float)x + s * 0.60f, (float)y + s * 0.74f, s * 0.86f, black);
    } else {
        icon_sun(c, cx, cy, s * 0.20f, black);
    }
}

void ui_wind_arrow(canvas_t *c, int cx, int cy, int wind_deg, int black)
{
    const float rad = (float)(wind_deg + 180) * 3.14159265f / 180.0f; /* 来向 -> 去向 */
    const float dx = sinf(rad), dy = -cosf(rad);
    const float len = 9.0f;
    ui_line_w(c, (float)cx - dx * len, (float)cy - dy * len, (float)cx + dx * len,
              (float)cy + dy * len, 2, black);
    const float tx = (float)cx + dx * len, ty = (float)cy + dy * len;
    for (int side = -1; side <= 1; side += 2) {
        const float wx = dx * 0.8776f - dy * 0.4794f * side;
        const float wy = dy * 0.8776f + dx * 0.4794f * side;
        ui_line_w(c, tx, ty, tx - wx * 5.0f, ty - wy * 5.0f, 2, black);
    }
}

const char *ui_wind_dir_name(int wind_deg)
{
    static const char *const names[8] = {"北", "东北", "东", "东南", "南", "西南", "西", "西北"};
    if (wind_deg < 0 || wind_deg > 359) {
        return "";
    }
    /* 22.5 度边界: 337.5..22.5 = 北, 其后每 45 度一档 */
    return names[(wind_deg + 22) / 45 % 8];
}

const char *ui_uv_level(int uv_index)
{
    if (uv_index < 0) return "--";
    if (uv_index <= 2) return "弱";
    if (uv_index <= 5) return "中等";
    if (uv_index <= 7) return "强";
    if (uv_index <= 9) return "很强";
    return "极强";
}

/* ---------------- 底栏 ---------------- */

void ui_format_capacity(char *dst, size_t cap, uint64_t bytes)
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

/** 底栏右端文本: [SD 卡剩余 x ·] 电量 y% / 充电中 / 已充满 (底栏与配置页共用)。
 *  充电时电池电压贴着 VREG, 电压估算的百分比虚高, 显示状态更诚实。 */
static void bar_right_text(char *dst, size_t cap, const ui_bar_t *bar)
{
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
        ui_format_capacity(cap_buf, sizeof(cap_buf), bar->sd_free_bytes);
        snprintf(dst, cap, "SD 卡剩余 %s · %s", cap_buf, tail);
    } else {
        snprintf(dst, cap, "%s", tail);
    }
}

void ui_bar_right(canvas_t *c, const ui_bar_t *bar)
{
    const font_t *body = layout_font_body();
    char buf[96];
    bar_right_text(buf, sizeof(buf), bar);
    ui_sep_text_right(c, LAYOUT_BAR_X + LAYOUT_BAR_W - 15, 438, buf, body, 1);
}

void ui_bottom_bar(canvas_t *c, const ui_state_t *st)
{
    const font_t *body = layout_font_body();
    char left[160];
    char right[160];

    ui_card(c, LAYOUT_BAR_X, LAYOUT_BAR_Y, LAYOUT_BAR_W, LAYOUT_BAR_H);

    if (st->th_valid) {
        snprintf(left, sizeof(left), "室内 %.0f° · 湿度 %.0f%%", st->temp_c, st->rh);
    } else {
        snprintf(left, sizeof(left), "室内 -- · 湿度 --");
    }
    if (st->wx_daily_valid && st->wx_day_count > 0) {
        const weather_day_t *today = &st->wx_days[0];
        size_t used = strlen(left);
        if (today->sunrise[0]) {
            used +=
                (size_t)snprintf(left + used, sizeof(left) - used, " · 日出 %s", today->sunrise);
        }
        if (today->sunset[0] && used < sizeof(left)) {
            snprintf(left + used, sizeof(left) - used, " · 日落 %s", today->sunset);
        }
    }
    ui_draw_sep_text(c, LAYOUT_BAR_X + 15, 438, left, body, 1);

    /* 更新时间放右端: 左端文字 + 中央页码点会互相压字 (见下方页码点布局) */
    size_t used = 0;
    if (st->time_valid) {
        used = (size_t)snprintf(right, sizeof(right), "更新 %02d:%02d · ", st->now.tm_hour,
                                st->now.tm_min);
    }
    if (used < sizeof(right)) {
        bar_right_text(right + used, sizeof(right) - used, &st->bar);
    }
    const int right_edge = LAYOUT_BAR_X + LAYOUT_BAR_W - 15;
    ui_sep_text_right(c, right_edge, 438, right, body, 1);

    /* 页码点: 启用页面 >= 2 时在底栏中央提示当前位置。
     * 左右两段文字变长时先退到两段之间的空白正中, 仍放不下就不画点,
     * 保证页码点永远不会压在文字上。 */
    if (st->page_count >= 2 && st->page_index >= 0 && st->page_index < st->page_count) {
        const int count = st->page_count;
        const int spacing = 18;
        const int half = 4;
        const int left_end = LAYOUT_BAR_X + 15 + ui_sep_text_w(left, body);
        const int right_start = right_edge - ui_sep_text_w(right, body);
        int x0 = LAYOUT_W / 2 - (count - 1) * spacing / 2;
        if (x0 - half < left_end + 12 || x0 + (count - 1) * spacing + half > right_start - 12) {
            const int free_l = left_end + 12;
            const int free_r = right_start - 12;
            const int need = (count - 1) * spacing + 2 * half;
            if (free_r - free_l < need) {
                return;
            }
            x0 = (free_l + free_r) / 2 - (count - 1) * spacing / 2;
        }
        for (int i = 0; i < count; i++) {
            const int x = x0 + i * spacing;
            const int y = 449;
            if (i == st->page_index) {
                cv_fill_circle(c, x, y, 4, 1);
            } else {
                for (int dy = -2; dy <= 2; dy++) {
                    for (int dx = -2; dx <= 2; dx++) {
                        if (dx * dx + dy * dy <= 4) {
                            cv_set_level(c, x + dx, y + dy, 1);
                        }
                    }
                }
            }
        }
    }
}
