/**
 * @file render_page.c
 * @brief 主机端渲染真实页面: 用固件同一份页面代码 + 字库, 输出 PGM。
 *
 * 用法: render_page <out.pgm> [font.bin] [page] [...]
 *   page = today (默认) | wx | wx_off | config_sta | config_ap | provision
 *          | album | album_bad | album_photo <file.ink>
 *   today 追加参数: [on|off] [sd|nosd] (on 默认有完整天气; off 降级界面)
 *   album 走 sd/nosd; album_photo 的第四参数是 .ink 文件路径
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "album.h"
#include "calendar.h"
#include "canvas.h"
#include "font.h"
#include "ui.h"

#define FB_BYTES (800 * 480 / 4)

static uint8_t s_fb[FB_BYTES];

/** .ink 直拷进帧缓冲 (与固件 album_load_index 的加载路径同布局) */
static bool load_ink(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    uint8_t hdr[ALBUM_INK_HDR_BYTES];
    int w = 0;
    int h = 0;
    const bool ok = fread(hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
                    album_ink_header_ok(hdr, sizeof(hdr), &w, &h) && w == 800 && h == 480 &&
                    fread(s_fb, 1, FB_BYTES, f) == FB_BYTES;
    fclose(f);
    return ok;
}

static uint8_t *read_file(const char *path, long *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    uint8_t *buf = malloc((size_t)n);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    *size = n;
    return buf;
}

static void demo_state(ui_state_t *st, bool online, bool sd)
{
    memset(st, 0, sizeof(*st));
    st->time_valid = true;
    st->now.tm_year = 126;
    st->now.tm_mon = 9;
    st->now.tm_mday = 31;
    st->now.tm_wday = 6;
    st->now.tm_hour = 14;
    st->now.tm_min = 5;
    st->temp_c = 23.4f;
    st->rh = 45;
    st->th_valid = true;
    st->battery_mv = 3870;
    st->bar.battery_pct = 82;
    /* 插卡示例: 28.4 GB 剩余 */
    st->bar.sd_valid = sd;
    st->bar.sd_free_bytes = sd ? 28ULL * 1024 * 1024 * 1024 + 4ULL * 1024 * 1024 * 1024 / 10 : 0;
    st->wifi_ok = online;
    st->sntp_ok = online;
    st->wx_configured = online;
    strcpy(st->wx_place, "杭州");

    lunar_date_t ld;
    if (lunar_from_solar(2026, 10, 31, &ld)) {
        lunar_format(&ld, st->lunar, sizeof(st->lunar));
    }
    int term_day = 0;
    const char *term = solar_term_of_day_idx(2026, 10, 31, &term_day);
    if (term) {
        snprintf(st->term, sizeof(st->term), "%s 第%d天", term, term_day);
    }

    /* 待办示例: 一条已完成 (实心框 + 删除线), 两条进行中 */
    st->todos.count = 3;
    strcpy(st->todos.items[0].text, "取快递（菜鸟驿站）");
    st->todos.items[1].done = true;
    strcpy(st->todos.items[1].text, "复核报价单");
    strcpy(st->todos.items[2].text, "预约牙医");

    if (!online) {
        return;
    }

    st->wx_now_valid = true;
    st->wx_daily_valid = true;
    st->wx_day_count = 3;
    strcpy(st->wx_now.condition, "多云");
    st->wx_now.temperature_c = 18;
    st->wx_now.feels_like_c = 17;
    st->wx_now.feels_valid = true;
    /* 详情页指标 (v1 current 可选字段) */
    st->wx_now.humidity_pct = 62;
    st->wx_now.humidity_valid = true;
    st->wx_now.wind_deg = 45;
    st->wx_now.wind_scale = 2;
    st->wx_now.wind_valid = true;
    st->wx_now.pressure_hpa = 1012;
    st->wx_now.pressure_valid = true;
    st->wx_now.vis_m = 24000;
    st->wx_now.vis_valid = true;
    st->wx_now.dew_c = 9;
    st->wx_now.dew_valid = true;
    st->wx_now.uv_index = 2;
    st->wx_now.uv_valid = true;
    st->wx_now.cloud_pct = 40;
    st->wx_now.cloud_valid = true;
    st->air_valid = true;
    st->air.aqi = 26;
    strcpy(st->air.category, "优");
    strcpy(st->air.primary_code, "pm2p5");
    st->air.primary_conc = 12.0f;
    st->air.primary_valid = true;

    /* 逐小时: 从 14 时起的 24 小时, 第 11 条 (00 时) 起跨午夜 */
    static const float hrs[24] = {17, 17, 16, 15, 14, 13, 12, 12, 11, 11, 11, 12,
                                  12, 13, 14, 15, 16, 17, 17, 18, 19, 19, 19, 19};
    static const int pops[24] = {0, 0, 5, 20, 35, 55, 60, 60, 45, 20, 10, 0,
                                 0, 0, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0};
    st->wx_hourly_valid = true;
    st->wx_hour_count = 24;
    for (int i = 0; i < 24; i++) {
        weather_hourly_t *h = &st->wx_hours[i];
        h->hour = (14 + i) % 24;
        h->next_day = i >= 10;
        h->temp_c = hrs[i];
        h->pop = pops[i];
        strcpy(h->condition, i >= 3 && i <= 9 ? "小雨" : "多云");
    }

    static const char *const cond[3] = {"多云", "晴", "小雨"};
    static const float hi[3] = {22, 24, 20};
    static const float lo[3] = {12, 13, 11};
    for (int i = 0; i < 3; i++) {
        strcpy(st->wx_days[i].condition, cond[i]);
        st->wx_days[i].high_c = hi[i];
        st->wx_days[i].low_c = lo[i];
        strcpy(st->wx_days[i].sunrise, "06:13");
        strcpy(st->wx_days[i].sunset, "17:12");
        st->wx_days[i].rain_chance = 10;
    }
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : "preview.pbm";
    const char *font = argc > 2 ? argv[2] : "components/gfx/fonts/font_cjk.bin";
    const char *page = argc > 3 ? argv[3] : "today";
    bool online = !(argc > 4 && strcmp(argv[4], "off") == 0);
    bool sd = !(argc > 5 && strcmp(argv[5], "nosd") == 0);

    long size = 0;
    uint8_t *blob = read_file(font, &size);
    if (!blob) {
        fprintf(stderr, "cannot read font: %s\n", font);
        return 1;
    }
    font_set_blob(blob, (size_t)size);

    canvas_t c;
    cv_init(&c, s_fb, 800, 480);

    ui_bar_t bar = {.battery_pct = 82,
                    .sd_valid = sd,
                    .sd_free_bytes =
                        sd ? 28ULL * 1024 * 1024 * 1024 + 4ULL * 1024 * 1024 * 1024 / 10 : 0};

    if (strcmp(page, "config_sta") == 0) {
        page_config_mode(&c, NULL, "Zhiyao-Home", "http://192.168.1.108/?t=9f4c2e77", &bar);
    } else if (strcmp(page, "config_ap") == 0) {
        page_config_mode(&c, "inkdesk-cfg-A1B2", NULL, "http://192.168.4.1/?t=3fa2b1c9", &bar);
    } else if (strcmp(page, "provision") == 0) {
        page_provision(&c, "inkdesk-3C7F", "192.168.4.1", &bar);
    } else if (strcmp(page, "album") == 0) {
        /* 空态: sd/nosd 区分 "卡里没有照片" 与 "未插卡" */
        ui_state_t st;
        demo_state(&st, online, sd);
        page_album_empty(&c, &st, false);
    } else if (strcmp(page, "album_bad") == 0) {
        ui_state_t st;
        demo_state(&st, online, true);
        page_album_empty(&c, &st, true);
    } else if (strcmp(page, "album_photo") == 0) {
        if (argc <= 4 || !load_ink(argv[4])) {
            fprintf(stderr, "album_photo: 无法加载 %s\n", argc > 4 ? argv[4] : "(缺 .ink 路径)");
            free(blob);
            return 1;
        }
    } else {
        ui_state_t st;
        demo_state(&st, online, sd);
        st.page_count = sd ? 3 : 2; /* 与固件 page_ring_count() 一致: 相册页仅在挂卡时出现 */
        if (strcmp(page, "wx") == 0) {
            st.page_index = 1;
            page_wx(&c, &st);
        } else if (strcmp(page, "wx_off") == 0) {
            st.page_index = 1;
            st.wx_hourly_valid = false; /* 逐小时不可用 -> 三日趋势降级 */
            st.wx_hour_count = 0;
            page_wx(&c, &st);
        } else {
            st.page_index = 0;
            page_today(&c, &st);
        }
    }

    FILE *f = fopen(out, "wb");
    if (!f) {
        fprintf(stderr, "cannot write: %s\n", out);
        free(blob);
        return 1;
    }
    /* 2bpp 4 级 -> PGM 灰度 */
    fprintf(f, "P5\n800 480\n255\n");
    static const uint8_t level_to_gray[4] = {0, 85, 170, 255};
    for (int y = 0; y < 480; y++) {
        for (int x = 0; x < 800; x++) {
            const uint8_t *row = s_fb + (size_t)y * (800 / 4);
            unsigned lvl = (row[x >> 2] >> ((3 - (x & 3)) * 2)) & 3u;
            fputc(level_to_gray[lvl], f);
        }
    }
    fclose(f);
    free(blob);
    printf("wrote %s\n", out);
    return 0;
}
