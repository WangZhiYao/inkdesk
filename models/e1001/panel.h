/**
 * @file panel.h
 * @brief E1001 面板描述: 7.5" 800x480 单色, UC8179
 */
#pragma once

#include "epd.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 面板像素尺寸: 必须与 layout.h 的 LAYOUT_W/H 一致 (app_main 有静态断言) */
#define PANEL_WIDTH  800
#define PANEL_HEIGHT 480

const epd_cfg_t *panel_config(void);
const char *panel_name(void);

#ifdef __cplusplus
}
#endif
