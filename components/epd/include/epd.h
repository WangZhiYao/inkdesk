/**
 * @file epd.h
 * @brief UC8179 电子纸驱动 (800x480, 2bpp 4 级灰阶, MSB 在前)
 *
 * 生命周期 (每次唤醒):
 *   epd_init(&cfg)   -> 配 SPI 总线与引脚
 *   epd_begin()      -> 硬复位 + 初始化序列 (面板深睡后必须重走)
 *   epd_display(fb)  -> 写帧 + 刷新 + 等 BUSY
 *   epd_end()        -> 断高压 + 面板深睡 (画面保持)
 *
 * 帧格式: 2bpp, 每行 width/4 字节, 每像素 2 bit (0 黑 .. 3 白),
 *          bit7..6 是每行第一个像素; 上传时拆成 DTM1/DTM2 两个位平面。
 *
 * 硬件事实 (实测):
 *   - 像素极性 1=黑, 0=白
 *   - BUSY 低电平 = 忙, 等它变高
 *   - OTP 波形不可用, 必须寄存器 LUT (PSR=0x3F)
 *   - 面板与 microSD 共用 SPI 总线: 刷屏前必须 SD_EN=1 / SD_CS=1
 *     (见 models/e1001/board.c), 否则整帧数据流被破坏、屏幕不出图
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int width;
    int height;
    spi_host_device_t host;
    gpio_num_t sck;
    gpio_num_t mosi;
    gpio_num_t miso; /* 面板无 MISO; 与 SD 共总线时填 SD 的 MISO, 否则 -1 */
    gpio_num_t cs;
    gpio_num_t dc;
    gpio_num_t rst;
    gpio_num_t busy;
    uint32_t clk_hz;  /* 0 = 4 MHz */
    bool invert_data; /* true = 发送前取反 (面板黑白反相时用) */
} epd_cfg_t;

/** 帧缓冲字节数 */
/* 2bpp 帧缓冲字节数: stride 向上取整, 与 canvas.c 的 cv_init 一致
 * (w 为 8 的倍数时无差别, 防的是未来机型填了非整字节宽度)。 */
#define EPD_FB_BYTES(w, h) ((((w) + 3) / 4) * (h))

/** 配 SPI 总线 + 引脚。整个上电周期只调一次。 */
esp_err_t epd_init(const epd_cfg_t *cfg);

/** 硬复位 + 初始化序列。每次深睡唤醒后必须调用。 */
esp_err_t epd_begin(void);

/** 断高压 (0x02) + 面板深睡 (0x07 0xA5)。画面保持, 再刷前需 epd_begin()。 */
esp_err_t epd_end(void);

/** 全刷: 写 DTM2 后触发刷新, 典型 2 s。 */
esp_err_t epd_display(const uint8_t *fb);

int epd_width(void);
int epd_height(void);

#ifdef __cplusplus
}
#endif
