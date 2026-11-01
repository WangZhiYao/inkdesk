#include "board.h"
#include "charger.h"

#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "driver/rtc_io.h"
#include "driver/sdspi_host.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

static const char *TAG = "board";

/* E1001 V1.2 原理图 */
#define PIN_I2C_SDA     19
#define PIN_I2C_SCL     20
#define BAT_ADC_CHANNEL ADC_CHANNEL_0 /* 电池分压: GPIO1 = ADC1_CH0 */
#define PIN_BAT_EN      21            /* 高有效, 打开测量分压 */
#define PIN_LED         6             /* 低电平点亮 */
#define PIN_KEY0        3
#define PIN_KEY_L       5
#define PIN_KEY_R       4
#define PIN_BUZZER      45 /* 无源蜂鸣器, LEDC PWM 驱动 */
/* 面板与 microSD 共用 SPI2 (SCK=7/MOSI=9)。SD_EN 悬空时 SD 侧缓冲/卡座
 * 处于半供电状态, 会通过 ESD 二极管钳位共用线: 短命令侥幸通过, 整帧
 * 数据流被破坏 → 刷屏空转不出图 (Seeed_GFX2 同样在面板前拉高这两脚)。 */
#define PIN_SD_EN 16 /* SD 槽供电/缓冲使能, 高有效 */
#define PIN_SD_CS 14 /* SD 卡片选, 高 = 不选卡 */

/* 充电芯片 SY6974B 挂 I2C1 (README: GPIO40/39)。SDA/SCL 的对应关系未从
 * 原理图核实: init_charger() 会按两种顺序各探测一次, 命中哪种看日志,
 * 确认后可把这两个宏固化掉探测逻辑。 */
#define PIN_I2C1_SDA 40
#define PIN_I2C1_SCL 39
#define CHG_I2C_ADDR 0x6B

#define PCF8563_ADDR 0x51
#define SHT40_ADDR   0x44

#define SD_MOUNT_POINT "/sdcard"

static i2c_master_bus_handle_t s_bus;
static i2c_master_bus_handle_t s_bus1;
static i2c_master_dev_handle_t s_rtc;
static i2c_master_dev_handle_t s_sht;
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static sdmmc_card_t *s_sd_card;

#define BUZZER_FREQ_HZ 2700 /* 小尺寸无源蜂鸣器谐振点附近, 比 2 kHz 响 */
#define BUZZER_DUTY    512  /* 10-bit, 50% */
static bool s_buzzer_ok;

void board_buzzer_init(void)
{
    if (s_buzzer_ok) {
        return;
    }
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = BUZZER_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    esp_err_t err = ledc_timer_config(&timer);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "buzzer timer: %s", esp_err_to_name(err));
        return;
    }
    ledc_channel_config_t ch = {
        .gpio_num = PIN_BUZZER,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    err = ledc_channel_config(&ch);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "buzzer channel: %s", esp_err_to_name(err));
        return;
    }
    s_buzzer_ok = true;
}

void board_buzzer_beep(int count)
{
    if (!s_buzzer_ok || count <= 0) {
        return;
    }
    for (int i = 0; i < count; i++) {
        (void)ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, BUZZER_DUTY);
        (void)ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
        vTaskDelay(pdMS_TO_TICKS(60));
        /* ledc_stop 立即把输出拉低, 比 duty=0 更干脆 */
        (void)ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
        if (i + 1 < count) {
            vTaskDelay(pdMS_TO_TICKS(60));
        }
    }
}

/** SD_CS 空闲态: 拉高取消选卡。挂载失败/卸载后 SPI 驱动会把引脚交还,
 *  重新配成推挽输出, 保证刷屏时共用总线不被 SD 侧钳位。 */
static void sd_cs_idle(void)
{
    gpio_config_t io = {
        .pin_bit_mask = BIT64(PIN_SD_CS),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "sd cs gpio: %s", esp_err_to_name(err));
    }
    gpio_set_level(PIN_SD_CS, 1);
}

static inline int bcd2bin(uint8_t v)
{
    return (v >> 4) * 10 + (v & 0x0F);
}

static inline uint8_t bin2bcd(int v)
{
    return (uint8_t)((v / 10) << 4 | v % 10);
}

static void init_gpio(void)
{
    gpio_config_t io = {
        .pin_bit_mask = BIT64(PIN_KEY0) | BIT64(PIN_KEY_L) | BIT64(PIN_KEY_R),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "buttons gpio: %s", esp_err_to_name(err));
    }

    io.pin_bit_mask = BIT64(PIN_LED) | BIT64(PIN_BAT_EN);
    io.mode = GPIO_MODE_OUTPUT;
    io.pull_up_en = GPIO_PULLUP_DISABLE;
    err = gpio_config(&io);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "led/bat_en gpio: %s", esp_err_to_name(err));
    }
    gpio_set_level(PIN_LED, 1); /* 灭 */
    gpio_set_level(PIN_BAT_EN, 0);

    io.pin_bit_mask = BIT64(PIN_SD_EN) | BIT64(PIN_SD_CS);
    io.mode = GPIO_MODE_OUTPUT;
    io.pull_up_en = GPIO_PULLUP_DISABLE;
    err = gpio_config(&io);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sd_en/cs gpio: %s", esp_err_to_name(err));
    }
    gpio_set_level(PIN_SD_EN, 1); /* SD 槽上电, 避免半供电钳位共用 SPI 线 */
    gpio_set_level(PIN_SD_CS, 1); /* 不选卡 */
}

uint64_t board_button_wakeup_mask(void)
{
    return BIT64(PIN_KEY_L) | BIT64(PIN_KEY_R);
}

esp_err_t board_prepare_button_wakeup(void)
{
    const int pins[] = {PIN_KEY_L, PIN_KEY_R};
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        /* ext1 在深睡时仍要能读到上拉电平: 用 RTC IO 的上拉/下拉。
         * KEY0 的 ext0 已经让 RTC_PERIPH 保持供电, 这里不需要额外开电源域。 */
        ESP_RETURN_ON_ERROR(rtc_gpio_init(pins[i]), TAG, "rtc gpio init");
        ESP_RETURN_ON_ERROR(rtc_gpio_pulldown_dis(pins[i]), TAG, "rtc pull-down");
        ESP_RETURN_ON_ERROR(rtc_gpio_pullup_en(pins[i]), TAG, "rtc pull-up");
    }
    return ESP_OK;
}

static void init_i2c(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    /* 传感器/充电芯片缺失不应阻止刷屏: 全部降级为告警 */
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c bus: %s (sensors disabled)", esp_err_to_name(err));
        s_bus = NULL;
    }

    i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .scl_speed_hz = 100000,
    };
    if (s_bus) {
        dev.device_address = PCF8563_ADDR;
        err = i2c_master_bus_add_device(s_bus, &dev, &s_rtc);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "rtc: %s", esp_err_to_name(err));
        }
        dev.device_address = SHT40_ADDR;
        err = i2c_master_bus_add_device(s_bus, &dev, &s_sht);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "sht40: %s", esp_err_to_name(err));
        }
    }
}

/* ---------------- 充电芯片 (I2C1) ---------------- */

/** 建一次 I2C1 并探测 SY6974B; 失败删掉总线返回 false, 供换脚重试。
 *  charger_init() 失败路径会移除自己的设备句柄, 总线可安全删除。 */
static bool charger_try_bus(int sda, int scl)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_1,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&bus_cfg, &s_bus1) != ESP_OK) {
        s_bus1 = NULL;
        return false;
    }
    if (charger_init(s_bus1, CHG_I2C_ADDR) == ESP_OK) {
        return true;
    }
    i2c_del_master_bus(s_bus1);
    s_bus1 = NULL;
    return false;
}

static void init_charger(void)
{
    bool ok = charger_try_bus(PIN_I2C1_SDA, PIN_I2C1_SCL);
    if (!ok) {
        ok = charger_try_bus(PIN_I2C1_SCL, PIN_I2C1_SDA);
        if (ok) {
            ESP_LOGW(TAG, "charger I2C1 pins swapped (sda=%d scl=%d), 确认后固化", PIN_I2C1_SCL,
                     PIN_I2C1_SDA);
        }
    }
    if (!ok) {
        /* 芯片缺失不阻塞刷屏 (与 RTC/SHT40 同策略): 底栏退回电压估算电量 */
        ESP_LOGW(TAG, "sy6974b not found on I2C1 (GPIO40/39), charging status off");
        return;
    }
    /* 每次唤醒打印全部寄存器: 与 datasheet POR 表对拍; 插拔 USB 前后各看
     * 一次, 实测哪些配置被复位, 决定 charger_apply 何时接入唤醒流程。 */
    charger_dump();
}

static void init_adc(void)
{
    adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    esp_err_t err = adc_oneshot_new_unit(&unit, &s_adc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc unit: %s", esp_err_to_name(err));
        return;
    }

    adc_oneshot_chan_cfg_t chan = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    err = adc_oneshot_config_channel(s_adc, BAT_ADC_CHANNEL, &chan);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc chan: %s", esp_err_to_name(err));
        s_adc = NULL;
        return;
    }

    /* 曲线拟合只有部分芯片支持 (S3 支持, 经典 ESP32 只有 line fitting)。
     * 不支持或失败时退化为按量程线性换算, 电量显示够用。 */
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali = {
        .unit_id = ADC_UNIT_1,
        .chan = BAT_ADC_CHANNEL,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    if (adc_cali_create_scheme_curve_fitting(&cali, &s_cali) != ESP_OK) {
        s_cali = NULL;
    }
#endif
    if (!s_cali) {
        ESP_LOGW(TAG, "adc cali unavailable, raw conversion");
    }
}

esp_err_t board_init(void)
{
    /* 时区不在板级写死: NVS 就绪后由 settings_apply_tz() 统一设置 */
    init_gpio();
    init_i2c();
    init_charger();
    init_adc();
    board_buzzer_init(); /* app_main 会先调一次; 这里只做兜底, 已初始化则直接返回 */
    return ESP_OK;
}

esp_err_t board_sd_mount(void)
{
    if (s_sd_card) {
        return ESP_OK;
    }
    /* 卡座没有 card-detect 脚: 挂载成功就当作插了卡, 失败按无卡处理。
     * 绝不格式化: format_if_mount_failed=false, 保住用户卡里的数据。 */
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST; /* 与面板共用总线, 由 epd_init() 初始化 */
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = SPI2_HOST;
    slot.gpio_cs = PIN_SD_CS;
    esp_vfs_fat_sdmmc_mount_config_t mount = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };
    esp_err_t err = esp_vfs_fat_sdspi_mount(SD_MOUNT_POINT, &host, &slot, &mount, &s_sd_card);
    if (err != ESP_OK) {
        s_sd_card = NULL;
        sd_cs_idle(); /* 失败路径可能把 CS 留在低电平 */
        return err;
    }
    ESP_LOGI(TAG, "sd mounted: %.8s", s_sd_card->cid.name);
    return ESP_OK;
}

void board_sd_unmount(void)
{
    if (!s_sd_card) {
        return;
    }
    esp_err_t err = esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, s_sd_card);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "sd unmount: %s", esp_err_to_name(err));
    }
    s_sd_card = NULL;
    sd_cs_idle(); /* 总线还给面板前取消选卡 */
}

bool board_sd_space(uint64_t *free_bytes, uint64_t *total_bytes)
{
    if (!s_sd_card) {
        return false;
    }
    uint64_t total = 0;
    uint64_t free = 0;
    if (esp_vfs_fat_info(SD_MOUNT_POINT, &total, &free) != ESP_OK) {
        return false;
    }
    if (free_bytes) {
        *free_bytes = free;
    }
    if (total_bytes) {
        *total_bytes = total;
    }
    return true;
}

/* ---------------- 机身相册分区 (gallery) ---------------- */

/* FATFS + 磨损均衡挂在内部 flash 的 gallery 分区上: 与 SD 的 FATFS 同一套
 * POSIX 接口, 相册枚举/加载代码 (album_fs.c) 不用区分两处来源。
 * 每次挂载/卸载成对出现 (面板请求/唤醒探测), 配置模式退出走 esp_restart,
 * 不存在带着挂载进深睡的路径。 */
#define GALLERY_MOUNT_POINT     "/gallery"
#define GALLERY_PARTITION_LABEL "gallery"

static wl_handle_t s_gallery_wl = WL_INVALID_HANDLE;

esp_err_t board_gallery_mount(void)
{
    if (s_gallery_wl != WL_INVALID_HANDLE) {
        return ESP_OK;
    }
    /* 分区不含用户其他数据, 挂载失败 (首次使用/脏数据) 允许格式化重建 */
    esp_vfs_fat_mount_config_t mount = {
        .format_if_mount_failed = true,
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };
    esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl(GALLERY_MOUNT_POINT, GALLERY_PARTITION_LABEL,
                                                     &mount, &s_gallery_wl);
    if (err != ESP_OK) {
        s_gallery_wl = WL_INVALID_HANDLE;
        return err;
    }
    return ESP_OK;
}

void board_gallery_unmount(void)
{
    if (s_gallery_wl == WL_INVALID_HANDLE) {
        return;
    }
    esp_err_t err = esp_vfs_fat_spiflash_unmount_rw_wl(GALLERY_MOUNT_POINT, s_gallery_wl);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "gallery unmount: %s", esp_err_to_name(err));
    }
    s_gallery_wl = WL_INVALID_HANDLE;
}

bool board_gallery_space(uint64_t *free_bytes, uint64_t *total_bytes)
{
    if (s_gallery_wl == WL_INVALID_HANDLE) {
        return false;
    }
    uint64_t total = 0;
    uint64_t free = 0;
    if (esp_vfs_fat_info(GALLERY_MOUNT_POINT, &total, &free) != ESP_OK) {
        return false;
    }
    if (free_bytes) {
        *free_bytes = free;
    }
    if (total_bytes) {
        *total_bytes = total;
    }
    return true;
}

esp_err_t board_read_rtc(struct tm *out, bool *valid)
{
    if (!s_rtc) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t reg = 0x02;
    uint8_t b[7];
    esp_err_t err = i2c_master_transmit(s_rtc, &reg, 1, 100);
    if (err == ESP_OK) {
        err = i2c_master_receive(s_rtc, b, sizeof(b), 100);
    }
    if (err != ESP_OK) {
        return err;
    }
    if (out) {
        memset(out, 0, sizeof(*out));
        out->tm_sec = bcd2bin(b[0] & 0x7F);
        out->tm_min = bcd2bin(b[1] & 0x7F);
        out->tm_hour = bcd2bin(b[2] & 0x3F);
        out->tm_mday = bcd2bin(b[3] & 0x3F);
        out->tm_wday = b[4] & 0x07;
        out->tm_mon = bcd2bin(b[5] & 0x1F) - 1;
        out->tm_year = bcd2bin(b[6]) + 100; /* 2000..2099 */
        out->tm_isdst = 0;
    }
    if (valid) {
        *valid = !(b[0] & 0x80); /* VL: 备份电源不足 */
    }
    return ESP_OK;
}

esp_err_t board_write_rtc(const struct tm *tm)
{
    if (!s_rtc || !tm) {
        return ESP_ERR_INVALID_STATE;
    }
    /* 寄存器 0x02..0x08: 秒..年, BCD; 秒寄存器 bit7=VL, 写 0 表示时钟可信 */
    uint8_t buf[8];
    buf[0] = 0x02;
    buf[1] = bin2bcd(tm->tm_sec) & 0x7F;
    buf[2] = bin2bcd(tm->tm_min) & 0x7F;
    buf[3] = bin2bcd(tm->tm_hour) & 0x3F;
    buf[4] = bin2bcd(tm->tm_mday) & 0x3F;
    buf[5] = tm->tm_wday & 0x07;
    buf[6] = bin2bcd(tm->tm_mon + 1) & 0x1F;
    buf[7] = bin2bcd(tm->tm_year % 100);
    return i2c_master_transmit(s_rtc, buf, sizeof(buf), 100);
}

void board_set_system_time(const struct tm *tm)
{
    struct tm t = *tm;
    t.tm_isdst = 0;
    time_t secs = mktime(&t);
    if (secs > 0) {
        struct timeval tv = {.tv_sec = secs, .tv_usec = 0};
        settimeofday(&tv, NULL);
    }
}

esp_err_t board_read_th(float *temp_c, float *rh)
{
    if (!s_sht) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t cmd = 0xFD; /* 高精度测量 */
    esp_err_t err = i2c_master_transmit(s_sht, &cmd, 1, 100);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(10));

    uint8_t b[6];
    err = i2c_master_receive(s_sht, b, sizeof(b), 100);
    if (err != ESP_OK) {
        return err;
    }
    uint16_t raw_t = (uint16_t)((b[0] << 8) | b[1]);
    uint16_t raw_h = (uint16_t)((b[3] << 8) | b[4]);
    if (temp_c) {
        *temp_c = -45.0f + 175.0f * (float)raw_t / 65535.0f;
    }
    if (rh) {
        *rh = -6.0f + 125.0f * (float)raw_h / 65535.0f;
    }
    return ESP_OK;
}

int board_battery_mv(void)
{
    if (!s_adc) {
        return 0;
    }
    gpio_set_level(PIN_BAT_EN, 1);
    vTaskDelay(pdMS_TO_TICKS(10)); /* 分压稳定 */

    /* 16 次采样平均后再校准: 单次读数噪声几十 mV, 经 2 倍分压还原会直接
     * 抖动电量百分比。曲线拟合是单调映射, 先平均原始码再换算等价。 */
    long sum = 0;
    const int samples = 16;
    for (int i = 0; i < samples; i++) {
        int raw = 0;
        if (adc_oneshot_read(s_adc, BAT_ADC_CHANNEL, &raw) != ESP_OK) {
            gpio_set_level(PIN_BAT_EN, 0);
            return 0;
        }
        sum += raw;
    }
    const int raw_avg = (int)(sum / samples);
    int mv = 0;
    if (s_cali) {
        adc_cali_raw_to_voltage(s_cali, raw_avg, &mv);
    } else {
        mv = raw_avg * 3100 / 4095;
    }
    gpio_set_level(PIN_BAT_EN, 0);
    return mv * 2; /* 10k/10k 分压 */
}

int board_battery_pct(int mv)
{
    /* 电压 -> 电量: 用 Seeed reTerminal E 系列 ESPHome 示例的实测标定
     * (4.15V=100%, 3.96V=90%, ...)。本板没有库仑计, 只能估算; 分压电阻和
     * ADC 误差会让 4.2V 电芯读成 4.15V 左右, 按 4.2V 作 100% 会停在 94%。 */
    static const struct {
        int mv;
        int pct;
    } curve[] = {
        {4150, 100}, {3960, 90}, {3910, 80}, {3850, 70}, {3800, 60}, {3750, 50},
        {3680, 40},  {3580, 30}, {3490, 20}, {3410, 10}, {3300, 5},  {3270, 0},
    };
    if (mv >= curve[0].mv) {
        return 100;
    }
    for (size_t i = 1; i < sizeof(curve) / sizeof(curve[0]); i++) {
        if (mv >= curve[i].mv) {
            int dmv = curve[i - 1].mv - curve[i].mv;
            int dpct = curve[i - 1].pct - curve[i].pct;
            return curve[i].pct + ((mv - curve[i].mv) * dpct + dmv / 2) / dmv;
        }
    }
    return 0;
}

bool board_button_pressed(int idx)
{
    static const int pins[3] = {PIN_KEY0, PIN_KEY_L, PIN_KEY_R};
    if (idx < 0 || idx > 2) {
        return false;
    }
    return gpio_get_level(pins[idx]) == 0;
}

int board_button_gpio(int idx)
{
    static const int pins[3] = {PIN_KEY0, PIN_KEY_L, PIN_KEY_R};
    if (idx < 0 || idx > 2) {
        return -1;
    }
    return pins[idx];
}
