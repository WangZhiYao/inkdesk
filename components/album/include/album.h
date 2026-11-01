/**
 * @file album.h
 * @brief 电子相册: .ink 照片容器 (纯逻辑, 主机端可测) + SD 目录枚举加载 + 间隔配置。
 *
 * .ink v1 容器 (12 字节头 + 像素, 与 canvas/EPD 帧缓冲同布局, 设备零转换):
 *   [0..3]  magic "INK1"
 *   [4..5]  宽 u16 LE
 *   [6..7]  高 u16 LE
 *   [8]     flags (v1 = 0, 保留)
 *   [9..11] 保留 0
 *   [12..]  2bpp 像素, stride = ceil(w/4), 行内 MSB 先, 0=黑 1=深灰 2=浅灰 3=白
 *
 * 完整转换管线 (缩放/灰度/伽马/抖动) 的整数域规格见 docs/album.md,
 * 由 tools/albumgen (Python) 与面板页内转换器 (JS) 按 spec 实现。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** SD 卡照片目录 (挂载点 /sdcard 由板级决定) */
#define ALBUM_DIR_SD "/sdcard/photos"
/** 机身存储照片目录 (gallery 分区, 挂载点 /gallery 由板级决定) */
#define ALBUM_DIR_INT "/gallery/photos"

#define ALBUM_INK_HDR_BYTES 12
/** 相册游标初值: 尚未显示过 (首次落到相册页显示第 0 张) */
#define ALBUM_CURSOR_NONE (-1)

/* ---------------- 纯逻辑 (album.c, 主机端可测) ---------------- */

/** 12 字节头是否合法: magic/长度/宽高范围 (1..4096)。w/h 可为 NULL。 */
bool album_ink_header_ok(const uint8_t *buf, size_t len, int *w, int *h);

/** 2bpp 行字节数 (与 canvas stride 同口径) */
static inline int album_ink_stride(int w)
{
    return (w + 3) / 4;
}

/** 文件名是否是相册照片: 以 .ink 结尾 (不分大小写), 主名非空。 */
bool album_name_is_ink(const char *name);

/** 刷新型唤醒 (定时 / KEY0) 的下一张: cur=-1 -> 0, 环绕; count<=0 -> -1。 */
int album_cursor_next(int cur, int count);

/** 翻页落到相册页: 保留上次看到的 (cur<0 -> 0), 越界夹回范围; count<=0 -> -1。 */
int album_cursor_show(int cur, int count);

/** 播放源设置 (面板可配): 两处存储都有照片时相册页看哪边。 */
typedef enum {
    ALBUM_PLAY_AUTO = 0, /* SD 优先, 无卡/卡里没照片退到机身存储 */
    ALBUM_PLAY_SD   = 1, /* 仅 SD 卡 */
    ALBUM_PLAY_INT  = 2, /* 仅机身存储 */
} album_play_t;

/** 按播放源设置与两处可用性选出实际加载目录。
 *  指定的源不可用、或自动模式下两边都不可用时返回 NULL。 */
const char *album_play_dir(album_play_t src, bool sd_ok, bool int_ok);

/** .ink 整包 (头 + 像素) 展开为 8bpp 灰阶调色板 BMP, 供面板缩略图 <img> 直显。
 *  布局: 54B 文件/信息头 (top-down, 4 级灰调色板补齐 256 项) + w*h 行像素,
 *  行按 4 字节对齐。返回 BMP 总字节数; ink 头/长度非法返回 0;
 *  out 非空但 out_cap 不足同样返回 0 (不写越界); out 为 NULL 只算长度。 */
size_t album_ink_to_bmp(const uint8_t *ink, size_t ink_len, uint8_t *out, size_t out_cap);

/* ---------------- 目录枚举与加载 (album_fs.c, POSIX, 主机端可测) ---------------- */

/** 目录里是否存在至少一张照片 (opendir + 找到首个匹配即返回)。
 *  打不开目录/读目录失败返回 false。 */
bool album_dir_has_photos(const char *dir);

/** 目录里 NNNN.INK (主名恰好 4 位数字) 的最大序号 + 1, 与 tools/albumgen
 *  及面板上传的续编规则一致。空目录/打不开返回 1 (首次写入前先建目录);
 *  已编到 9999 返回 0 表示编满。 */
int album_next_number(const char *dir);

/** 按文件名字节序枚举目录照片, 逐个回调 cb(name, 字节数, ctx) (size 查询
 *  失败时为 0)。返回回调次数; 目录打不开返回 -1。 */
int album_list(const char *dir, void (*cb)(const char *name, size_t size, void *ctx), void *ctx);

/** 清掉面板上传留下的 NNNN.TMP (写到一半被重启, rename 没发生)。
 *  只认 4 位数字主名 + .tmp, 不碰用户文件; 返回删除个数, 目录打不开返回 -1。 */
int album_remove_tmp(const char *dir);

/** 排序后第 idx 张 (先取模) 起依次尝试加载, 跳过损坏文件 (最多试 count 张)。
 *  头校验/大小不符/读取失败都算损坏。成功把像素直拷进 fb (与帧缓冲同布局,
 *  零转换, fb_cap 须 >= stride*h) 并返回实际显示的下标 (调用方存回游标);
 *  目录打不开或全部失败返回 -1。 */
int album_load_index(const char *dir, int idx, uint8_t *fb, size_t fb_cap, int w, int h);

/* ---------------- 间隔配置 (album_nvs.c, NVS "album") ---------------- */

/** 相册切换间隔 (分钟): NVS 有效值 (1..1440), 否则 fallback。 */
int album_interval_min(int fallback_min);

esp_err_t album_save_interval_min(int min);

/** 播放源设置 (NVS "album"/play_src): 无效值/未配置返回 ALBUM_PLAY_AUTO。 */
album_play_t album_play_source(void);

esp_err_t album_save_play_source(album_play_t src);

#ifdef __cplusplus
}
#endif
