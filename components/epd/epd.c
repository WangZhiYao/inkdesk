#include <string.h>

#include "epd.h"

#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "epd";

/* UC8179 命令 */
#define CMD_PSR      0x00
#define CMD_PWR      0x01
#define CMD_POF      0x02
#define CMD_PON      0x04
#define CMD_BTST     0x06
#define CMD_DSLP     0x07
#define CMD_DTM1     0x10
#define CMD_DRF      0x12
#define CMD_DTM2     0x13
#define CMD_LUT_VCOM 0x20
#define CMD_LUT_WW   0x21
#define CMD_LUT_KW   0x22
#define CMD_LUT_WK   0x23
#define CMD_LUT_KK   0x24
#define CMD_PLL      0x30
#define CMD_PLL2     0x52
#define CMD_PS       0xE3
#define CMD_VCMDC    0x82
#define CMD_CDI      0x50
#define CMD_TRES     0x61

#define SPI_CHUNK       4000  /* 单次 DMA 事务上限留余量 */
#define BUSY_TIMEOUT_MS 30000 /* 实测快刷 ~2s, 上限留足余量 */

static struct {
    spi_device_handle_t spi;
    gpio_num_t dc;
    gpio_num_t rst;
    gpio_num_t busy;
    int w;
    int h;
    bool invert;
} s;

/* UC8179 4 灰阶波形 (取自 Seeed_GxEPD2 的 E1001 Gray4 例程 / Seeed_GFX UC8179_Defines.h)。
 * 每条 42 字节 = 7 相 x 6 字节。黑白快刷那套 LUT 只适用于 1bpp, 灰度必须换这一套。 */
/* clang-format off */
static const uint8_t LUT_VCOM_GRAY[42] = {
    0x00,0x00,0x06,0x08,0x07,0x01, 0x00,0x06,0x0A,0x0B,0x0A,0x01,
    0x00,0x03,0x03,0x00,0x00,0x03, 0x00,0x05,0x09,0x06,0x06,0x01,
    0x00,0x02,0x02,0x0A,0x0A,0x01, 0x00,0x0A,0x11,0x06,0x07,0x01,
    0x00,0x02,0x01,0x02,0x01,0x01,
};
static const uint8_t LUT_WW_GRAY[42] = {
    0x15,0x00,0x06,0x08,0x07,0x01, 0x54,0x06,0x0A,0x0B,0x0A,0x01,
    0x90,0x03,0x03,0x00,0x00,0x03, 0x2A,0x05,0x09,0x06,0x06,0x01,
    0xAA,0x02,0x02,0x0A,0x0A,0x01, 0x00,0x0A,0x11,0x06,0x07,0x01,
    0x28,0x02,0x01,0x02,0x01,0x01,
};
static const uint8_t LUT_KW_GRAY[42] = {
    0x2A,0x00,0x06,0x08,0x07,0x01, 0x59,0x06,0x0A,0x0B,0x0A,0x01,
    0x90,0x03,0x03,0x00,0x00,0x03, 0x5A,0x05,0x09,0x06,0x06,0x01,
    0xA8,0x02,0x02,0x0A,0x0A,0x01, 0x45,0x0A,0x11,0x06,0x07,0x01,
    0xA8,0x02,0x01,0x02,0x01,0x01,
};
static const uint8_t LUT_WK_GRAY[42] = {
    0x16,0x00,0x06,0x08,0x07,0x01, 0xA0,0x06,0x0A,0x0B,0x0A,0x01,
    0x90,0x03,0x03,0x00,0x00,0x03, 0x99,0x05,0x09,0x06,0x06,0x01,
    0xA0,0x02,0x02,0x0A,0x0A,0x01, 0x40,0x0A,0x11,0x06,0x07,0x01,
    0x20,0x02,0x01,0x02,0x01,0x01,
};
static const uint8_t LUT_KK_GRAY[42] = {
    0x26,0x00,0x06,0x08,0x07,0x01, 0x6A,0x06,0x0A,0x0B,0x0A,0x01,
    0x90,0x03,0x03,0x00,0x00,0x03, 0x65,0x05,0x09,0x06,0x06,0x01,
    0x50,0x02,0x02,0x0A,0x0A,0x01, 0x10,0x0A,0x11,0x06,0x07,0x01,
    0x10,0x02,0x01,0x02,0x01,0x01,
};
/* clang-format on */

static void IRAM_ATTR epd_pre_cb(spi_transaction_t *t)
{
    gpio_set_level(s.dc, (int)(intptr_t)t->user);
}

static esp_err_t epd_xfer(const uint8_t *data, size_t len, int dc)
{
    if (len == 0) {
        return ESP_OK;
    }
    spi_transaction_t t = {
        .length = len * 8,
        .tx_buffer = data,
        .user = (void *)(intptr_t)dc,
    };
    return spi_device_polling_transmit(s.spi, &t);
}

static esp_err_t epd_cmd(uint8_t cmd)
{
    return epd_xfer(&cmd, 1, 0);
}

static esp_err_t epd_data(const uint8_t *data, size_t len)
{
    return epd_xfer(data, len, 1);
}

static esp_err_t epd_cmd_data(uint8_t cmd, const uint8_t *data, size_t len)
{
    esp_err_t err = epd_cmd(cmd);
    return err == ESP_OK ? epd_data(data, len) : err;
}

static esp_err_t epd_wait_busy(uint32_t timeout_ms)
{
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    while (esp_timer_get_time() < deadline) {
        if (gpio_get_level(s.busy)) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return gpio_get_level(s.busy) ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t epd_init(const epd_cfg_t *cfg)
{
    if (!cfg || cfg->width <= 0 || cfg->height <= 0 || cfg->width % 8) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(&s, 0, sizeof(s));
    s.dc = cfg->dc;
    s.rst = cfg->rst;
    s.busy = cfg->busy;
    s.w = cfg->width;
    s.h = cfg->height;
    s.invert = cfg->invert_data;

    gpio_config_t io = {
        .pin_bit_mask = BIT64(cfg->dc) | BIT64(cfg->rst),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "dc/rst");

    io.pin_bit_mask = BIT64(cfg->busy);
    io.mode = GPIO_MODE_INPUT;
    io.pull_up_en = GPIO_PULLUP_ENABLE;
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "busy");

    gpio_set_level(cfg->dc, 1);
    gpio_set_level(cfg->rst, 1);

    spi_bus_config_t buscfg = {
        .mosi_io_num = cfg->mosi,
        .miso_io_num = cfg->miso,
        .sclk_io_num = cfg->sck,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = SPI_CHUNK,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(cfg->host, &buscfg, SPI_DMA_CH_AUTO), TAG, "spi bus");

    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = cfg->clk_hz ? (int)cfg->clk_hz : 4000000,
        .mode = 0,
        .spics_io_num = cfg->cs,
        .queue_size = 1,
        .pre_cb = epd_pre_cb,
    };
    ESP_RETURN_ON_ERROR(spi_bus_add_device(cfg->host, &devcfg, &s.spi), TAG, "spi dev");
    ESP_LOGI(TAG, "spi ready: %dx%d @ %d Hz", s.w, s.h, devcfg.clock_speed_hz);
    return ESP_OK;
}

static void epd_reset(void)
{
    gpio_set_level(s.rst, 0);
    esp_rom_delay_us(10000);
    gpio_set_level(s.rst, 1);
    esp_rom_delay_us(10000);
    epd_wait_busy(1000);
}

/* 4 灰阶初始化 (Seeed_GxEPD2 的 E1001 Gray4 例程) */
esp_err_t epd_begin(void)
{
    epd_reset();
    ESP_LOGI(TAG, "reset released, busy=%d", gpio_get_level(s.busy));

    static const uint8_t pwr[] = {0x07, 0x17, 0x3F, 0x3F, 0x07};
    ESP_RETURN_ON_ERROR(epd_cmd_data(CMD_PWR, pwr, sizeof(pwr)), TAG, "pwr");
    static const uint8_t pll = 0x06;
    ESP_RETURN_ON_ERROR(epd_cmd_data(CMD_PLL, &pll, 1), TAG, "pll");
    static const uint8_t vcom = 0x12;
    ESP_RETURN_ON_ERROR(epd_cmd_data(CMD_VCMDC, &vcom, 1), TAG, "vcmdc");
    static const uint8_t btst[] = {0x27, 0x27, 0x28, 0x17};
    ESP_RETURN_ON_ERROR(epd_cmd_data(CMD_BTST, btst, sizeof(btst)), TAG, "btst");

    ESP_RETURN_ON_ERROR(epd_cmd(CMD_PON), TAG, "pon");
    vTaskDelay(pdMS_TO_TICKS(100));
    if (epd_wait_busy(10000) != ESP_OK) {
        ESP_LOGW(TAG, "PON busy timeout");
    }

    static const uint8_t psr = 0x3F; /* 寄存器 LUT 模式 */
    ESP_RETURN_ON_ERROR(epd_cmd_data(CMD_PSR, &psr, 1), TAG, "psr");
    static const uint8_t ps = 0x88;
    ESP_RETURN_ON_ERROR(epd_cmd_data(CMD_PS, &ps, 1), TAG, "ps");
    static const uint8_t cdi[] = {0x10, 0x07};
    ESP_RETURN_ON_ERROR(epd_cmd_data(CMD_CDI, cdi, sizeof(cdi)), TAG, "cdi");
    static const uint8_t pll2 = 0x00;
    ESP_RETURN_ON_ERROR(epd_cmd_data(CMD_PLL2, &pll2, 1), TAG, "pll2");

    const uint8_t tres[] = {
        (uint8_t)(s.w >> 8),
        (uint8_t)(s.w & 0xFF),
        (uint8_t)(s.h >> 8),
        (uint8_t)(s.h & 0xFF),
    };
    ESP_RETURN_ON_ERROR(epd_cmd_data(CMD_TRES, tres, sizeof(tres)), TAG, "tres");

    static const struct {
        uint8_t cmd;
        const uint8_t *lut;
    } tab[] = {
        {CMD_LUT_VCOM, LUT_VCOM_GRAY}, {CMD_LUT_WW, LUT_WW_GRAY}, {CMD_LUT_KW, LUT_KW_GRAY},
        {CMD_LUT_WK, LUT_WK_GRAY},     {CMD_LUT_KK, LUT_KK_GRAY},
    };
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++) {
        ESP_RETURN_ON_ERROR(epd_cmd_data(tab[i].cmd, tab[i].lut, 42), TAG, "lut");
        epd_wait_busy(1000);
    }
    return ESP_OK;
}

static esp_err_t epd_refresh(void)
{
    esp_err_t err = epd_cmd(CMD_DRF);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(2));

    int64_t t0 = esp_timer_get_time();
    err = epd_wait_busy(BUSY_TIMEOUT_MS);
    ESP_LOGI(TAG, "refresh %s in %lld ms", err == ESP_OK ? "ok" : "TIMEOUT",
             (long long)((esp_timer_get_time() - t0) / 1000));
    return err;
}

/* 2bpp 帧缓冲 -> 一个位平面。官方例程里灰阶要取反: gray = 3 - level,
 * DTM1 取 gray 的 bit0, DTM2 取 gray 的 bit1。invert_data 置位时整个
 * 平面按位取反 (供黑白极性相反的面板机型使用; e1001 为 false)。 */
static void build_plane(const uint8_t *fb, uint8_t *out, int y0, int rows, int w, int plane)
{
    const int src_stride = (w + 3) / 4; /* 与 cv_init 的 2bpp stride 同口径 */
    const int out_stride = w / 8;
    for (int r = 0; r < rows; r++) {
        const uint8_t *src = fb + (size_t)(y0 + r) * src_stride;
        uint8_t *dst = out + (size_t)r * out_stride;
        memset(dst, 0, (size_t)out_stride);
        for (int x = 0; x < w; x++) {
            unsigned lvl = (src[x >> 2] >> ((3 - (x & 3)) * 2)) & 3u;
            unsigned gray = 3u - lvl;
            unsigned bit = (plane == 1) ? (gray & 1u) : ((gray >> 1) & 1u);
            if (bit) {
                dst[x >> 3] |= (uint8_t)(0x80 >> (x & 7));
            }
        }
        if (s.invert) {
            for (int b = 0; b < out_stride; b++) {
                dst[b] ^= 0xFF;
            }
        }
    }
}

esp_err_t epd_display(const uint8_t *fb)
{
    if (!fb) {
        return ESP_ERR_INVALID_ARG;
    }
    const int w = s.w;
    const int h = s.h;
    const int out_stride = w / 8;
    const int rows_per_chunk = SPI_CHUNK / out_stride;
    static uint8_t chunk[SPI_CHUNK];

    for (int plane = 1; plane <= 2; plane++) {
        esp_err_t err = epd_cmd(plane == 1 ? CMD_DTM1 : CMD_DTM2);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "plane %d cmd failed: %s", plane, esp_err_to_name(err));
            return err;
        }
        for (int y = 0; y < h; y += rows_per_chunk) {
            int rows = (h - y < rows_per_chunk) ? (h - y) : rows_per_chunk;
            build_plane(fb, chunk, y, rows, w, plane);
            err = epd_data(chunk, (size_t)rows * (size_t)out_stride);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "plane %d upload failed: %s", plane, esp_err_to_name(err));
                return err;
            }
        }
    }
    return epd_refresh();
}

esp_err_t epd_end(void)
{
    esp_err_t err = epd_cmd(CMD_POF);
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(100));
        epd_wait_busy(3000);
    }
    static const uint8_t check = 0xA5;
    esp_err_t slp = epd_cmd_data(CMD_DSLP, &check, 1);
    if (slp != ESP_OK) {
        ESP_LOGW(TAG, "deep sleep failed: %s", esp_err_to_name(slp));
    }
    return err == ESP_OK ? slp : err;
}

int epd_width(void)
{
    return s.w;
}

int epd_height(void)
{
    return s.h;
}
