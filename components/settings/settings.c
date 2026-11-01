#include "settings.h"

#include <ctype.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"

#include "board.h"
#include "todo.h"
#include "weather.h"
#include "album.h"
#include "http_util.h"
#include "web_util.h"
#include "wifi_mgr.h"

#define SETTINGS_NVS_NS         "wx"
#define SETTINGS_NVS_REFRESH    "refresh_min"
#define SETTINGS_NVS_SCHED_MODE "sched_mode"
/* 时段键名: <wd|we><1..SCHED_WINDOWS_MAX>_start / _end。
 * 编号从 1 起且与旧版 wd1/wd2 同名, 老设备升级后不用迁移。 */
#define SETTINGS_WIN_KEY_LEN 16
#define SETTINGS_SYS_NS          "sys"
#define SETTINGS_SYS_TZ          "tz"
#define SETTINGS_SYS_NTP         "ntp"
#define SETTINGS_SYS_LOW_BATT    "low_batt"
#define SETTINGS_BODY_MAX        2048
/* /save_todo 的 body: 8 条 CJK urlencoded 约 2.1KB, 放一倍余量 */
#define TODO_BODY_MAX 4096

static const char *TAG = "settings";

/* 面板页模板 panel.html (同目录) 由 CMake EMBED_TXTFILES 嵌入 (NUL 结尾,
 * 符号名只取文件名)。页面结构全部在模板里, C 端只做 {{TOKEN}} 占位符
 * 替换: 值是转义后的配置数据, 不在 C 里拼 HTML 标记。
 *   HEAD_END 标记 -> 结果页复用的头部 (CSS + <main>) */
extern const uint8_t _binary_panel_html_start[];

#define HEAD_MARK "<!--HEAD_END-->"

static httpd_handle_t s_httpd;
static _Atomic uint32_t s_last_req_ms;

/* 配置窗口 (/status): app_main 按电量选好 idle/cap 传进来, portal_start 记起点.
 * 页面可见时每 30 s 打一次 /status, 既是倒计时来源, 也是"人还在"的心跳. */
static uint32_t s_session_idle_ms = 300u * 1000u;
static uint32_t s_session_cap_ms = 3600u * 1000u;
static uint32_t s_session_start_ms;
/* 相册上传进行中: 配置模式到点退出前等它写完 (见 settings_album_busy) */
static atomic_int s_album_busy;

/* 面板顶栏状态: app_main 在 portal 启动前写入 (见 settings_set_panel_status) */
static bool s_panel_ap;
static int s_panel_batt = -1;

void settings_set_panel_status(bool ap_mode, int battery_pct)
{
    s_panel_ap = ap_mode;
    s_panel_batt = battery_pct;
}

void settings_set_session_window(uint32_t idle_s, uint32_t cap_s)
{
    s_session_idle_ms = (idle_s ? idle_s : 300u) * 1000u;
    s_session_cap_ms = (cap_s ? cap_s : 3600u) * 1000u;
}

bool settings_album_busy(void)
{
    return atomic_load(&s_album_busy) != 0;
}

/* 一次性访问令牌: 每次进配置模式重新生成, 印在墨水屏的 URL 里。
 * STA 模式下门户暴露在整个局域网, 任何客户端都能 POST /save 改凭据;
 * 令牌只有物理看得见屏幕的人知道, 把"在网"与"能配置"分开。
 * 8 个十六进制字符 (32 bit), 对几分钟窗口的局域网设备足够。
 * 经 URL 查询串传递 (?t=xxxx), 表单 action 由模板注入同一令牌。 */
static char s_token[9];

/* 空闲打点 / 字符串发送 / body 读取 (含超时上限) 统一在 http_util.h */

const char *settings_portal_token(void)
{
    return s_token;
}

/* 恒定时间比较: 两个缓冲都按固定长度读, 不因提前退出泄露前缀匹配度 */
static bool token_equal(const char *got)
{
    unsigned diff = 0;
    for (size_t i = 0; i < sizeof(s_token); i++) {
        diff |= (unsigned char)got[i] ^ (unsigned char)s_token[i];
    }
    return diff == 0;
}

/** 校验请求 URL 查询串里的 ?t= 令牌; 未带或不匹配返回 false。 */
static bool token_ok(httpd_req_t *req)
{
    char query[48] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        return false;
    }
    char t[16] = {0};
    if (httpd_query_key_value(query, "t", t, sizeof(t)) != ESP_OK) {
        return false;
    }
    return token_equal(t);
}

static void trim(char *s)
{
    char *p = s;
    while (*p && isspace((unsigned char)*p)) {
        p++;
    }
    if (p != s) {
        memmove(s, p, strlen(p) + 1);
    }
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) {
        s[--n] = '\0';
    }
}

/* ---------------- 模板渲染 ---------------- */

/** 模板变量: panel.html 里的 {{name}} 替换为 value. */
typedef struct {
    const char *name;  /* token 名, 不含花括号 */
    const char *value; /* 替换值; NULL = 未知 token, 原样保留 */
} tpl_var_t;

/** 流式发送模板片段 [p, end): 静态部分原样发, {{TOKEN}} 查表替换.
 *  未知 token 原样发出并记日志, 页面不至于白屏。 */
static esp_err_t send_tpl(httpd_req_t *req, const char *p, const char *end, const tpl_var_t *vars,
                          size_t nvars)
{
    while (p < end) {
        const char *open = NULL;
        for (const char *q = p; q + 1 < end; q++) {
            if (q[0] == '{' && q[1] == '{') {
                open = q;
                break;
            }
        }
        if (!open) {
            return httpd_resp_send_chunk(req, p, end - p);
        }
        if (open > p) {
            ESP_RETURN_ON_ERROR(httpd_resp_send_chunk(req, p, open - p), TAG, "tpl text");
        }
        const char *name = open + 2;
        const char *close = NULL;
        for (const char *q = name; q + 1 < end; q++) {
            if (q[0] == '}' && q[1] == '}') {
                close = q;
                break;
            }
        }
        if (!close) {
            /* 没有配对的右花括号: 剩余的不是 token, 原样收尾 */
            return httpd_resp_send_chunk(req, open, end - open);
        }
        const size_t nlen = (size_t)(close - name);
        const tpl_var_t *hit = NULL;
        for (size_t i = 0; i < nvars; i++) {
            if (strlen(vars[i].name) == nlen && memcmp(vars[i].name, name, nlen) == 0) {
                hit = &vars[i];
                break;
            }
        }
        if (hit && hit->value) {
            if (hit->value[0]) {
                ESP_RETURN_ON_ERROR(httpd_send_str(req, hit->value), TAG, "tpl var");
            }
        } else {
            ESP_LOGW(TAG, "panel.html unknown token %.*s", (int)nlen, name);
            ESP_RETURN_ON_ERROR(httpd_resp_send_chunk(req, open, close + 2 - open), TAG, "tpl raw");
        }
        p = close + 2;
    }
    return ESP_OK;
}

/* ---------------- 结果页 ---------------- */

/** 结果页: 模板头 + 一行消息 + 回面板的链接.
 *  **只能用在 token_ok() 通过的请求上**: 链接里的 ?t= 是有效令牌,
 *  未鉴权路径请用 page_forbidden() (它不碰模板, 也不回显令牌). */
static esp_err_t page_result(httpd_req_t *req, const char *title, const char *text, bool is_error)
{
    const char *html = (const char *)_binary_panel_html_start;
    const char *mark = strstr(html, HEAD_MARK);
    if (!mark) {
        ESP_LOGE(TAG, "panel.html missing HEAD_END marker");
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, NULL);
    }

    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    ESP_RETURN_ON_ERROR(httpd_resp_send_chunk(req, html, mark - html), TAG, "head");

    /* 仅消息正文是动态拼的 (标题/文案来自各保存分支), 样式都在模板里 */
    char escaped[256];
    web_html_escape(text ? text : "", escaped, sizeof(escaped));
    char body[512];
    snprintf(body, sizeof(body),
             "<div class=\"msg\"><h1>%s</h1><p class=\"%s\">%s</p>"
             "<p><a href=\"/?t=%s\">%s</a></p></div>",
             title, is_error ? "err" : "", escaped, s_token, is_error ? "返回修改" : "返回");
    ESP_RETURN_ON_ERROR(httpd_send_str(req, body), TAG, "msg");
    ESP_RETURN_ON_ERROR(httpd_send_str(req, "</main></body></html>"), TAG, "tail");
    return httpd_resp_send_chunk(req, NULL, 0);
}

/** 令牌缺失/不匹配: 403 + 指引回屏幕地址.
 *  独立发给一份不带模板的精简页: 模板里有 {{TOKEN}}, 结果页的"返回"链接也
 *  带 s_token —— 未鉴权的请求拿到它们就等于拿到了令牌 ("只有看得见屏幕的
 *  人知道地址" 的前提不成立). 这里既不发模板也不发任何链接. */
static esp_err_t page_forbidden(httpd_req_t *req)
{
    static const char page[] =
        "<!DOCTYPE html>\n"
        "<html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>访问被拒绝</title><style>"
        "body{margin:0;min-height:100vh;display:grid;place-items:center;"
        "background:#e5e8e6;color:#0e1112;-webkit-text-size-adjust:100%;"
        "font:14px/1.7 -apple-system,BlinkMacSystemFont,\"Segoe UI\","
        "\"Noto Sans SC\",\"PingFang SC\",\"Microsoft YaHei\",sans-serif}"
        ".msg{max-width:22em;padding:28px;text-align:center}"
        "h1{margin:0 0 10px;font-size:21px;letter-spacing:-.2px}"
        "p{margin:0;color:#5f6765;font-size:13px}"
        "</style></head><body><main><div class=\"msg\">"
        "<h1>访问被拒绝</h1>"
        "<p>链接不正确或已过期。请使用设备屏幕上显示的完整地址；"
        "地址丢了的话，长按左 + 右重新进入配置模式再扫一次二维码。</p>"
        "</div></main></body></html>";
    httpd_resp_set_status(req, "403 Forbidden");
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, page, sizeof(page) - 1);
}

/* ---------------- 首页表单 ---------------- */

/** 时区偏移 (分钟) -> "UTC+08:00" / "UTC-05:30" */
static void tz_label(int minutes, char *out, size_t cap)
{
    const char sign = minutes < 0 ? '-' : '+';
    const int a = minutes < 0 ? -minutes : minutes;
    snprintf(out, cap, "UTC%c%02d:%02d", sign, a / 60, a % 60);
}

/** API Key 预览: 首尾各留几个字符, 中间打码; 太短的整个打码. */
static void mask_secret(const char *s, char *out, size_t cap)
{
    const size_t len = strlen(s);
    if (len >= 12) {
        snprintf(out, cap, "%.4s****%.4s", s, s + len - 4);
    } else if (len >= 8) {
        snprintf(out, cap, "%.2s****%.2s", s, s + len - 2);
    } else {
        snprintf(out, cap, "******");
    }
}

/** provider 显示名 -> JSON 字符串内容: 引号/反斜杠转义, 控制字符丢弃.
 *  结果还要原样放进单引号 HTML 属性 (data-providers='...'), 因此
 *  ' < > & 一律转成 \\uXXXX, 在 JSON 与 HTML 属性里都安全。 */
static size_t label_json(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    for (const char *p = in; *p && o + 7 < cap; p++) {
        const char *rep = NULL;
        switch (*p) {
        case '"':
            rep = "\\\"";
            break;
        case '\\':
            rep = "\\\\";
            break;
        case '\'':
            rep = "\\u0027";
            break;
        case '<':
            rep = "\\u003c";
            break;
        case '>':
            rep = "\\u003e";
            break;
        case '&':
            rep = "\\u0026";
            break;
        }
        if (rep) {
            const size_t rl = strlen(rep);
            if (o + rl >= cap) {
                break;
            }
            memcpy(out + o, rep, rl);
            o += rl;
        } else if ((unsigned char)*p >= 0x20) {
            out[o++] = *p;
        }
    }
    out[o] = '\0';
    return o;
}

/** provider 注册表 -> JSON 数组 [{"v":0,"t":"和风天气"},...], 经模板的
 *  PROVIDERS token 注入页面, 由页面脚本生成"天气数据源"下拉框选项。
 *  放不下时输出 [], 页面退回"当前值"单选项。 */
static void providers_json(char *out, size_t cap)
{
    size_t n = (size_t)snprintf(out, cap, "[");
    bool full = false;
    const size_t count = weather_provider_count();
    for (size_t i = 0; i < count && !full; i++) {
        const weather_provider_t *p = weather_provider_get((int)i);
        if (!p) {
            continue;
        }
        char label[96];
        label_json(p->label ? p->label : p->name, label, sizeof(label));
        int w = snprintf(out + n, cap - n, "%s{\"v\":%d,\"t\":\"%s\"}", n > 1 ? "," : "", (int)i,
                         label);
        if (w < 0 || n + (size_t)w >= cap - 1) {
            full = true;
            break;
        }
        n += (size_t)w;
    }
    if (full) {
        ESP_LOGW(TAG, "providers json truncated");
        snprintf(out, cap, "[]");
    } else {
        snprintf(out + n, cap - n, "]");
    }
}

/** 一组时段 -> JSON 数组 [[start_min,end_min],…] (只含已配置槽位)。
 *  放不下时输出空数组: 页面脚本按"没配时段"处理, 不会拿到半截数据。 */
static void win_list_json(char *out, size_t cap, const sched_window_t *wins)
{
    size_t n = 0;
    bool first = true;
    out[0] = '\0';
    for (int i = 0; i < SCHED_WINDOWS_MAX; i++) {
        if (!wins[i].set) {
            continue;
        }
        const int w = snprintf(out + n, cap - n, "%s[%d,%d]", first ? "" : ",", wins[i].start_min,
                               wins[i].end_min);
        if (w < 0 || (size_t)w >= cap - n) {
            out[0] = '\0';
            return;
        }
        n += (size_t)w;
        first = false;
    }
}

/** 刷新计划 -> {"max":N,"wd":[[..],..],"we":[[..],..]}, 经 WINS token 注入页面,
 *  由页面脚本生成可增删的时段行 (C 端只给数据, 不拼 HTML)。 */
static void wins_json(char *out, size_t cap, const sched_t *s)
{
    char wd[160];
    char we[160];
    win_list_json(wd, sizeof(wd), s->weekday);
    win_list_json(we, sizeof(we), s->weekend);
    snprintf(out, cap, "{\"max\":%d,\"wd\":[%s],\"we\":[%s]}", SCHED_WINDOWS_MAX, wd, we);
}

static esp_err_t page_root(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    if (!token_ok(req)) {
        return page_forbidden(req);
    }
    ESP_LOGI(TAG, "GET %s", req->uri);

    weather_cfg_t cfg;
    (void)weather_cfg_load(&cfg); /* Key 为空时也返回 NVS/默认值里的其他字段 */
    if (!weather_provider_get(cfg.provider)) {
        cfg.provider = WEATHER_PROVIDER_DEFAULT; /* NVS 里 provider 损坏时自愈 */
    }
    const bool key_set = cfg.api_key[0] != '\0';

    /* Key 只露首尾: 认得出是哪把, 又看不到整串. 提交时若和当前掩码一致
     * 就当作"没改", 见 page_save。 */
    static char key_val[96];
    key_val[0] = '\0';
    if (key_set) {
        char masked[16];
        mask_secret(cfg.api_key, masked, sizeof(masked));
        web_html_escape(masked, key_val, sizeof(key_val));
    }

    char host_val[64 * 6];
    char lat_val[64 * 6];
    char lon_val[64 * 6];
    char place_val[32 * 6];
    char ntp_val[64 * 6];
    web_html_escape(cfg.api_host, host_val, sizeof(host_val));
    web_html_escape(cfg.latitude, lat_val, sizeof(lat_val));
    web_html_escape(cfg.longitude, lon_val, sizeof(lon_val));
    web_html_escape(cfg.location, place_val, sizeof(place_val));

    /* 数据源下拉框: 选项列表 (JSON 数据) 交给页面脚本生成,
     * 只有一个实现时整块字段隐藏 (PROV_HIDE)。 */
    static char providers[512];
    providers_json(providers, sizeof(providers));
    char prov_id[8];
    char prov_label[96];
    const weather_provider_t *prov = weather_provider_get(cfg.provider);
    snprintf(prov_id, sizeof(prov_id), "%d", cfg.provider);
    web_html_escape(prov ? (prov->label ? prov->label : prov->name) : "", prov_label,
                    sizeof(prov_label));

    /* 刷新计划: 模式下拉框的 selected 标记 + 时段表 (JSON 交给页面脚本渲染)。
     * 用指针而不是 char [8] 拷贝: "selected" 是 8 个字符, 8 字节的缓冲
     * 会被 strlcpy 截成 "selecte", 属性失效后下拉框永远回落到第一项。 */
    sched_t sched;
    settings_schedule(&sched);
    const char *sm0 = "";
    const char *sm1 = "";
    const char *sm2 = "";
    if (sched.mode == SCHED_MODE_ALWAYS) {
        sm0 = "selected";
    } else if (sched.mode == SCHED_MODE_WINDOWS) {
        sm1 = "selected";
    } else {
        sm2 = "selected";
    }
    static char wins_val[384];
    wins_json(wins_val, sizeof(wins_val), &sched);
    char wins_max_s[8];
    snprintf(wins_max_s, sizeof(wins_max_s), "%d", SCHED_WINDOWS_MAX);

    char refresh_s[8];
    char album_refresh_s[8];
    char album_source_s[8];
    char tz_s[8];
    char tz_min_s[8];
    char tz_max_s[8];
    char tz_lab[16];
    char low_s[8];
    char low_min_s[8];
    char low_max_s[8];
    char todo_rows[8];
    char todo_bytes[8];
    /* 当前 WiFi SSID (wifi_mgr 本次开机的连接目标, 即 NVS 里存的那个);
     * 没凭据时为空串, 供"网络"分区预填 */
    static char wifi_ssid_val[33 * 6];
    web_html_escape(wifi_mgr_ssid(), wifi_ssid_val, sizeof(wifi_ssid_val));
    snprintf(refresh_s, sizeof(refresh_s), "%d",
             settings_refresh_min(SETTINGS_REFRESH_MIN_DEFAULT));
    snprintf(album_refresh_s, sizeof(album_refresh_s), "%d",
             album_interval_min(settings_refresh_min(SETTINGS_REFRESH_MIN_DEFAULT)));
    snprintf(album_source_s, sizeof(album_source_s), "%d", (int)album_play_source());
    const int tz = settings_tz_offset_min();
    snprintf(tz_s, sizeof(tz_s), "%d", tz);
    tz_label(tz, tz_lab, sizeof(tz_lab));
    snprintf(tz_min_s, sizeof(tz_min_s), "%d", SETTINGS_TZ_MIN_MIN);
    snprintf(tz_max_s, sizeof(tz_max_s), "%d", SETTINGS_TZ_MAX_MIN);
    snprintf(low_s, sizeof(low_s), "%d", settings_low_batt_pct());
    snprintf(low_min_s, sizeof(low_min_s), "%d", SETTINGS_LOW_BATT_MIN);
    snprintf(low_max_s, sizeof(low_max_s), "%d", SETTINGS_LOW_BATT_MAX);
    /* 待办行编辑器的上限 (与 todo.h 的宏同源, 交给页面脚本用) */
    snprintf(todo_rows, sizeof(todo_rows), "%d", TODO_ITEMS_MAX);
    snprintf(todo_bytes, sizeof(todo_bytes), "%d", TODO_TEXT_MAX - 1);

    char ntp[64];
    (void)settings_ntp_host(ntp, sizeof(ntp));
    web_html_escape(ntp, ntp_val, sizeof(ntp_val));

    /* 待办 textarea 内容。缓冲用 static: httpd 单 worker 顺序执行 handler,
     * 且转义最坏 x6 (8 条 x 84 字节 -> 703 x 6) */
    static todo_list_t todos;
    static char todo_text[768];
    static char todo_val[4608];
    (void)todo_load(&todos); /* 坏数据时内部已按空列表处理 */
    todo_format_text(&todos, todo_text, sizeof(todo_text));
    web_html_escape(todo_text, todo_val, sizeof(todo_val));

    /* 待办保存成功后的横幅: 302 回来带 ?t=..&todo=saved
     * (令牌校验已在入口完成, 这里只看 todo 参数) */
    char query[48];
    char todo_flag[16] = {0};
    const bool todo_saved =
        httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "todo", todo_flag, sizeof(todo_flag)) == ESP_OK &&
        strcmp(todo_flag, "saved") == 0;

    /* 顶栏状态胶囊: 连接方式 + 电量 (AP 名/IP 理论可控, 照例转义) */
    char mode_raw[48];
    static char mode_val[48 * 6];
    if (s_panel_ap) {
        snprintf(mode_raw, sizeof(mode_raw), "热点 · %s", wifi_mgr_ap_name());
    } else {
        snprintf(mode_raw, sizeof(mode_raw), "已联网 · %s", wifi_mgr_ip());
    }
    web_html_escape(mode_raw, mode_val, sizeof(mode_val));
    char batt_val[24];
    if (s_panel_batt >= 0) {
        snprintf(batt_val, sizeof(batt_val), "电量 %d%%", s_panel_batt);
    } else {
        snprintf(batt_val, sizeof(batt_val), "电量 --");
    }

    const tpl_var_t vars[] = {
        {"BANNER", todo_saved ? "" : "hidden"},
        {"MODE", mode_val},
        {"BATT", batt_val},
        {"TODOS", todo_val},
        {"TODO_ROWS", todo_rows},
        {"TODO_BYTES", todo_bytes},
        {"KEY", key_val},
        {"KEY_PH", key_set ? "留空保持不变" : "输入 API Key；留空则禁用天气"},
        {"HOST", host_val},
        {"LAT", lat_val},
        {"LON", lon_val},
        {"PLACE", place_val},
        {"PROV_HIDE", weather_provider_count() > 1 ? "" : "hidden"},
        {"PROVIDERS", providers},
        {"PROVIDER", prov_id},
        {"PROVIDER_LABEL", prov_label},
        {"REFRESH", refresh_s},
        {"ALBUM_REFRESH", album_refresh_s},
        {"ALBUM_SOURCE", album_source_s},
        {"SM0", sm0},
        {"SM1", sm1},
        {"SM2", sm2},
        {"WINS", wins_val},
        {"WINS_MAX", wins_max_s},
        {"TZ", tz_s},
        {"TZ_LABEL", tz_lab},
        {"TZ_MIN", tz_min_s},
        {"TZ_MAX", tz_max_s},
        {"NTP", ntp_val},
        {"LOW", low_s},
        {"LOW_MIN", low_min_s},
        {"LOW_MAX", low_max_s},
        {"WIFI_SSID", wifi_ssid_val},
        /* 表单 action 用 (?t={{TOKEN}}): 纯十六进制, 属性里无需转义 */
        {"TOKEN", s_token},
    };

    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const char *html = (const char *)_binary_panel_html_start;
    esp_err_t err = send_tpl(req, html, html + strlen(html), vars, sizeof(vars) / sizeof(vars[0]));
    if (err == ESP_OK) {
        err = httpd_resp_send_chunk(req, NULL, 0);
    }
    return err;
}

/* ---------------- 保存 ---------------- */

static void schedule_reboot(uint32_t delay_ms);

/** "HH:MM" -> 当天分钟数; 不接受多余字符/越界. */
static bool parse_hhmm(const char *s, int *minutes)
{
    int h = 0;
    int m = 0;
    char extra = 0;
    if (!s || sscanf(s, "%d:%d%c", &h, &m, &extra) != 2) {
        return false;
    }
    if (h < 0 || h > 23 || m < 0 || m > 59) {
        return false;
    }
    *minutes = h * 60 + m;
    return true;
}

/** NVS / 表单里的时段键名: <prefix><idx>_start 或 _end, idx 从 1 起。 */
static void win_key(char *out, size_t cap, const char *prefix, int idx, bool start)
{
    snprintf(out, cap, "%s%d_%s", prefix, idx, start ? "start" : "end");
}

/** 解析一个窗口槽位 (start/end 一对 HH:MM 字段)。
 *  返回 1 = 已设置, 0 = 留空未设置, -1 = 不合法 (*msg 给提示)。 */
static int parse_sched_window(const char *body, const char *start_name, const char *end_name,
                              sched_window_t *w, const char **msg)
{
    char start_s[16] = {0};
    char end_s[16] = {0};
    const int start_len = web_form_field(body, start_name, start_s, sizeof(start_s));
    const int end_len = web_form_field(body, end_name, end_s, sizeof(end_s));
    /* 值过长/非法转义被拒 (-1) 且字段确实在: 明确报错 */
    if ((start_len < 0 && web_form_has_field(body, start_name)) ||
        (end_len < 0 && web_form_has_field(body, end_name))) {
        *msg = "刷新计划时间填写不合法";
        return -1;
    }
    const bool start_empty = start_len <= 0 || start_s[0] == '\0';
    const bool end_empty = end_len <= 0 || end_s[0] == '\0';

    memset(w, 0, sizeof(*w));
    if (start_empty && end_empty) {
        return 0;
    }
    if (start_empty != end_empty) {
        *msg = "窗口的开始和结束要么都填，要么都留空";
        return -1;
    }

    trim(start_s);
    trim(end_s);
    int s = -1;
    int e = -1;
    if (!parse_hhmm(start_s, &s) || !parse_hhmm(end_s, &e)) {
        *msg = "时间格式应为 HH:MM";
        return -1;
    }
    if (s == e) {
        *msg = "窗口的开始和结束不能相同；不用的窗口请留空";
        return -1;
    }
    w->set = true;
    w->start_min = s;
    w->end_min = e;
    return 1;
}

/** 解析刷新计划字段 (模式 + 工作日/周末各 1..SCHED_WINDOWS_MAX 段)。
 *  返回 1 = 已解析 (写进 out), 0 = 表单里没有计划字段 (保留 NVS 当前值),
 *  -1 = 不合法 (*msg 给提示)。
 *  页面脚本接管时段行后会带上 wins=1: 此时提交里缺的槽位视为"已删除";
 *  没有该标记 (脚本没跑) 时缺的槽位保持原值, 只覆盖出现的字段。 */
static int parse_schedule(const char *body, sched_t *out, const char **msg)
{
    if (!web_form_has_field(body, "sched_mode")) {
        return 0;
    }

    settings_schedule(out); /* 先载入当前值, 只覆盖出现的字段 */

    char mode_s[8] = {0};
    const int mode_len = web_form_field(body, "sched_mode", mode_s, sizeof(mode_s));
    if (mode_len < 0 && web_form_has_field(body, "sched_mode")) {
        *msg = "刷新计划模式不合法";
        return -1;
    }
    if (mode_len > 0) {
        char *end = NULL;
        const long v = strtol(mode_s, &end, 10);
        if (end == mode_s || *end != '\0' || v < (int)SCHED_MODE_ALWAYS ||
            v > (int)SCHED_MODE_MANUAL) {
            *msg = "刷新计划模式必须是 0–2";
            return -1;
        }
        out->mode = (sched_mode_t)v;
    }

    char wins_flag[4] = {0};
    (void)web_form_field(body, "wins", wins_flag, sizeof(wins_flag));
    const bool managed = strcmp(wins_flag, "1") == 0;

    static const char *prefixes[] = {"wd", "we"};
    sched_window_t *groups[] = {out->weekday, out->weekend};
    bool any_posted = false;
    int set_count = 0;
    for (size_t g = 0; g < sizeof(prefixes) / sizeof(prefixes[0]); g++) {
        for (int i = 0; i < SCHED_WINDOWS_MAX; i++) {
            char ks[SETTINGS_WIN_KEY_LEN];
            char ke[SETTINGS_WIN_KEY_LEN];
            win_key(ks, sizeof(ks), prefixes[g], i + 1, true);
            win_key(ke, sizeof(ke), prefixes[g], i + 1, false);
            const bool posted = web_form_has_field(body, ks) || web_form_has_field(body, ke);
            any_posted = any_posted || posted;
            if (!posted && !managed) {
                continue;
            }
            const int r = parse_sched_window(body, ks, ke, &groups[g][i], msg);
            if (r < 0) {
                return -1;
            }
            set_count += r;
        }
    }
    if (!managed && !any_posted) {
        return 1; /* 脚本没跑: 窗口原样保留, 只更新模式 */
    }
    if (out->mode == SCHED_MODE_WINDOWS && set_count == 0) {
        *msg = "活跃时段模式至少填一个时段；完全不定时唤醒请选仅手动";
        return -1;
    }
    return 1;
}

/** 解析系统字段 (时区 / NTP / 低电量阈值); 表单里缺的字段保留当前值. */
static esp_err_t parse_system(const char *body, int *tz_min, char *ntp, size_t ntp_cap,
                              int *low_pct, const char **msg)
{
    char tz_s[16] = {0};
    char low_s[8] = {0};
    char ntp_s[64] = {0};
    const int tz_len = web_form_field(body, "tz", tz_s, sizeof(tz_s));
    const int ntp_len = web_form_field(body, "ntp", ntp_s, sizeof(ntp_s));
    const int low_len = web_form_field(body, "low_batt", low_s, sizeof(low_s));
    if ((tz_len < 0 && web_form_has_field(body, "tz")) ||
        (low_len < 0 && web_form_has_field(body, "low_batt")) ||
        (ntp_len < 0 && web_form_has_field(body, "ntp"))) {
        *msg = "系统字段填写不合法（过长或非法转义）";
        return ESP_ERR_INVALID_ARG;
    }

    *tz_min = settings_tz_offset_min();
    *low_pct = settings_low_batt_pct();
    (void)settings_ntp_host(ntp, ntp_cap);

    if (tz_len > 0) {
        char *end = NULL;
        const long v = strtol(tz_s, &end, 10);
        if (end == tz_s || *end != '\0' || v < SETTINGS_TZ_MIN_MIN || v > SETTINGS_TZ_MAX_MIN) {
            *msg = "时区超出范围";
            return ESP_ERR_INVALID_ARG;
        }
        *tz_min = (int)v;
    }
    if (low_len > 0) {
        char *end = NULL;
        const long v = strtol(low_s, &end, 10);
        if (end == low_s || *end != '\0' || v < SETTINGS_LOW_BATT_MIN ||
            v > SETTINGS_LOW_BATT_MAX) {
            *msg = "低电量阈值必须是 5–50";
            return ESP_ERR_INVALID_ARG;
        }
        *low_pct = (int)v;
    }
    if (ntp_len > 0) {
        trim(ntp_s);
        if (ntp_s[0]) {
            strlcpy(ntp, ntp_s, ntp_cap);
        }
    }
    return ESP_OK;
}

/* 一个表单、一个保存按钮: 天气 + 夜间免刷 + 系统项一起落盘, 然后重启 */
static esp_err_t page_save(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    if (!token_ok(req)) {
        return page_forbidden(req);
    }
    char body[SETTINGS_BODY_MAX];
    if (httpd_read_body(req, body, sizeof(body)) != ESP_OK) {
        return page_result(req, "保存失败", "表单过大或为空", true);
    }

    char key[256] = {0};
    char host[64] = {0};
    char lat[64] = {0};
    char lon[64] = {0};
    char place[32] = {0};
    char refresh_s[16] = {0};
    char album_refresh_s[16] = {0};
    char album_source_s[8] = {0};
    char provider_s[8] = {0};
    char tmp[8] = {0};

    int key_len = web_form_field(body, "key", key, sizeof(key));
    int host_len = web_form_field(body, "host", host, sizeof(host));
    int lat_len = web_form_field(body, "lat", lat, sizeof(lat));
    int lon_len = web_form_field(body, "lon", lon, sizeof(lon));
    int place_len = web_form_field(body, "place", place, sizeof(place));
    int refresh_len = web_form_field(body, "refresh", refresh_s, sizeof(refresh_s));
    int album_refresh_len =
        web_form_field(body, "album_refresh", album_refresh_s, sizeof(album_refresh_s));
    int album_source_len =
        web_form_field(body, "album_source", album_source_s, sizeof(album_source_s));
    int provider_len = web_form_field(body, "provider", provider_s, sizeof(provider_s));
    bool clear_key = web_form_field(body, "clear_key", tmp, sizeof(tmp)) >= 0;

    /* web_form_field 对放不下的值返回 -1 (不静默截断): 字段在但读不出
     * = 值过长/非法转义, 明确报错, 而不是悄悄沿用 NVS 里的旧值。 */
    const struct {
        const char *name;
        const char *label;
        int len;
    } fields[] = {
        {"key", "API Key", key_len},
        {"host", "API Host", host_len},
        {"lat", "纬度", lat_len},
        {"lon", "经度", lon_len},
        {"place", "地点名称", place_len},
        {"refresh", "刷新间隔", refresh_len},
        {"album_refresh", "相册切换间隔", album_refresh_len},
        {"album_source", "照片来源", album_source_len},
        {"provider", "天气数据源", provider_len},
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        if (fields[i].len < 0 && web_form_has_field(body, fields[i].name)) {
            char msg[96];
            snprintf(msg, sizeof(msg), "%s过长或包含非法转义", fields[i].label);
            return page_result(req, "保存失败", msg, true);
        }
    }

    weather_cfg_t cfg;
    (void)weather_cfg_load(&cfg); /* 保留未在表单里的字段 */
    if (!weather_provider_get(cfg.provider)) {
        cfg.provider = WEATHER_PROVIDER_DEFAULT; /* NVS 里 provider 损坏时自愈 */
    }
    if (provider_len > 0) {
        char *end = NULL;
        long v = strtol(provider_s, &end, 10);
        if (end == provider_s || *end != '\0' || !weather_provider_get((int)v)) {
            return page_result(req, "保存失败", "未知的天气数据源", true);
        }
        cfg.provider = (int)v;
    }
    if (clear_key) {
        cfg.api_key[0] = '\0';
    } else if (key_len > 0) {
        trim(key);
        if (key[0]) {
            /* 输入框里放的是掩码: 原样提交 = 没改; 其它带 * 的一律当误操作 */
            char masked[16];
            mask_secret(cfg.api_key, masked, sizeof(masked));
            if (strcmp(key, masked) != 0) {
                if (strchr(key, '*')) {
                    return page_result(req, "保存失败",
                                       "API Key 里不能有 *（那是掩码，请整串重填）", true);
                }
                strlcpy(cfg.api_key, key, sizeof(cfg.api_key));
            }
        }
    }
    /* 分区表单各自提交: 缺的字段 (host/lat/lon 等) 保留 NVS 里的当前值,
     * 只对出现在 POST 里的字段做校验与覆盖。 */
    if (host_len > 0) {
        trim(host);
        if (!host[0]) {
            return page_result(req, "保存失败", "API Host 不能为空", true);
        }
        strlcpy(cfg.api_host, host, sizeof(cfg.api_host));
    }
    if (lat_len > 0) {
        trim(lat);
        if (!lat[0]) {
            return page_result(req, "保存失败", "纬度不能为空", true);
        }
        strlcpy(cfg.latitude, lat, sizeof(cfg.latitude));
    }
    if (lon_len > 0) {
        trim(lon);
        if (!lon[0]) {
            return page_result(req, "保存失败", "经度不能为空", true);
        }
        strlcpy(cfg.longitude, lon, sizeof(cfg.longitude));
    }
    if (place_len >= 0) {
        trim(place);
        strlcpy(cfg.location, place, sizeof(cfg.location));
    }

    int refresh = settings_refresh_min(SETTINGS_REFRESH_MIN_DEFAULT);
    if (refresh_len > 0) {
        char *end = NULL;
        long v = strtol(refresh_s, &end, 10);
        if (end == refresh_s || *end != '\0' || v < SETTINGS_REFRESH_MIN_MIN ||
            v > SETTINGS_REFRESH_MIN_MAX) {
            return page_result(req, "保存失败", "刷新间隔必须是 1–1440 分钟", true);
        }
        refresh = (int)v;
    }

    /* 相册切换间隔: 未配置时以天气刷新间隔为兜底 (面板回显的即当前生效值) */
    int album_refresh = album_interval_min(refresh);
    if (album_refresh_len > 0) {
        char *end = NULL;
        long v = strtol(album_refresh_s, &end, 10);
        if (end == album_refresh_s || *end != '\0' || v < SETTINGS_REFRESH_MIN_MIN ||
            v > SETTINGS_REFRESH_MIN_MAX) {
            return page_result(req, "保存失败", "相册切换间隔必须是 1–1440 分钟", true);
        }
        album_refresh = (int)v;
    }

    /* 照片来源 (自动/仅 SD/仅机身): 相册分区表单提交, 其他表单缺字段时保留 */
    album_play_t album_play = album_play_source();
    if (album_source_len > 0) {
        char *end = NULL;
        long v = strtol(album_source_s, &end, 10);
        if (end == album_source_s || *end != '\0' || v < (int)ALBUM_PLAY_AUTO ||
            v > (int)ALBUM_PLAY_INT) {
            return page_result(req, "保存失败", "照片来源不合法", true);
        }
        album_play = (album_play_t)v;
    }

    sched_t sched;
    int tz = 0;
    int low = 0;
    char ntp[64];
    const char *msg = NULL;
    const int sched_res = parse_schedule(body, &sched, &msg);
    if (sched_res < 0) {
        return page_result(req, "保存失败", msg ? msg : "参数不合法", true);
    }
    esp_err_t err = parse_system(body, &tz, ntp, sizeof(ntp), &low, &msg);
    if (err != ESP_OK) {
        return page_result(req, "保存失败", msg ? msg : "参数不合法", true);
    }

    err = weather_cfg_save(&cfg);
    if (err == ESP_ERR_INVALID_ARG) {
        return page_result(req, "保存失败", "配置校验失败：请检查 API Key、Host、经纬度", true);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "weather_cfg_save: %s", esp_err_to_name(err));
        return page_result(req, "保存失败", "NVS 写入失败", true);
    }
    err = settings_save_refresh_min(refresh);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "refresh save: %s", esp_err_to_name(err));
        return page_result(req, "保存失败", "刷新间隔写入失败", true);
    }
    err = album_save_interval_min(album_refresh);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "album refresh save: %s", esp_err_to_name(err));
        return page_result(req, "保存失败", "相册切换间隔写入失败", true);
    }
    err = album_save_play_source(album_play);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "album play source save: %s", esp_err_to_name(err));
        return page_result(req, "保存失败", "照片来源写入失败", true);
    }
    if (sched_res > 0) {
        err = settings_save_schedule(&sched);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "schedule save: %s", esp_err_to_name(err));
            return page_result(req, "保存失败", "刷新计划写入失败", true);
        }
    }
    err = settings_save_ntp_host(ntp);
    if (err == ESP_ERR_INVALID_ARG) {
        return page_result(req, "保存失败", "NTP 服务器名不合法（只允许字母、数字、点、连字符）",
                           true);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ntp save: %s", esp_err_to_name(err));
        return page_result(req, "保存失败", "NTP 写入失败", true);
    }
    err = settings_save_tz_offset_min(tz);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tz save: %s", esp_err_to_name(err));
        return page_result(req, "保存失败", "时区写入失败", true);
    }
    err = settings_save_low_batt_pct(low);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "low batt save: %s", esp_err_to_name(err));
        return page_result(req, "保存失败", "低电量阈值写入失败", true);
    }

    settings_apply_tz(); /* 重启前先让日志/后续逻辑用新时区 */
    sched_t eff;
    settings_schedule(&eff); /* 日志记录落盘后的生效值 (未提交计划时为 NVS 旧值) */
    int win_n = 0;
    for (int i = 0; i < SCHED_WINDOWS_MAX; i++) {
        win_n += eff.weekday[i].set ? 1 : 0;
        win_n += eff.weekend[i].set ? 1 : 0;
    }
    ESP_LOGI(TAG,
             "saved: refresh=%d min, album=%d min (src=%d), sched mode=%d (slots=%d), tz=%d, "
             "ntp=%s, low=%d%%",
             refresh, album_refresh, (int)album_play, (int)eff.mode, win_n, tz, ntp, low);
    schedule_reboot(1500);
    return page_result(req, "已保存", "设备正在重启并应用新配置。", false);
}

/* ---------------- 待办保存 ---------------- */

/** 待办表单提交: 校验 + 写 NVS, 302 回面板继续编辑, 不重启。
 *  主页在退出配置模式 (直接退出/超时/双键, 均重启) 后用新数据渲染。 */
static esp_err_t page_save_todo(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    if (!token_ok(req)) {
        return page_forbidden(req);
    }
    static char body[TODO_BODY_MAX];
    if (httpd_read_body(req, body, sizeof(body)) != ESP_OK) {
        return page_result(req, "保存失败", "表单过大或为空", true);
    }
    /* 解码缓冲与 body 同大, 正常输入不会被拒; -1 只可能是非法转义 */
    static char text[TODO_BODY_MAX];
    if (web_form_field(body, "todos", text, sizeof(text)) < 0) {
        return page_result(req, "保存失败", "待办内容包含非法转义", true);
    }

    static todo_list_t list;
    char err[96];
    if (!todo_parse_text(text, &list, err, sizeof(err))) {
        return page_result(req, "保存失败", err, true);
    }
    esp_err_t werr = todo_save(&list);
    if (werr != ESP_OK) {
        ESP_LOGE(TAG, "todo save: %s", esp_err_to_name(werr));
        return page_result(req, "保存失败", "待办写入失败", true);
    }

    ESP_LOGI(TAG, "todo saved: %u items", (unsigned)list.count);
    char loc[40];
    snprintf(loc, sizeof(loc), "/?todo=saved&t=%s", s_token);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", loc);
    return httpd_resp_send(req, NULL, 0);
}

/* ---------------- WiFi 凭据保存 ---------------- */

/** WiFi 分区提交: 换路由器/改名后更新凭据, 写 NVS 后重启重连.
 *  与配网门户共用 wifi_mgr_save_credentials, 但"留空"的含义不同:
 *  门户是首次配网 (留空 = 开放网络), 面板是改已有凭据 —— 密码框永远不回显,
 *  留空必须当"沿用当前密码", 否则用户只想改名/重连就会把密码静默清成开放
 *  网络, 再连 3 次失败掉回配网模式. 真要开放网络得显式勾 open_net. */
static esp_err_t page_save_wifi(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    if (!token_ok(req)) {
        return page_forbidden(req);
    }
    /* urlencoded 最坏 ~300 字节: ssid 32B + pass 63B 全转义 + 字段名 */
    char body[512];
    if (httpd_read_body(req, body, sizeof(body)) != ESP_OK) {
        return page_result(req, "保存失败", "表单过大或为空", true);
    }

    char ssid[33] = {0};
    char pass[64] = {0};
    const int ssid_len = web_form_field(body, "ssid", ssid, sizeof(ssid));
    /* pass 字段缺失要区分: 空值是合法的 (下面按"沿用当前密码"处理),
     * 字段不在不合法; 字段在但读不出 = 值过长/非法转义, 同样拒绝 */
    const bool pass_present = web_form_field(body, "pass", pass, sizeof(pass)) >= 0;
    trim(ssid);
    if (ssid_len < 0 && web_form_has_field(body, "ssid")) {
        return page_result(req, "保存失败", "WiFi 名称过长（≤32 字节）", true);
    }
    if (ssid_len < 0 || !ssid[0]) {
        return page_result(req, "保存失败", "请填写 WiFi 名称", true);
    }
    if (!pass_present) {
        if (web_form_has_field(body, "pass")) {
            return page_result(req, "保存失败", "WiFi 密码过长（≤63 字节）或含非法转义", true);
        }
        return page_result(req, "保存失败", "表单不完整：缺少密码字段", true);
    }

    /* 留空 = 沿用当前密码; 只有显式勾了 open_net (且没填新密码) 才是开放网络.
     * 历史教训: 空密码一律当开放网络时, 用户在"网络"页点一下保存就把 WiFi
     * 密码清掉了 —— 页面根本不回显密码, 留空是默认真实状态而不是意图. */
    char open_val[8] = {0};
    const bool open_net = web_form_field(body, "open_net", open_val, sizeof(open_val)) >= 0 &&
                          open_val[0] == '1';
    bool kept_pass = false;
    if (!pass[0] && !open_net) {
        if (wifi_mgr_get_password(pass, sizeof(pass)) == ESP_OK) {
            kept_pass = true;
        }
    } else if (!pass[0] && open_net) {
        ESP_LOGW(TAG, "wifi save: open network requested for \"%s\"", ssid);
    }

    esp_err_t err = wifi_mgr_save_credentials(ssid, pass);
    if (err == ESP_ERR_INVALID_ARG) {
        return page_result(req, "保存失败", "WiFi 名称或密码过长（名称 ≤32、密码 ≤63 字节）", true);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi save: %s", esp_err_to_name(err));
        return page_result(req, "保存失败", "WiFi 凭据写入失败", true);
    }

    ESP_LOGI(TAG, "wifi credentials saved for \"%s\" (pass %s)", ssid,
             kept_pass ? "kept" : (pass[0] ? "updated" : "open"));
    schedule_reboot(1500);
    return page_result(req, "已保存",
                       kept_pass ? "WiFi 已更新，密码沿用原值；设备正在重启并连接。"
                                 : "WiFi 已更新，设备正在重启并连接。",
                       false);
}

/* ---------------- 相册 API (JS 调用, JSON 应答) ----------------
 *
 * 转换 (灰阶/抖动) 全在浏览器完成, 设备端只收成品 .ink 字节:
 * 上传 / 列表 / 删除 / 缩略图都按需挂载-操作-卸载, 与唤醒路径同风格。
 * SD 与机身 gallery 分区共用 FATFS, 对上只是目录不同。 */

/* 头允许到 4096x4096, 但面板只产生面板分辨率 (800x480 = 96012B);
 * 放宽到 4MB+头 与容器规格一致, 加载端仍只认面板分辨率的文件。 */
#define ALBUM_UPLOAD_MAX (ALBUM_INK_HDR_BYTES + 4u * 1024u * 1024u)
#define ALBUM_PATH_MAX   320
/* 剩余空间余量: FAT 表/簇开销之外再留一点, 避免写满根目录 */
#define ALBUM_FREE_MARGIN 65536

/** "?src=sd|int" -> 照片目录; 缺失/非法返回 NULL。 */
static const char *album_req_src(httpd_req_t *req)
{
    char query[48] = {0};
    char src[8] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "src", src, sizeof(src)) != ESP_OK) {
        return NULL;
    }
    if (strcmp(src, "sd") == 0) {
        return ALBUM_DIR_SD;
    }
    if (strcmp(src, "int") == 0) {
        return ALBUM_DIR_INT;
    }
    return NULL;
}

static bool album_dir_is_int(const char *dir)
{
    return strcmp(dir, ALBUM_DIR_INT) == 0;
}

static esp_err_t album_mount(const char *dir)
{
    return album_dir_is_int(dir) ? board_gallery_mount() : board_sd_mount();
}

static void album_unmount(const char *dir)
{
    if (album_dir_is_int(dir)) {
        board_gallery_unmount();
    } else {
        board_sd_unmount();
    }
}

static bool album_space(const char *dir, uint64_t *free_b, uint64_t *total_b)
{
    return album_dir_is_int(dir) ? board_gallery_space(free_b, total_b)
                                 : board_sd_space(free_b, total_b);
}

static const char *album_absent_msg(const char *dir)
{
    return album_dir_is_int(dir) ? "机身存储不可用" : "未检测到 SD 卡";
}

/** API 错误应答: msg 是本文件里的字面量, 无需 JSON 转义。 */
static esp_err_t album_api_error(httpd_req_t *req, const char *status, const char *msg)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    char body[160];
    snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"%s\"}", msg);
    return httpd_resp_send(req, body, strlen(body));
}

/** 文件名 -> JSON 字符串内容: 引号/反斜杠转义, 控制字符丢弃。 */
static void album_json_name(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    for (const char *p = in; *p && o + 3 < cap; p++) {
        if (*p == '"' || *p == '\\') {
            out[o++] = '\\';
        }
        if ((unsigned char)*p >= 0x20) {
            out[o++] = *p;
        }
    }
    out[o] = '\0';
}

/** "?n=" 照片名: 必须是纯文件名的 .ink (无路径分隔, 防穿越), 已 urldecode。
 *  写入 out (NUL 结尾)。 */
static bool album_req_name(httpd_req_t *req, char *out, size_t cap)
{
    char query[96] = {0};
    char raw[80] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "n", raw, sizeof(raw)) != ESP_OK) {
        return false;
    }
    if (!album_name_is_ink(raw) || strchr(raw, '/') || strlen(raw) >= cap) {
        return false;
    }
    strcpy(out, raw);
    return true;
}

/** POST /album_upload?src=sd|int: body 是成品 .ink 字节。
 *  挂载 -> 续编号 -> 临时名写入并验长 -> 改名正式名 -> 卸载。 */
static esp_err_t page_album_upload_impl(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    if (!token_ok(req)) {
        return page_forbidden(req);
    }
    const char *dir = album_req_src(req);
    if (!dir) {
        return album_api_error(req, "400 Bad Request", "存储位置参数不合法");
    }
    const int clen = req->content_len;
    if (clen <= (int)ALBUM_INK_HDR_BYTES || (size_t)clen > ALBUM_UPLOAD_MAX) {
        return album_api_error(req, "400 Bad Request", "照片数据大小不合法");
    }
    uint8_t *ink = malloc((size_t)clen);
    if (!ink) {
        return album_api_error(req, "500 Internal Server Error", "内存不足");
    }
    if (httpd_read_body_bin(req, ink, (size_t)clen) != ESP_OK) {
        free(ink);
        return album_api_error(req, "400 Bad Request", "照片数据不完整");
    }
    /* 头合法 + flags=0 + 总长恰为 头+像素: 与加载端校验同一口径 */
    int w = 0;
    int h = 0;
    if (!album_ink_header_ok(ink, (size_t)clen, &w, &h) || ink[8] != 0 ||
        ALBUM_INK_HDR_BYTES + (size_t)album_ink_stride(w) * (size_t)h != (size_t)clen) {
        free(ink);
        return album_api_error(req, "400 Bad Request", "不是有效的 .ink 照片");
    }
    if (album_mount(dir) != ESP_OK) {
        free(ink);
        return album_api_error(req, "409 Conflict", album_absent_msg(dir));
    }
    (void)album_remove_tmp(dir); /* 上次被重启打断的半截文件 */

    const char *emsg = NULL;
    char final_name[16] = {0};
    uint64_t free_b = 0;
    {
        if (mkdir(dir, 0775) != 0 && errno != EEXIST) {
            emsg = "照片目录创建失败";
        } else {
            const int num = album_next_number(dir);
            uint64_t total_b = 0;
            if (num <= 0) {
                emsg = "相册编号已满 (9999 张)";
            } else if (album_space(dir, &free_b, &total_b) &&
                       free_b < (uint64_t)clen + ALBUM_FREE_MARGIN) {
                emsg = album_dir_is_int(dir) ? "机身存储空间不足" : "SD 卡空间不足";
            } else {
                char tmp[ALBUM_PATH_MAX];
                char fin[ALBUM_PATH_MAX];
                snprintf(tmp, sizeof(tmp), "%s/%04d.TMP", dir, num);
                snprintf(fin, sizeof(fin), "%s/%04d.INK", dir, num);
                FILE *f = fopen(tmp, "wb");
                if (!f) {
                    emsg = "无法写入存储";
                } else {
                    const bool wok =
                        fwrite(ink, 1, (size_t)clen, f) == (size_t)clen && fflush(f) == 0;
                    fclose(f);
                    struct stat st;
                    if (!wok || stat(tmp, &st) != 0 || st.st_size != (long)clen) {
                        remove(tmp);
                        emsg = "写入失败 (空间不足?)";
                    } else if (rename(tmp, fin) != 0) {
                        remove(tmp);
                        emsg = "照片改名失败";
                    } else {
                        snprintf(final_name, sizeof(final_name), "%04d.INK", num);
                        (void)album_space(dir, &free_b, &total_b);
                    }
                }
            }
        }
    }
    album_unmount(dir);
    free(ink);
    if (emsg) {
        return album_api_error(req, "409 Conflict", emsg);
    }
    ESP_LOGI(TAG, "album upload -> %s/%s (%d B)", dir, final_name, clen);
    char body[96];
    snprintf(body, sizeof(body), "{\"ok\":true,\"name\":\"%s\",\"free\":%llu}", final_name,
             (unsigned long long)free_b);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, body, strlen(body));
}

/** 包一层 busy 标记: 配置模式到点时等这次写入结束再重启. */
static esp_err_t page_album_upload(httpd_req_t *req)
{
    atomic_store(&s_album_busy, 1);
    esp_err_t err = page_album_upload_impl(req);
    atomic_store(&s_album_busy, 0);
    return err;
}

/** GET /album_list?src=sd|int: 文件名+大小+剩余空间 (边枚举边流式发送)。 */
typedef struct {
    httpd_req_t *req;
    bool first;
    int count;
} album_list_ctx_t;

static void album_list_cb(const char *name, size_t size, void *ctx)
{
    album_list_ctx_t *c = ctx;
    char esc[96];
    album_json_name(name, esc, sizeof(esc));
    char entry[128];
    int n = snprintf(entry, sizeof(entry), "%s{\"n\":\"%s\",\"s\":%u}", c->first ? "" : ",",
                     esc, (unsigned)size);
    c->first = false;
    c->count++;
    if (n > 0) {
        (void)httpd_resp_send_chunk(c->req, entry, (size_t)n);
    }
}

static esp_err_t page_album_list(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    if (!token_ok(req)) {
        return page_forbidden(req);
    }
    const char *dir = album_req_src(req);
    if (!dir) {
        return album_api_error(req, "400 Bad Request", "存储位置参数不合法");
    }
    if (album_mount(dir) != ESP_OK) {
        return album_api_error(req, "409 Conflict", album_absent_msg(dir));
    }
    (void)album_remove_tmp(dir);
    uint64_t free_b = 0;
    uint64_t total_b = 0;
    const bool sp = album_space(dir, &free_b, &total_b);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_send_str(req, "{\"ok\":true,\"files\":[");
    album_list_ctx_t ctx = {req, true, 0};
    const int n = err == ESP_OK ? album_list(dir, album_list_cb, &ctx) : -1;
    album_unmount(dir);
    if (err == ESP_OK) {
        char tail[80];
        snprintf(tail, sizeof(tail), "],\"count\":%d,\"free\":%llu,\"total\":%llu}",
                 n < 0 ? 0 : n, sp ? (unsigned long long)free_b : 0ULL,
                 sp ? (unsigned long long)total_b : 0ULL);
        err = httpd_send_str(req, tail);
    }
    if (err == ESP_OK) {
        err = httpd_resp_send_chunk(req, NULL, 0);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "album list send: %s", esp_err_to_name(err));
    }
    return err;
}

/** POST /album_delete?src=&n=: 删除单张 (名字过校验, 纯文件名防穿越)。 */
static esp_err_t page_album_delete(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    if (!token_ok(req)) {
        return page_forbidden(req);
    }
    const char *dir = album_req_src(req);
    char name[80];
    if (!dir) {
        return album_api_error(req, "400 Bad Request", "存储位置参数不合法");
    }
    if (!album_req_name(req, name, sizeof(name))) {
        return album_api_error(req, "400 Bad Request", "照片名不合法");
    }
    if (album_mount(dir) != ESP_OK) {
        return album_api_error(req, "409 Conflict", album_absent_msg(dir));
    }
    char path[ALBUM_PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    const bool ok = unlink(path) == 0;
    album_unmount(dir);
    if (!ok) {
        return album_api_error(req, "404 Not Found", "照片不存在或已删除");
    }
    ESP_LOGI(TAG, "album delete %s/%s", dir, name);
    /* 长度必须由 sizeof 得出: 写死 8 字节只发出 {"ok":tru, 前端 JSON 解析
       失败 -> 第一次点删除报失败 (文件其实已删), 第二次才提示不存在 */
    static const char ok_body[] = "{\"ok\":true}";
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, ok_body, sizeof(ok_body) - 1);
}

/** 读整个文件到 malloc 缓冲 (上限 cap); 失败返回 NULL。 */
static uint8_t *read_whole_file(const char *path, size_t cap, size_t *len_out)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    uint8_t *buf = NULL;
    long size = 0;
    if (fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) > 0 && (size_t)size <= cap &&
        fseek(f, 0, SEEK_SET) == 0) {
        buf = malloc((size_t)size);
        if (buf && fread(buf, 1, (size_t)size, f) != (size_t)size) {
            free(buf);
            buf = NULL;
        }
    }
    fclose(f);
    if (buf && len_out) {
        *len_out = (size_t)size;
    }
    return buf;
}

/** GET /album_thumb?src=&n=: .ink 展开成 8bpp 灰阶 BMP (面板缩略图直显)。 */
static esp_err_t page_album_thumb(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    if (!token_ok(req)) {
        return page_forbidden(req);
    }
    const char *dir = album_req_src(req);
    char name[80];
    if (!dir) {
        return album_api_error(req, "400 Bad Request", "存储位置参数不合法");
    }
    if (!album_req_name(req, name, sizeof(name))) {
        return album_api_error(req, "400 Bad Request", "照片名不合法");
    }
    if (album_mount(dir) != ESP_OK) {
        return album_api_error(req, "409 Conflict", album_absent_msg(dir));
    }
    char path[ALBUM_PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    size_t ink_len = 0;
    uint8_t *ink = read_whole_file(path, ALBUM_UPLOAD_MAX, &ink_len);
    album_unmount(dir);

    esp_err_t err;
    if (!ink) {
        err = album_api_error(req, "404 Not Found", "照片不存在");
    } else {
        const size_t bmp_len = album_ink_to_bmp(ink, ink_len, NULL, 0);
        uint8_t *bmp = bmp_len ? malloc(bmp_len) : NULL;
        if (bmp && album_ink_to_bmp(ink, ink_len, bmp, bmp_len) != bmp_len) {
            free(bmp);
            bmp = NULL;
        }
        free(ink);
        if (!bmp) {
            err = album_api_error(req, "404 Not Found", "照片数据损坏");
        } else {
            httpd_resp_set_type(req, "image/bmp");
            httpd_resp_set_hdr(req, "Cache-Control", "no-store");
            err = httpd_resp_send(req, (const char *)bmp, (ssize_t)bmp_len);
            free(bmp);
        }
    }
    return err;
}


static esp_err_t page_exit(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    if (!token_ok(req)) {
        return page_forbidden(req);
    }
    ESP_LOGI(TAG, "exit requested");
    schedule_reboot(1000);
    return page_result(req, "已退出", "设备正在重启。", false);
}

/* ---------------- 注销/兜底 ---------------- */

static esp_err_t page_captive(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    /* 只跳不带令牌的首页: 带 ?t= 等于把令牌交给任何能访问设备的人
       (首页没有令牌会回 403 精简页, 提示去扫屏幕上的二维码). */
    ESP_LOGI(TAG, "captive %s -> 302 /", req->uri);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/");
    return httpd_resp_send(req, NULL, 0);
}

/** GET /status?t=: 配置窗口剩余时间 (ms) + 上传是否进行中.
 *  页面可见时每 30 s 一次: 既是倒计时来源, 也把 /status 当成活动心跳
 *  (httpd_touch) —— 有页面在用就不会被"空闲 5 分钟"关掉. */
static esp_err_t page_status(httpd_req_t *req)
{
    if (!token_ok(req)) {
        return page_forbidden(req);
    }
    const uint32_t now = httpd_now_ms();
    /* idle 先算再 touch: 上报的是"这次请求来的时候还剩多少空闲预算" */
    const uint32_t idle_used = now - atomic_load(&s_last_req_ms);
    const uint32_t idle_left = idle_used >= s_session_idle_ms ? 0 : s_session_idle_ms - idle_used;
    httpd_touch(&s_last_req_ms);
    const uint32_t cap_used = now - s_session_start_ms;
    const uint32_t cap_left = cap_used >= s_session_cap_ms ? 0 : s_session_cap_ms - cap_used;
    char body[128];
    snprintf(body, sizeof(body), "{\"ok\":true,\"cap_ms\":%u,\"idle_ms\":%u,\"busy\":%s}",
             (unsigned)cap_left, (unsigned)idle_left,
             atomic_load(&s_album_busy) ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, body, strlen(body));
}

static esp_err_t register_handlers(void)
{
    static const httpd_uri_t root = {
        .uri = "/",
        .method = HTTP_GET,
        .handler = page_root,
    };
    static const httpd_uri_t save = {
        .uri = "/save",
        .method = HTTP_POST,
        .handler = page_save,
    };
    static const httpd_uri_t save_todo = {
        .uri = "/save_todo",
        .method = HTTP_POST,
        .handler = page_save_todo,
    };
    static const httpd_uri_t save_wifi = {
        .uri = "/save_wifi",
        .method = HTTP_POST,
        .handler = page_save_wifi,
    };
    static const httpd_uri_t exit_cfg = {
        .uri = "/exit",
        .method = HTTP_POST,
        .handler = page_exit,
    };
    static const httpd_uri_t album_upload = {
        .uri = "/album_upload",
        .method = HTTP_POST,
        .handler = page_album_upload,
    };
    static const httpd_uri_t album_list = {
        .uri = "/album_list",
        .method = HTTP_GET,
        .handler = page_album_list,
    };
    static const httpd_uri_t album_delete = {
        .uri = "/album_delete",
        .method = HTTP_POST,
        .handler = page_album_delete,
    };
    static const httpd_uri_t album_thumb = {
        .uri = "/album_thumb",
        .method = HTTP_GET,
        .handler = page_album_thumb,
    };
    static const httpd_uri_t status = {
        .uri = "/status",
        .method = HTTP_GET,
        .handler = page_status,
    };
    static const httpd_uri_t probes[] = {
        {.uri = "*/generate_204", .method = HTTP_GET, .handler = page_captive},
        {.uri = "*/gen_204", .method = HTTP_GET, .handler = page_captive},
        {.uri = "*/hotspot-detect.html", .method = HTTP_GET, .handler = page_captive},
        {.uri = "*/library/test/success.html", .method = HTTP_GET, .handler = page_captive},
        {.uri = "*/connecttest.txt", .method = HTTP_GET, .handler = page_captive},
        {.uri = "*/ncsi.txt", .method = HTTP_GET, .handler = page_captive},
    };
    static const httpd_uri_t catchall = {
        .uri = "*",
        .method = HTTP_GET,
        .handler = page_captive,
    };

    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &root), TAG, "root");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &save), TAG, "save");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &save_todo), TAG, "save_todo");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &save_wifi), TAG, "save_wifi");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &exit_cfg), TAG, "exit");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &album_upload), TAG, "album_upload");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &album_list), TAG, "album_list");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &album_delete), TAG, "album_delete");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &album_thumb), TAG, "album_thumb");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &status), TAG, "status");
    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &probes[i]), TAG, "probe");
    }
    return httpd_register_uri_handler(s_httpd, &catchall);
}

/* ---------------- 启动 / 定时 ---------------- */

static void reboot_cb(void *arg)
{
    (void)arg;
    ESP_LOGW(TAG, "rebooting to apply settings");
    esp_restart();
}

/* 复用同一句柄而不是每次新建一次性定时器: 连续保存会积累未删除的
 * 定时器 (句柄泄漏), 直到重启才释放。 */
static esp_timer_handle_t s_reboot_timer;

static void schedule_reboot(uint32_t delay_ms)
{
    if (s_reboot_timer) {
        esp_timer_stop(s_reboot_timer); /* 上一个未触发的重启先撤销 */
        esp_timer_delete(s_reboot_timer);
        s_reboot_timer = NULL;
    }
    const esp_timer_create_args_t args = {
        .callback = reboot_cb,
        .name = "settings_reboot",
    };
    if (esp_timer_create(&args, &s_reboot_timer) != ESP_OK) {
        ESP_LOGE(TAG, "reboot timer create failed");
        s_reboot_timer = NULL;
        return;
    }
    if (esp_timer_start_once(s_reboot_timer, (uint64_t)delay_ms * 1000) != ESP_OK) {
        ESP_LOGE(TAG, "reboot timer start failed");
        esp_timer_delete(s_reboot_timer);
        s_reboot_timer = NULL;
    }
}

esp_err_t settings_portal_start(void)
{
    if (s_httpd) {
        return ESP_OK;
    }
    /* 每次进配置模式换新令牌 (幂等重入保留当次令牌) */
    uint32_t rnd = 0;
    esp_fill_random(&rnd, sizeof(rnd));
    snprintf(s_token, sizeof(s_token), "%08x", (unsigned)rnd);
    atomic_store(&s_last_req_ms, httpd_now_ms());
    s_session_start_ms = httpd_now_ms();
    atomic_store(&s_album_busy, 0);

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 16384; /* page_root 的转义/配置缓冲 + page_save 的表单 body */
    cfg.max_uri_handlers = 20; /* 10 个固定端点 + 6 个 captive 探测 + 兜底 */
    cfg.uri_match_fn = httpd_uri_match_wildcard;

    esp_err_t err = httpd_start(&s_httpd, &cfg);
    if (err == ESP_OK) {
        err = register_handlers();
    }
    if (err != ESP_OK) {
        if (s_httpd) {
            httpd_stop(s_httpd);
            s_httpd = NULL;
        }
        ESP_LOGE(TAG, "httpd start: %s", esp_err_to_name(err));
        return err;
    }
    return ESP_OK;
}

bool settings_idle_ms(uint32_t idle_ms)
{
    if (!s_httpd) {
        return false;
    }
    return httpd_idle_for_ms(&s_last_req_ms, idle_ms);
}

int settings_refresh_min(int default_min)
{
    if (default_min < SETTINGS_REFRESH_MIN_MIN || default_min > SETTINGS_REFRESH_MIN_MAX) {
        default_min = SETTINGS_REFRESH_MIN_DEFAULT;
    }
    nvs_handle_t h;
    uint16_t v = 0;
    if (nvs_open(SETTINGS_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        esp_err_t err = nvs_get_u16(h, SETTINGS_NVS_REFRESH, &v);
        nvs_close(h);
        if (err == ESP_OK && v >= 1 && v <= SETTINGS_REFRESH_MIN_MAX) {
            return v;
        }
    }
    return default_min;
}

esp_err_t settings_save_refresh_min(int min)
{
    if (min < 1 || min > SETTINGS_REFRESH_MIN_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(SETTINGS_NVS_NS, NVS_READWRITE, &h), TAG, "nvs open");
    esp_err_t err = nvs_set_u16(h, SETTINGS_NVS_REFRESH, (uint16_t)min);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

void settings_schedule(sched_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->mode = SCHED_MODE_ALWAYS;

    nvs_handle_t h;
    if (nvs_open(SETTINGS_NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }

    uint8_t mode = 0;
    if (nvs_get_u8(h, SETTINGS_NVS_SCHED_MODE, &mode) == ESP_OK && mode <= SCHED_MODE_MANUAL) {
        out->mode = (sched_mode_t)mode;
    }

    static const char *prefixes[] = {"wd", "we"};
    sched_window_t *groups[] = {out->weekday, out->weekend};
    for (size_t g = 0; g < sizeof(prefixes) / sizeof(prefixes[0]); g++) {
        for (int i = 0; i < SCHED_WINDOWS_MAX; i++) {
            char ks[SETTINGS_WIN_KEY_LEN];
            char ke[SETTINGS_WIN_KEY_LEN];
            win_key(ks, sizeof(ks), prefixes[g], i + 1, true);
            win_key(ke, sizeof(ke), prefixes[g], i + 1, false);
            uint16_t start = 0;
            uint16_t end = 0;
            if (nvs_get_u16(h, ks, &start) == ESP_OK && nvs_get_u16(h, ke, &end) == ESP_OK &&
                start < 24 * 60 && end < 24 * 60 && start != end) {
                groups[g][i].set = true;
                groups[g][i].start_min = start;
                groups[g][i].end_min = end;
            } /* 缺键或脏值: 该槽位按未配置处理 */
        }
    }
    nvs_close(h);
}

esp_err_t settings_save_schedule(const sched_t *s)
{
    if (!s || (int)s->mode < (int)SCHED_MODE_ALWAYS || (int)s->mode > (int)SCHED_MODE_MANUAL) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(SETTINGS_NVS_NS, NVS_READWRITE, &h), TAG, "nvs open");
    esp_err_t err = nvs_set_u8(h, SETTINGS_NVS_SCHED_MODE, (uint8_t)s->mode);

    static const char *prefixes[] = {"wd", "we"};
    const sched_window_t *groups[] = {s->weekday, s->weekend};
    for (size_t g = 0; g < sizeof(prefixes) / sizeof(prefixes[0]) && err == ESP_OK; g++) {
        for (int i = 0; i < SCHED_WINDOWS_MAX && err == ESP_OK; i++) {
            char ks[SETTINGS_WIN_KEY_LEN];
            char ke[SETTINGS_WIN_KEY_LEN];
            win_key(ks, sizeof(ks), prefixes[g], i + 1, true);
            win_key(ke, sizeof(ke), prefixes[g], i + 1, false);
            const sched_window_t *w = &groups[g][i];
            if (w->set && w->start_min >= 0 && w->start_min < 24 * 60 && w->end_min >= 0 &&
                w->end_min < 24 * 60 && w->start_min != w->end_min) {
                err = nvs_set_u16(h, ks, (uint16_t)w->start_min);
                if (err == ESP_OK) {
                    err = nvs_set_u16(h, ke, (uint16_t)w->end_min);
                }
            } else { /* 留空的槽位擦掉旧键 */
                err = nvs_erase_key(h, ks);
                if (err == ESP_ERR_NVS_NOT_FOUND) {
                    err = ESP_OK;
                }
                if (err == ESP_OK) {
                    err = nvs_erase_key(h, ke);
                    if (err == ESP_ERR_NVS_NOT_FOUND) {
                        err = ESP_OK;
                    }
                }
            }
        }
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

/* ---------------- 系统设置 (NVS "sys") ---------------- */

int settings_tz_offset_min(void)
{
    int32_t v = 0;
    nvs_handle_t h;
    if (nvs_open(SETTINGS_SYS_NS, NVS_READONLY, &h) == ESP_OK) {
        esp_err_t err = nvs_get_i32(h, SETTINGS_SYS_TZ, &v);
        nvs_close(h);
        if (err == ESP_OK && v >= SETTINGS_TZ_MIN_MIN && v <= SETTINGS_TZ_MAX_MIN) {
            return (int)v;
        }
    }
    return SETTINGS_TZ_DEFAULT_MIN;
}

esp_err_t settings_save_tz_offset_min(int minutes)
{
    if (minutes < SETTINGS_TZ_MIN_MIN || minutes > SETTINGS_TZ_MAX_MIN) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(SETTINGS_SYS_NS, NVS_READWRITE, &h), TAG, "nvs open");
    esp_err_t err = nvs_set_i32(h, SETTINGS_SYS_TZ, (int32_t)minutes);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

void settings_apply_tz(void)
{
    const int m = settings_tz_offset_min();
    const int abs_m = m < 0 ? -m : m;
    char tz[16];
    if (abs_m == 0) {
        snprintf(tz, sizeof(tz), "UTC0");
    } else {
        /* POSIX TZ 的符号与 UTC 偏移相反: UTC+8 写作 "UTC-8:00" */
        snprintf(tz, sizeof(tz), "UTC%c%d:%02d", m > 0 ? '-' : '+', abs_m / 60, abs_m % 60);
    }
    setenv("TZ", tz, 1);
    tzset();
    ESP_LOGI(TAG, "timezone: %s (UTC%+d:%02d)", tz, m / 60, abs_m % 60);
}

size_t settings_ntp_host(char *out, size_t cap)
{
    if (!out || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    nvs_handle_t h;
    if (nvs_open(SETTINGS_SYS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = cap;
        if (nvs_get_str(h, SETTINGS_SYS_NTP, out, &len) != ESP_OK) {
            out[0] = '\0';
        }
        nvs_close(h);
    }
    if (out[0] == '\0') {
        strlcpy(out, SETTINGS_NTP_DEFAULT, cap);
    }
    return strlen(out);
}

esp_err_t settings_save_ntp_host(const char *host)
{
    if (!host) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t len = strlen(host);
    if (len == 0 || len >= 64) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < len; i++) {
        const char c = host[i];
        if (!isalnum((unsigned char)c) && c != '.' && c != '-') {
            return ESP_ERR_INVALID_ARG;
        }
    }
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(SETTINGS_SYS_NS, NVS_READWRITE, &h), TAG, "nvs open");
    esp_err_t err = nvs_set_str(h, SETTINGS_SYS_NTP, host);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

int settings_low_batt_pct(void)
{
    int32_t v = 0;
    nvs_handle_t h;
    if (nvs_open(SETTINGS_SYS_NS, NVS_READONLY, &h) == ESP_OK) {
        esp_err_t err = nvs_get_i32(h, SETTINGS_SYS_LOW_BATT, &v);
        nvs_close(h);
        if (err == ESP_OK && v >= SETTINGS_LOW_BATT_MIN && v <= SETTINGS_LOW_BATT_MAX) {
            return (int)v;
        }
    }
    return SETTINGS_LOW_BATT_DEFAULT;
}

esp_err_t settings_save_low_batt_pct(int pct)
{
    if (pct < SETTINGS_LOW_BATT_MIN || pct > SETTINGS_LOW_BATT_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(SETTINGS_SYS_NS, NVS_READWRITE, &h), TAG, "nvs open");
    esp_err_t err = nvs_set_i32(h, SETTINGS_SYS_LOW_BATT, (int32_t)pct);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}
