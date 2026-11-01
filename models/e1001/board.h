/**
 * @file board.h
 * @brief E1001 板级外设: RTC / 温湿度 / 电池 / 按键
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BOARD_BTN_KEY0  0 /* 刷新/唤醒, GPIO3 */
#define BOARD_BTN_LEFT  1 /* 丝印 KEY2, GPIO5 */
#define BOARD_BTN_RIGHT 2 /* 丝印 KEY1, GPIO4 */

/** 可作为深睡唤醒源的按键 (RTC GPIO) */
#define BOARD_WAKE_GPIO 3

/** 左/右键的 ext1 深睡唤醒掩码 (与 board_prepare_button_wakeup 配套) */
uint64_t board_button_wakeup_mask(void);

/** 进深睡前把左/右键切到 RTC 上拉, 供 ext1 ANY_LOW 唤醒使用。
 *  开机后 board_init() 会恢复为普通 GPIO 输入上拉。 */
esp_err_t board_prepare_button_wakeup(void);

esp_err_t board_init(void);

/** 挂载 microSD (FATFS, 挂载点 /sdcard)。
 *  与面板共用 SPI2, 必须在 epd_init() 之后调用。卡座没有 card-detect 脚,
 *  挂载成功即视为插卡; 未插卡或不是 FAT 文件系统时返回错误, 调用方按无卡降级。
 *  已挂载时重复调用直接返回 ESP_OK。 */
esp_err_t board_sd_mount(void);

/** 卸载 microSD 并把 SD_CS 拉高, 让出共用 SPI 总线。未挂载时无副作用。 */
void board_sd_unmount(void);

/** 已挂载 SD 的容量 (字节); 未挂载或查询失败返回 false。参数可为 NULL。 */
bool board_sd_space(uint64_t *free_bytes, uint64_t *total_bytes);

/** 挂载机身相册分区 (gallery, FATFS + 磨损均衡, 挂载点 /gallery)。
 *  分区是固件专用的 (面板上传的照片), 首次挂载/脏数据时自动格式化。
 *  走内部 flash, 不占面板的 SPI2, 无须与刷屏错峰。分区表里没有 gallery
 *  分区时返回 ESP_ERR_NOT_FOUND, 调用方按"无机身相册"降级。
 *  已挂载时重复调用直接返回 ESP_OK。 */
esp_err_t board_gallery_mount(void);

/** 卸载机身相册分区。未挂载时无副作用。 */
void board_gallery_unmount(void);

/** 已挂载机身相册分区的容量 (字节); 未挂载或查询失败返回 false。 */
bool board_gallery_space(uint64_t *free_bytes, uint64_t *total_bytes);

/** 读 PCF8563; valid=false 表示备份电池失效 (VL 置位), 时间不可信 */
esp_err_t board_read_rtc(struct tm *out, bool *valid);

/** 写 PCF8563 (SNTP 对时后回写, 清 VL 位)。 */
esp_err_t board_write_rtc(const struct tm *tm);

/** 以 RTC 时间设置系统时间 (时区由 settings_apply_tz 设置) */
void board_set_system_time(const struct tm *tm);

/** SHT40 温湿度; 失败返回错误, 调用方自己决定显示 "--" */
esp_err_t board_read_th(float *temp_c, float *rh);

/** 电池电压 (mV), 已按 1/2 分压还原 */
int board_battery_mv(void);

/** 由电压估电量百分比 (线性分段, 仅用于显示) */
int board_battery_pct(int mv);

bool board_button_pressed(int idx);

/** 按键 GPIO 编号 (app_main 用来分辨 ext1 唤醒来源: 单按左/右翻页)。
 *  idx 同 board_button_pressed: 0=KEY0 1=右 2=左; 越界返回 -1。 */
int board_button_gpio(int idx);

/** 初始化蜂鸣器 (LEDC)。app_main 在 board_init() 之前就调用它,
 *  让按键唤醒的第一声尽量早; 重复调用无副作用。 */
void board_buzzer_init(void);

/** 板载无源蜂鸣器 (GPIO45): 响 count 声短提示音, 阻塞到播完。
 *  只在按键唤醒等需要用户感知的场合调用, 定时唤醒不要响。 */
void board_buzzer_beep(int count);

#ifdef __cplusplus
}
#endif
