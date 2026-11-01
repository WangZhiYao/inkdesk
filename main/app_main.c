#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "board.h"
#include "album.h"
#include "calendar.h"
#include "canvas.h"
#include "charger.h"
#include "dns_hijack.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "epd.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_netif_sntp.h"
#include "layout.h"
#include "panel.h"
#include "portal.h"
#include "settings.h"
#include "todo.h"
#include "ui.h"
#include "weather.h"
#include "wifi_mgr.h"

static const char *TAG = "app";

_Static_assert(LAYOUT_W == PANEL_WIDTH && LAYOUT_H == PANEL_HEIGHT,
               "layout.h 与 panel.h 的分辨率不一致");

/* 帧缓冲 96 KB: 放在内部 RAM 供 SPI DMA 直接读取。深睡会丢掉它, 所以每次唤醒
 * 都要重新联网取数、整帧渲染 (面板 RAM 也在深睡时失效, 见 epd_end)。 */
static uint8_t s_fb[EPD_FB_BYTES(LAYOUT_W, LAYOUT_H)] __attribute__((aligned(4)));

/* 深睡唤醒周期 = 天气/整屏的自动刷新间隔 (默认值见 settings.h, 配置页可改) */
#define TEST_HOLD_MS 1000
/* 配网窗口: 无人连接且无请求 idle 后关闭, 另设硬上限; 低电量时两者都缩短.
 * 配网页没有心跳, 保持"没人就早点关"的短窗口. */
#define SETUP_IDLE_S     300
#define SETUP_CAP_S      900
#define SETUP_IDLE_LOW_S 120
#define SETUP_CAP_LOW_S  300

/* 配置面板窗口: 页面可见时每 30 s 打一次 /status (心跳+倒计时), 所以
 * "人在用"不会被 idle 关掉; 60 min 硬上限只兜底忘了关的标签页,
 * 低电量缩到 10 min. */
#define CFG_IDLE_S     300
#define CFG_CAP_S      3600
#define CFG_IDLE_LOW_S 120
#define CFG_CAP_LOW_S  600

/* 运行时刷新间隔 (分钟): 配置页写 NVS 后覆盖, 出厂默认见 settings.h */
static int s_refresh_min = SETTINGS_REFRESH_MIN_DEFAULT;
/* 相册切换间隔 (分钟, 面板可调; 未配置时跟随天气刷新间隔) */
static int s_album_min = SETTINGS_REFRESH_MIN_DEFAULT;
/* 系统时间是否可信 (RTC 或 SNTP): 夜间免刷依赖本地时间, 不可信时不启用 */
static bool s_clock_valid;

/* ---------------- 多页面 ---------------- */

/* 页面顺序: 0=主页 1=天气详情 2=相册。页面环大小是动态的: 本次唤醒 SD 里
 * 探测到照片 -> 3 页, 否则 2 页 (拔卡相册页即消失, 页码自动钳回主页)。 */
#define PAGE_BASE_COUNT 2
#define PAGE_WX         1
#define PAGE_ALBUM      2

/* 当前页与相册游标存在 RTC 慢速内存 (.rtc_noinit): 深睡存活、上电随机
 * -> magic 校验。翻页只发生在按键唤醒, 不写 NVS (无磨损); 掉电回主页、
 * 相册回第一张是合理默认。 */
typedef struct {
    uint32_t magic;
    int8_t page;
    int32_t ink; /* 相册游标: 上一张显示的照片下标, -1 = 尚未显示过 */
} page_rtcmem_t;
static page_rtcmem_t s_page_mem __attribute__((section(".rtc_noinit")));
#define PAGE_MAGIC 0x50414732 /* "PAG2" (PAG1 加了相册游标, 布局不兼容) */

/* 本次唤醒相册是否可用及实际加载目录 (probe 后有效): SD/机身两处照片,
 * 按面板的播放源设置选边 (自动 = SD 优先无卡退机身)。s_album_keep = 本次
 * 是翻页落到相册页, 显示保留上一张而不是前进到下一张。 */
static bool s_album_ok;
static const char *s_album_dir;
static bool s_album_keep;

static int page_ring_count(void)
{
    return PAGE_BASE_COUNT + (s_album_ok ? 1 : 0);
}

static int page_current(int count)
{
    if (s_page_mem.magic != PAGE_MAGIC || s_page_mem.page < 0 || s_page_mem.page >= count) {
        return 0;
    }
    return s_page_mem.page;
}

static void page_store(int page)
{
    /* 首次写入 (掉电后 magic 失效) 时把相册游标一并初始化: 否则 ink 字段
     * 还是上电随机值, 第一次翻进相册页会从随机的照片开始。 */
    const bool fresh = s_page_mem.magic != PAGE_MAGIC;
    s_page_mem.magic = PAGE_MAGIC;
    s_page_mem.page = (int8_t)page;
    if (fresh) {
        s_page_mem.ink = ALBUM_CURSOR_NONE;
    }
}

/* 相册游标: 与页码共用 magic (整块一起校验), 翻页不改写它 */
static int ink_current(void)
{
    if (s_page_mem.magic != PAGE_MAGIC || s_page_mem.ink < -1) {
        return ALBUM_CURSOR_NONE;
    }
    return s_page_mem.ink;
}

static void ink_store(int idx)
{
    s_page_mem.ink = idx;
}

static bool any_button(void)
{
    bool key0 = board_button_pressed(BOARD_BTN_KEY0);
    bool left = board_button_pressed(BOARD_BTN_LEFT);
    bool right = board_button_pressed(BOARD_BTN_RIGHT);
    ESP_LOGI(TAG, "buttons: key0=%d left=%d right=%d", key0, left, right);
    return key0 || left || right;
}

/** 进深睡前等按键松开, 避免 ext1 电平仍低导致立刻又醒 (最多等 3 s)。 */
static void wait_buttons_released(uint32_t timeout_ms)
{
    const int64_t start_us = esp_timer_get_time();
    while (esp_timer_get_time() - start_us < (int64_t)timeout_ms * 1000) {
        bool pressed = board_button_pressed(BOARD_BTN_KEY0) ||
                       board_button_pressed(BOARD_BTN_LEFT) ||
                       board_button_pressed(BOARD_BTN_RIGHT);
        if (!pressed) {
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

/** 冷启动时按住任意键 ≥1 s 进面板自检 (只验证面板通路, 不依赖字库/传感器)。
 *  任何唤醒 (EXT0/EXT1/timer) 都不算: 那次按键是叫醒设备干活, 不能被自检截走。 */
static bool test_mode_requested(void)
{
    if (esp_sleep_get_wakeup_causes() != 0) {
        return false;
    }
    if (!any_button()) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(TEST_HOLD_MS));
    return any_button();
}

/** 左/右 ext1 唤醒后最多等 2 s 让第二根手指落下; 两键都按住 1.5 s
 *  才进入配置模式。单按左/右只短暂唤醒, 不进面板/联网。 */
static bool config_mode_requested(void)
{
    if (!(esp_sleep_get_wakeup_causes() & (1u << ESP_SLEEP_WAKEUP_EXT1))) {
        return false;
    }
    const int64_t start_us = esp_timer_get_time();
    while (esp_timer_get_time() - start_us < 2000000) {
        bool left = board_button_pressed(BOARD_BTN_LEFT);
        bool right = board_button_pressed(BOARD_BTN_RIGHT);
        if (left && right) {
            vTaskDelay(pdMS_TO_TICKS(1500));
            return board_button_pressed(BOARD_BTN_LEFT) && board_button_pressed(BOARD_BTN_RIGHT);
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return false;
}

/** KEY0 (ext0) 唤醒后持续按住 >=1.5 s -> 本次唤醒直接进配网, 不试连旧凭据.
 *  换路由器/改 WiFi 名后的显式入口, 不必等 3 次失败兜底. 计时从检测处起算
 *  (确定性: 不随启动耗时漂移), 中途松开立即返回, 短按唤醒刷新不加延迟;
 *  冷启动按住 KEY0 走的是面板自检 (test_mode_requested), 互不冲突。 */
static bool provisioning_requested(void)
{
    if (!(esp_sleep_get_wakeup_causes() & (1u << ESP_SLEEP_WAKEUP_EXT0))) {
        return false;
    }
    const int64_t start_us = esp_timer_get_time();
    while (esp_timer_get_time() - start_us < 1500000) {
        if (!board_button_pressed(BOARD_BTN_KEY0)) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return board_button_pressed(BOARD_BTN_KEY0);
}

static void draw_test_pattern(canvas_t *c)
{
    const font_t *title = layout_font_title();
    const font_t *body = layout_font_body();

    cv_clear(c, 0); /* 白 */

    cv_text(c, 24, 16, "4 级灰阶测试 (上 -> 下: L0 L1 L2 L3)", title, 1);
    for (int i = 0; i < 4; i++) {
        int y = 64 + i * 92;
        cv_fill_level_rect(c, 24, y, c->w - 48, 80, i);
        /* 深色底用白字, 浅色底用黑字 */
        cv_text(c, 40, y + 28,
                i == 0   ? "L0"
                : i == 1 ? "L1"
                : i == 2 ? "L2"
                         : "L3",
                title, i < 2 ? 0 : 1);
    }
    cv_text(c, 24, 440, "若只看到黑白两档, 说明灰度模式未生效", body, 1);
}

static void panel_up(void)
{
    const epd_cfg_t *cfg = panel_config();
    esp_err_t err = epd_init(cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "epd_init failed: %s", esp_err_to_name(err));
        return;
    }
    err = epd_begin();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "epd_begin failed: %s (BUSY level=%d)", esp_err_to_name(err),
                 gpio_get_level(cfg->busy));
    } else {
        ESP_LOGI(TAG, "panel init ok");
    }
}

/** 刷一帧并让面板进入保持画面的深睡 */
static void show_and_park(canvas_t *c)
{
    esp_err_t err = epd_display(s_fb);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "refresh failed: %s", esp_err_to_name(err));
    }
    if (epd_end() != ESP_OK) {
        ESP_LOGW(TAG, "panel sleep failed");
    }
}

/** 同一上电周期内再刷一帧: 面板已深睡, 需先重走初始化 */
static void refresh_and_park(canvas_t *c)
{
    esp_err_t err = epd_begin();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "epd_begin failed: %s", esp_err_to_name(err));
        return;
    }
    show_and_park(c);
}

/** 进深睡; timer_wake=false 时只等按键 (无凭据的配网超时后用) */
static void go_to_sleep(bool timer_wake) __attribute__((noreturn));
static void go_to_sleep(bool timer_wake)
{
    wait_buttons_released(3000);
    esp_err_t err = board_prepare_button_wakeup();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "button wakeup prep: %s", esp_err_to_name(err));
    }
    err = esp_sleep_enable_ext0_wakeup(BOARD_WAKE_GPIO, 0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ext0 wakeup: %s", esp_err_to_name(err));
    }
    err = esp_sleep_enable_ext1_wakeup_io(board_button_wakeup_mask(), ESP_EXT1_WAKEUP_ANY_LOW);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ext1 wakeup: %s", esp_err_to_name(err));
    }

    bool arm_timer = timer_wake;
    uint64_t sleep_us = 0;
    if (arm_timer) {
        /* 相册页显示期间用相册间隔, 其余页沿用天气刷新间隔; 刷新计划对两者都生效 */
        const bool on_album = page_current(page_ring_count()) == PAGE_ALBUM && s_album_ok;
        const int interval_min = on_album ? s_album_min : s_refresh_min;
        sleep_us = (uint64_t)interval_min * 60ULL * 1000000ULL;
        sched_t sched;
        settings_schedule(&sched);
        if (sched.mode == SCHED_MODE_MANUAL) {
            arm_timer = false;
            ESP_LOGI(TAG, "schedule: manual mode, no timer wake");
        } else if (sched.mode == SCHED_MODE_WINDOWS && s_clock_valid) {
            const time_t now = time(NULL);
            struct tm local;
            localtime_r(&now, &local);
            const int now_s = local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec;
            const int secs = sched_next_wake_s(now_s, local.tm_wday, interval_min, &sched);
            if (secs < 0) {
                arm_timer = false; /* 两组窗口全空: 等同仅手动 */
                ESP_LOGI(TAG, "schedule: no window configured, no timer wake");
            } else {
                if (secs != interval_min * 60) {
                    ESP_LOGI(TAG, "schedule: sleep %d s to next window", secs);
                }
                sleep_us = (uint64_t)secs * 1000000ULL;
            }
        }
        /* 活跃时段但时钟不可信: 沿用普通间隔兜底 (与旧夜间免刷同样的保守策略) */
    }
    if (arm_timer) {
        ESP_LOGI(TAG, "sleeping %llu s (auto refresh)",
                 (unsigned long long)(sleep_us / 1000000ULL));
        err = esp_sleep_enable_timer_wakeup(sleep_us);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "timer wakeup: %s", esp_err_to_name(err));
        }
    } else {
        ESP_LOGI(TAG, "sleeping until button");
    }
    esp_deep_sleep_start();
}

/** SNTP 对时 (阻塞至多 timeout_s); 成功则回写 RTC 与 ui_state 的时间。 */
static bool sntp_sync(ui_state_t *st, int timeout_s)
{
    /* 服务器可在配置页改 (NVS "sys"/ntp), 默认 ntp.aliyun.com */
    char ntp[64];
    (void)settings_ntp_host(ntp, sizeof(ntp));
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(ntp);
    if (esp_netif_sntp_init(&cfg) != ESP_OK) {
        return false;
    }
    bool ok = esp_netif_sntp_sync_wait(timeout_s * 1000 / portTICK_PERIOD_MS) == ESP_OK;
    esp_netif_sntp_deinit();
    if (!ok) {
        ESP_LOGW(TAG, "sntp timeout");
        return false;
    }

    time_t t = time(NULL);
    struct tm local;
    localtime_r(&t, &local);
    if (board_write_rtc(&local) != ESP_OK) {
        ESP_LOGW(TAG, "rtc write failed, time not persisted");
    }
    st->now = local;
    st->time_valid = true;
    s_clock_valid = true;
    ESP_LOGI(TAG, "sntp ok, rtc updated");
    return true;
}

/** 读 RTC 并设置系统时间; RTC 不可信时用占位时间保证页面有时间轴 */
static void read_clock(struct tm *now, bool *valid)
{
    *valid = false;
    memset(now, 0, sizeof(*now));
    if (board_read_rtc(now, valid) != ESP_OK || !*valid) {
        ESP_LOGW(TAG, "RTC 不可信 (VL 置位), 显示占位时间");
        memset(now, 0, sizeof(*now));
        now->tm_year = 126; /* 2026-01-01 */
        now->tm_mday = 1;
        *valid = false;
    }
    board_set_system_time(now);
    s_clock_valid = *valid;
}

/** 采集底栏的 SD 部分: 插卡则挂载 FATFS 读剩余容量, 顺带探测 SD 相册目录
 *  里是否有照片, 读完立即卸载把共用 SPI 总线让给刷屏。必须在 panel_up()
 *  之后调用 (总线由 epd_init 建立)。album_ok 可为 NULL (不需要探测的场合)。 */
static void fill_sd_bar(ui_bar_t *bar, bool *album_ok)
{
    bar->sd_valid = false;
    bar->sd_free_bytes = 0;
    if (album_ok) {
        *album_ok = false;
    }
    esp_err_t err = board_sd_mount();
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "no sd card (%s)", esp_err_to_name(err));
        return;
    }
    uint64_t total = 0;
    if (board_sd_space(&bar->sd_free_bytes, &total)) {
        bar->sd_valid = true;
        if (album_ok) {
            *album_ok = album_dir_has_photos(ALBUM_DIR_SD);
        }
        ESP_LOGI(TAG, "sd free %llu / %llu bytes", (unsigned long long)bar->sd_free_bytes,
                 (unsigned long long)total);
    } else {
        ESP_LOGW(TAG, "sd capacity query failed");
    }
    board_sd_unmount();
}

/** 按面板的播放源设置解析本次唤醒的相册目录。机身 gallery 分区只在可能
 *  被用到时才挂载探测 (SD 优先/仅 SD 且 SD 有照片 -> 不必碰内部 flash),
 *  探测窗口与 SD 同样"挂载-查完即卸载"。两处都无照片返回 NULL。 */
static const char *resolve_album_dir(bool sd_photos)
{
    const album_play_t play = album_play_source();
    bool int_photos = false;
    const bool need_int = play == ALBUM_PLAY_INT || (play == ALBUM_PLAY_AUTO && !sd_photos);
    if (need_int && board_gallery_mount() == ESP_OK) {
        int_photos = album_dir_has_photos(ALBUM_DIR_INT);
        board_gallery_unmount();
    }
    ESP_LOGI(TAG, "album source %d: sd=%d int=%d", (int)play, sd_photos, int_photos);
    return album_play_dir(play, sd_photos, int_photos);
}

/** 采集本次唤醒的本地状态 (时间 / 温湿度 / 电量); SD 由 probe 提前探好传入 */
static void fill_state(ui_state_t *st, const struct tm *now, bool time_valid, const ui_bar_t *sd)
{
    st->now = *now;
    st->time_valid = time_valid;
    st->th_valid = board_read_th(&st->temp_c, &st->rh) == ESP_OK;
    st->battery_mv = board_battery_mv();
    st->bar = *sd;
    st->bar.battery_pct = board_battery_pct(st->battery_mv);
    /* 充电状态来自 SY6974B (I2C1, board_init 已探测): 读取失败时 chg_state
     * 保持 CHG_IDLE, 底栏退回纯电压估算电量, 不影响刷屏。 */
    charger_status_t chg = {0};
    if (charger_status(&chg) == ESP_OK) {
        st->bar.chg_state = chg.state;
    }
    ESP_LOGI(TAG, "battery %d mV, %d%%", st->battery_mv, st->bar.battery_pct);
    if (st->bar.chg_state != CHG_IDLE) {
        ESP_LOGI(TAG, "charging: state=%d vbus=%d flt=0x%x", (int)chg.state, (int)chg.vbus,
                 (unsigned)chg.faults);
    }
}

/** 用公历日期算农历与当前节气 (纯计算, 不依赖网络) */
static void fill_calendar(ui_state_t *st)
{
    if (!st->time_valid) {
        return;
    }
    const int y = st->now.tm_year + 1900;
    const int m = st->now.tm_mon + 1;
    const int d = st->now.tm_mday;

    lunar_date_t ld;
    if (lunar_from_solar(y, m, d, &ld)) {
        lunar_format(&ld, st->lunar, sizeof(st->lunar));
    }
    int term_day = 0;
    const char *term = solar_term_of_day_idx(y, m, d, &term_day);
    if (term) {
        snprintf(st->term, sizeof(st->term), "%s 第%d天", term, term_day);
    }
}

/** 连上 WiFi 后拉天气; 失败只置标志, 由页面显示提示。
 *  want_hourly 由目标页面决定: 只有天气详情页需要逐小时 (省 API 配额)。 */
static void fetch_weather(ui_state_t *st, bool want_hourly)
{
    weather_cfg_t wx;
    st->wx_configured = weather_cfg_load(&wx);
    if (!st->wx_configured) {
        ESP_LOGI(TAG, "weather not configured");
        return;
    }
    const weather_provider_t *wxp = weather_provider_get(wx.provider);
    strlcpy(st->wx_place, wx.location, sizeof(st->wx_place));
    ESP_LOGI(TAG, "weather provider=%s", wxp->name);
    st->wx_now_valid = wxp->fetch_current(&wx, &st->wx_now) == ESP_OK;
    if (st->wx_now_valid) {
        size_t days = 0;
        st->wx_daily_valid = wxp->fetch_daily(&wx, st->wx_days, WEATHER_DAYS_MAX, &days) == ESP_OK;
        st->wx_day_count = st->wx_daily_valid ? (int)days : 0;
        if (wxp->fetch_air) {
            st->air_valid = wxp->fetch_air(&wx, &st->air) == ESP_OK;
        }
        if (want_hourly && wxp->fetch_hourly) {
            size_t hours = 0;
            st->wx_hourly_valid =
                wxp->fetch_hourly(&wx, st->wx_hours, WEATHER_HOURLY_MAX, &hours) == ESP_OK;
            st->wx_hour_count = st->wx_hourly_valid ? (int)hours : 0;
            ESP_LOGI(TAG, "hourly=%s (%d)", st->wx_hourly_valid ? "ok" : "fail", st->wx_hour_count);
        }
    }
    ESP_LOGI(TAG, "weather now=%s daily=%s", st->wx_now_valid ? "ok" : "fail",
             st->wx_daily_valid ? "ok" : "fail");
}

/** 配网: 展示 AP → 等保存或超时 → 提示页 → 睡 */
static void run_provisioning(canvas_t *c, const ui_state_t *st) __attribute__((noreturn));
static void run_provisioning(canvas_t *c, const ui_state_t *st)
{
    /* 没人连着 AP 且没有 HTTP 请求 = 空闲; 硬上限兜住"连着但人走了" */
    const bool had_creds = wifi_mgr_has_credentials();
    const bool low_batt = st->battery_mv > 0 && st->bar.battery_pct < settings_low_batt_pct();
    const uint32_t idle_s = low_batt ? SETUP_IDLE_LOW_S : SETUP_IDLE_S;
    const uint32_t cap_s = low_batt ? SETUP_CAP_LOW_S : SETUP_CAP_S;

    page_provision(c, wifi_mgr_ap_name(), "192.168.4.1", &st->bar);
    show_and_park(c);

    const int64_t start_us = esp_timer_get_time();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (wifi_mgr_ap_client_count() == 0 && portal_idle_ms(idle_s * 1000)) {
            break;
        }
        if (esp_timer_get_time() - start_us >= (int64_t)cap_s * 1000000) {
            break;
        }
    }
    ESP_LOGI(TAG, "provisioning closed (idle %us / cap %us)", (unsigned)idle_s, (unsigned)cap_s);

    page_provision_closed(
        c, had_creds ? "长按 KEY0 重新配网；设备也会定时重连" : "按 KEY0 重新开启配网", &st->bar);
    refresh_and_park(c);
    /* 无凭据时定时唤醒没意义, 只留按键; 有凭据则继续定时重连 */
    go_to_sleep(had_creds);
}

/** 配置模式: STA 优先 (只起 HTTP), 连不上退 AP; 保存后重启, 超时回睡。 */
static void run_config_mode(canvas_t *c) __attribute__((noreturn));
static void run_config_mode(canvas_t *c)
{
    const int battery_mv = board_battery_mv();
    ui_bar_t bar = {.battery_pct = board_battery_pct(battery_mv)};
    fill_sd_bar(&bar, NULL); /* panel_up() 已建立共用 SPI 总线 */
    const bool low_batt = battery_mv > 0 && bar.battery_pct < settings_low_batt_pct();
    const uint32_t idle_s = low_batt ? CFG_IDLE_LOW_S : CFG_IDLE_S;
    const uint32_t cap_s = low_batt ? CFG_CAP_LOW_S : CFG_CAP_S;

    wifi_mgr_state_t ws = wifi_mgr_start_config();
    const bool ap_mode = (ws == WIFI_MGR_SETUP_AP);
    if (ws == WIFI_MGR_FAILED) {
        page_config_closed(c, "配置模式启动失败", &bar);
        show_and_park(c);
        go_to_sleep(wifi_mgr_has_credentials());
    }

    /* 门户先启动 (生成一次性访问令牌), URL 印到屏幕上; 顶栏状态 (模式/电量)
     * 须在 server 起来前写入, 首个请求即按此渲染 */
    settings_set_panel_status(ap_mode, battery_mv > 0 ? bar.battery_pct : -1);
    settings_set_session_window(idle_s, cap_s);
    if (settings_portal_start() != ESP_OK) {
        page_config_closed(c, "配置网页启动失败", &bar);
        show_and_park(c);
        go_to_sleep(wifi_mgr_has_credentials());
    }
    if (ap_mode && wifi_dns_hijack_start() != ESP_OK) {
        ESP_LOGW(TAG, "dns hijack start failed");
    }

    char url[48];
    if (ap_mode) {
        snprintf(url, sizeof(url), "http://192.168.4.1/?t=%s", settings_portal_token());
    } else {
        snprintf(url, sizeof(url), "http://%s/?t=%s", wifi_mgr_ip(), settings_portal_token());
    }

    const char *ssid = (ws == WIFI_MGR_CONNECTED) ? wifi_mgr_ssid() : NULL;
    page_config_mode(c, ap_mode ? wifi_mgr_ap_name() : NULL, ssid, url, &bar);
    show_and_park(c);

    ESP_LOGI(TAG, "config mode: %s url=%s", ap_mode ? "AP" : "STA", url);
    const int64_t start_us = esp_timer_get_time();
    /* 退出: 和进入一样, 长按 左+右 1.5 s。先要求两键松开过一次,
     * 避免进入配置模式时按住的双键被立刻当成退出。 */
    bool armed = false;
    int64_t both_since_us = 0;
    int64_t over_since_us = 0; /* 到点但上传还没写完: 最多再等 30 s */
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(20));
        const bool left = board_button_pressed(BOARD_BTN_LEFT);
        const bool right = board_button_pressed(BOARD_BTN_RIGHT);
        const int64_t now = esp_timer_get_time();

        if (!left && !right) {
            armed = true;
            both_since_us = 0;
        } else if (armed && left && right) {
            if (both_since_us == 0) {
                both_since_us = now;
            } else if (now - both_since_us >= 1500000 && !settings_album_busy()) {
                /* 正在写照片时先不退回: 下一轮 busy 清掉就退 (见下) */
                ESP_LOGI(TAG, "left+right exit config mode");
                board_buzzer_beep(2);
                break;
            }
        } else {
            both_since_us = 0;
        }

        /* 到点不立刻重启: 相册上传是 TMP -> 验长 -> rename, 从中间切断会
         * 留半截文件, 机身存储还可能被脏挂载触发格式化. 等这一张写完,
         * 最多 30 s (body 读超时 + 写卡都在这个量级内). */
        const bool idle_hit = wifi_mgr_ap_client_count() == 0 && settings_idle_ms(idle_s * 1000);
        const bool cap_hit = esp_timer_get_time() - start_us >= (int64_t)cap_s * 1000000;
        if (idle_hit || cap_hit) {
            if (settings_album_busy()) {
                if (over_since_us == 0) {
                    over_since_us = now;
                }
                if (now - over_since_us < 30 * 1000000) {
                    continue;
                }
                ESP_LOGW(TAG, "upload still busy after timeout grace");
            }
            break;
        }
        over_since_us = 0;
    }
    ESP_LOGI(TAG, "config mode closed (idle %us / cap %us)", (unsigned)idle_s, (unsigned)cap_s);

    /* 不画"配置已关闭"页: 等按键松开后重启, 走正常开机流程回到主页.
     * 不等松开就重启会被 test_mode_requested() 当成冷启动按住按键进自检. */
    wait_buttons_released(3000);
    ESP_LOGI(TAG, "restarting to home page");
    esp_restart();
}

void app_main(void)
{
    /* 最早的一步: 先把蜂鸣器配好并给按键一声提示音。放在传感器/NVS/RTC
     * 初始化之前, 把"按下到响"的软件延迟压到最小 (剩下的是启动本身)。 */
    const uint32_t causes = esp_sleep_get_wakeup_causes();
    board_buzzer_init();
    if (causes & ((1u << ESP_SLEEP_WAKEUP_EXT0) | (1u << ESP_SLEEP_WAKEUP_EXT1))) {
        board_buzzer_beep(1);
    }

    ESP_LOGI(TAG, "inkdesk boot, reset reason=%d (%s)", esp_reset_reason(), panel_name());

    if (board_init() != ESP_OK) {
        ESP_LOGE(TAG, "board_init failed");
    }
    if (wifi_mgr_nvs_init() != ESP_OK) {
        ESP_LOGW(TAG, "nvs init failed, using defaults");
    }
    /* 时区必须在第一次读 RTC / localtime 之前生效 */
    settings_apply_tz();
    s_refresh_min = settings_refresh_min(SETTINGS_REFRESH_MIN_DEFAULT);
    s_album_min = album_interval_min(s_refresh_min);

    struct tm now;
    bool rtc_ok;
    read_clock(&now, &rtc_ok);

    if (config_mode_requested()) {
        board_buzzer_beep(2);
        panel_up();
        canvas_t c;
        cv_init(&c, s_fb, epd_width(), epd_height());
        cv_clear(&c, 0);
        run_config_mode(&c);
    }

    panel_up();

    canvas_t c;
    cv_init(&c, s_fb, epd_width(), epd_height());
    cv_clear(&c, 0);

    /* SD 探测提前到翻页前: 相册是否可用决定本次唤醒的页面环 (2/3 页)。
     * 同一挂载窗口读容量 + 探 SD 照片目录; 机身存储按播放源设置决定
     * 要不要探测, fill_state 拿现成结果不重复挂卡。 */
    ui_bar_t sd_bar = {0};
    bool sd_photos = false;
    fill_sd_bar(&sd_bar, &sd_photos);
    s_album_dir = resolve_album_dir(sd_photos);
    s_album_ok = s_album_dir != NULL;
    ESP_LOGI(TAG, "album %s", s_album_ok ? "ready" : "off");

    if (causes & (1u << ESP_SLEEP_WAKEUP_EXT1)) {
        /* 不是双键长按 = 单按左/右: 翻页并走完整刷新 (联网取数 + 刷屏)。
         * 用 ext1 状态位分辨是哪颗键唤醒的; 两键同按的兜底走右侧 (向前翻)。 */
        const uint64_t wake_pins = esp_sleep_get_ext1_wakeup_status();
        const int gpio_left = board_button_gpio(BOARD_BTN_LEFT);
        const int gpio_right = board_button_gpio(BOARD_BTN_RIGHT);
        const int ring = page_ring_count();
        int page = page_current(ring);
        if (gpio_left >= 0 && (wake_pins & BIT64(gpio_left)) &&
            !(gpio_right >= 0 && (wake_pins & BIT64(gpio_right)))) {
            page = (page + ring - 1) % ring; /* 左 = 上一页 */
        } else {
            page = (page + 1) % ring; /* 右 = 下一页 */
        }
        page_store(page);
        s_album_keep = true; /* 翻页落到相册页 = 保留上一张, 不前进 */
        ESP_LOGI(TAG, "button page turn -> %d (ring %d)", page, ring);
    }

    if (test_mode_requested()) {
        /* 自检: 测试图 (边框/黑块/棋盘/文字) 刷一次, 检查几何与极性 */
        board_buzzer_beep(1);
        draw_test_pattern(&c);
        show_and_park(&c);
        go_to_sleep(true);
    }

    /* ui_state_t 已 ~2.5KB 且新增了 todo 列表, 放静态区避免压 app_main 栈 */
    static ui_state_t st = {0};
    fill_state(&st, &now, rtc_ok, &sd_bar);

    const bool force_prov = provisioning_requested();
    if (force_prov) {
        board_buzzer_beep(2);
        ESP_LOGI(TAG, "KEY0 held, forcing provisioning");
    }
    wifi_mgr_state_t ws = wifi_mgr_start(force_prov);

    if (ws == WIFI_MGR_PROVISIONING) {
        run_provisioning(&c, &st);
    }

    st.wifi_ok = (ws == WIFI_MGR_CONNECTED);
    const int page = page_current(page_ring_count());
    if (st.wifi_ok) {
        ESP_LOGI(TAG, "wifi connected, ip=%s rssi=%d", wifi_mgr_ip(), wifi_mgr_rssi());
        st.sntp_ok = sntp_sync(&st, 10);
        fetch_weather(&st, page == PAGE_WX);
    } else {
        ESP_LOGW(TAG, "wifi connect failed");
    }

    fill_calendar(&st);
    /* 待办从 NVS 读, 联网失败也照常显示 (面板页写入, 坏数据内部按空列表处理) */
    (void)todo_load(&st.todos);
    st.page_index = page;
    st.page_count = page_ring_count();

    /* 相册页: .ink 与帧缓冲同布局, 挂卡窗口里直拷进 s_fb (零转换)。
     * 换图只发生在"刷新" (定时唤醒 / KEY0 强刷): 游标 +1; 翻页进来保留
     * 上一张。KEY0 的语义就是手动触发刷新流程, 在相册页 = 立刻看下一张。 */
    bool album_shown = false;
    if (page == PAGE_ALBUM && s_album_ok) {
        const int cur = ink_current();
        const int want = s_album_keep ? (cur < 0 ? 0 : cur) : cur + 1;
        const bool from_int = strcmp(s_album_dir, ALBUM_DIR_INT) == 0;
        if (from_int) {
            board_gallery_mount();
        } else {
            board_sd_mount();
        }
        const int shown =
            album_load_index(s_album_dir, want, s_fb, sizeof(s_fb), epd_width(), epd_height());
        if (from_int) {
            board_gallery_unmount();
        } else {
            board_sd_unmount();
        }
        if (shown >= 0) {
            ink_store(shown);
            album_shown = true;
            ESP_LOGI(TAG, "album photo %d shown", shown);
        } else {
            ESP_LOGW(TAG, "album: no loadable photo");
        }
    }

    if (page == PAGE_ALBUM) {
        if (!album_shown) {
            page_album_empty(&c, &st, s_album_ok);
        }
    } else if (page == PAGE_WX) {
        page_wx(&c, &st);
    } else {
        page_today(&c, &st);
    }
    show_and_park(&c);
    go_to_sleep(true);
}
