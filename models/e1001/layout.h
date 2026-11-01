/**
 * @file layout.h
 * @brief E1001 (800x480) 版式常量与字号角色
 *
 * 尺寸对齐 eink-dashboard 的 templates/dashboard.html:
 *   body padding 14 / gap 14, 卡片圆角 7, 标题条 41, 左栏 260 固定宽。
 */
#pragma once

#include "font.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LAYOUT_W 800
#define LAYOUT_H 480

/* 灰底 #a0a0a0: 32x32 蓝噪声抖动 (level 6 ≈ 37.5% 墨点), 无规则网格 */
#define LAYOUT_BG_LEVEL 2
#define LAYOUT_CARD_R   7
#define LAYOUT_GAP      14

/* 卡片 (x, y, w, h) */
#define LAYOUT_TOP_X 14
#define LAYOUT_TOP_Y 14
#define LAYOUT_TOP_W 772
#define LAYOUT_TOP_H 114

#define LAYOUT_FC_X 14
#define LAYOUT_FC_Y 142
#define LAYOUT_FC_W 260
#define LAYOUT_FC_H 184

#define LAYOUT_ST_X 14
#define LAYOUT_ST_Y 340
#define LAYOUT_ST_W 260
#define LAYOUT_ST_H 80

#define LAYOUT_MAIN_X 288
#define LAYOUT_MAIN_Y 142
#define LAYOUT_MAIN_W 498
#define LAYOUT_MAIN_H 278

#define LAYOUT_BAR_X 14
#define LAYOUT_BAR_Y 432
#define LAYOUT_BAR_W 772
#define LAYOUT_BAR_H 34

#define LAYOUT_TITLEBAR_H 41

/* 字号角色 (对齐 dashboard.html 的 62/26/16/14) */
const font_t *layout_font_clock(void);   /* 62 Heavy: 时间 (仅 ASCII) */
const font_t *layout_font_display(void); /* 26 Bold: 当前温度 (仅 ASCII) */
const font_t *layout_font_title(void);   /* 16 Bold: 标题条、正文强调 */
const font_t *layout_font_body(void);    /* 14 Regular: 灰色小字 */

#ifdef __cplusplus
}
#endif
