/**
 * @file ui_util.h
 * @brief 页面共享的排版原语: 卡片/标题条/分隔点文本/天气图标/底栏。
 *
 * 全部从 page_today.c 的同名 static 实现提取, 行为一致; page_today 暂保留
 * 自己的一份 (零行为风险), 后续页面统一迁移后再收敛到这一份。
 */
#pragma once

#include "canvas.h"
#include "ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------- 基础排版 ---------------- */

void ui_text_at(canvas_t *c, int x, int y, const char *s, const font_t *f, int black);
void ui_text_right(canvas_t *c, int right, int y, const char *s, const font_t *f, int black);
void ui_text_center(canvas_t *c, int cx, int y, const char *s, const font_t *f, int black);

/** 按最大宽度截断 UTF-8 文本 (按整字截, 不拆字节) */
void ui_fit_copy(char *dst, size_t cap, const char *src, const font_t *f, int max_w);

/* ---------------- 分隔点文本 ("a · b" 的点重画为 5x5 圆点) ---------------- */

int ui_sep_text_w(const char *s, const font_t *f);
void ui_draw_sep_text(canvas_t *c, int x, int y, const char *s, const font_t *f, int black);
void ui_sep_text_right(canvas_t *c, int right, int y, const char *s, const font_t *f, int black);

/* ---------------- 卡片 ---------------- */

void ui_card(canvas_t *c, int x, int y, int w, int h);
void ui_titlebar(canvas_t *c, int x, int y, int w, const char *title);
/** 黑标题条右端的白色小字 (标题条内右侧) */
void ui_titlebar_right(canvas_t *c, int x, int y, int w, const char *s);

/* ---------------- 图形 ---------------- */

void ui_line_w(canvas_t *c, float x0, float y0, float x1, float y1, int w, int black);

/** 天气图标 (雷/雪/雨/雾/阴/云/晴), 与 page_today 同一画法 */
void ui_icon_wx(canvas_t *c, const char *cond, int x, int y, int size, int black);

/** 风向小箭头: wind_deg 为风的来向, 箭头指向去向, 上=北 */
void ui_wind_arrow(canvas_t *c, int cx, int cy, int wind_deg, int black);

/** 风向角度 -> 8 方位中文名 ("北"/"东北"/...) */
const char *ui_wind_dir_name(int wind_deg);

/** 紫外线指数 0..15 -> "弱"/"中等"/"强"/"很强"/"极强" */
const char *ui_uv_level(int uv_index);

/* ---------------- 底栏 ---------------- */

/** 字节数 -> "28.4GB" / "512MB" */
void ui_format_capacity(char *dst, size_t cap, uint64_t bytes);

/** 底栏右端: [SD 卡剩余 x ·] 电量 x% (page_today 同款) */
void ui_bar_right(canvas_t *c, const ui_bar_t *bar);

/** 完整底栏: 室内温湿度/日出日落/更新时间 + 电量 + 页码点 (count>=2) */
void ui_bottom_bar(canvas_t *c, const ui_state_t *st);

#ifdef __cplusplus
}
#endif
