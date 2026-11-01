#include "panel.h"

/* SPI2 (FSPI): 面板只写, 但总线上还挂着 microSD, MISO 必须配出来才能读卡 */
static const epd_cfg_t s_cfg = {
    .width = PANEL_WIDTH,
    .height = PANEL_HEIGHT,
    .host = SPI2_HOST,
    .sck = GPIO_NUM_7,
    .mosi = GPIO_NUM_9,
    .miso = GPIO_NUM_8,
    .cs = GPIO_NUM_10,
    .dc = GPIO_NUM_11,
    .rst = GPIO_NUM_12,
    .busy = GPIO_NUM_13,
    .clk_hz = 4000000,
    /* 极性已实测: 帧缓冲 1=黑, 无需取反 */
    .invert_data = false,
};

const epd_cfg_t *panel_config(void)
{
    return &s_cfg;
}

const char *panel_name(void)
{
    return "reTerminal E1001 / 7.5\" 800x480 / UC8179";
}
