/**
 * @file portal.c
 * @brief 配网门户实现.
 *        - HTTP :80  — 页面模板 portal.html (EMBED_TXTFILES 嵌入),
 *          扫描行在 AP_ROWS 标记处流式拼入; "列表即选择器", 无独立 SSID 输入框
 *        - DNS  :53  — 所有查询解析到本机 192.168.4.1, 手机连上即弹门户
 *        - 各操作系统的联网探测 URL (generate_204 等) 302 回首页
 *        开放 AP 无加密, 凭据经 HTTP 明文发往设备, 属配网通行做法.
 */

#include "portal.h"

#include <stdatomic.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_check.h"
#include "esp_log.h"

#include "dns_hijack.h"
#include "wifi_mgr.h"
#include "http_util.h" /* 空闲打点 + body 读取 (与 settings 门户共用) */
#include "web_util.h"  /* html/json 转义 + 表单字段解析 */

static const char *TAG = "portal";
static httpd_handle_t s_httpd;

/* 最近一次 HTTP 请求时刻 (ms, 回绕安全): 配网空闲超时的依据之一 */
static _Atomic uint32_t s_last_req_ms;

bool portal_idle_ms(uint32_t idle_ms)
{
    if (!s_httpd) {
        return false; /* 没启动就没有"空闲"一说 */
    }
    return httpd_idle_for_ms(&s_last_req_ms, idle_ms);
}

/* ---------------- HTML 渲染 ---------------- */
/* 转义/表单解析工具在 web_util.h */

/* 页面模板 portal.html (同目录) 由 CMake EMBED_TXTFILES 嵌入 (NUL 结尾,
 * 符号名只取文件名: _binary_portal_html_*). 动态内容在标记处拼入:
 *   AP_ROWS 标记     -> 扫描到的网络行 (page_root)
 *   MSG_HEAD_END 标记 -> 标记之前的部分 (CSS + main 开头) 供结果页复用 */
extern const uint8_t _binary_portal_html_start[];
extern const uint8_t _binary_portal_html_end[];

#define AP_ROWS_MARK  "<!--AP_ROWS-->"
#define HEAD_END_MARK "<!--MSG_HEAD_END-->"

/* 行内图标 (内联 SVG, 无外部资源) */
#define SVG_LOCK \
    "<svg viewBox=\"0 0 24 24\" class=\"lk\"><path d=\"" \
    "M17 9V7a5 5 0 0 0-10 0v2H5v13h14V9h-2zm-8-2a3 3 0 0 1 6 0v2H9V7z\"/></svg>"
#define SVG_OPEN \
    "<svg viewBox=\"0 0 24 24\" class=\"lk\"><path d=\"" \
    "M12 4C7.3 4 3.4 6.9 2 11c1.4 4.1 5.3 7 10 7s8.6-2.9 10-7c-1.4-4.1-5.3-7-10-7" \
    "zm0 11.5a4.5 4.5 0 1 1 0-9 4.5 4.5 0 0 1 0 9" \
    "zm0-2a2.5 2.5 0 1 0 0-5 2.5 2.5 0 0 0 0 5z\"/></svg>"

#define AP_MAX_SHOWN 16 /* 渲染上限, 信号太差的基本连不上 */

/* 字符串发送在 http_util.h (httpd_send_str) */

static int rssi_bars(int rssi)
{
    if (rssi >= -55) return 4;
    if (rssi >= -67) return 3;
    if (rssi >= -80) return 2;
    return 1;
}

/* 同名 SSID 去重 (2.4G/5G 同名/mesh 很常见); 入参已按 RSSI 降序, 先见者最强.
 * 空 SSID (隐藏网络) 直接丢弃. 原地去重返回新数量. */
static int dedupe_aps(wifi_ap_record_t *recs, int n)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (recs[i].ssid[0] == '\0') {
            continue;
        }
        int dup = 0;
        for (int j = 0; j < m; j++) {
            if (strcmp((const char *)recs[i].ssid, (const char *)recs[j].ssid) == 0) {
                dup = 1;
                break;
            }
        }
        if (!dup) {
            recs[m++] = recs[i];
        }
    }
    return m;
}

/* ---------------- 扫描缓存 ---------------- */

/* page_root 只读缓存, 扫描仅在后台任务与 /rescan 里做 (扫描断流 ~1.5s).
 * scan_lock 串行化扫描, cache_lock 只护快照拷贝 (持有微秒级), 渲染不会被
 * 在途扫描卡住; 首屏赶不上扫描就显示空列表, 点刷新即得. */
static SemaphoreHandle_t s_scan_lock, s_cache_lock;
static wifi_ap_record_t s_aps[AP_MAX_SHOWN];
static int s_naps;

static void scan_publish(void)
{
    wifi_ap_record_t recs[20];
    int n = wifi_mgr_scan(recs, 20); /* 阻塞 ~1.5s */
    n = dedupe_aps(recs, n);
    if (n > AP_MAX_SHOWN) {
        n = AP_MAX_SHOWN;
    }
    xSemaphoreTake(s_cache_lock, portMAX_DELAY);
    memcpy(s_aps, recs, n * sizeof(recs[0]));
    s_naps = n;
    xSemaphoreGive(s_cache_lock);
    ESP_LOGI(TAG, "scan: %d network(s)", n);
}

/* 取一份扫描缓存快照: 拷贝后即可无锁渲染 */
static int cache_snapshot(wifi_ap_record_t *out)
{
    int n;
    xSemaphoreTake(s_cache_lock, portMAX_DELAY);
    memcpy(out, s_aps, sizeof(s_aps));
    n = s_naps;
    xSemaphoreGive(s_cache_lock);
    return n;
}

static void scan_task(void *arg)
{
    (void)arg;
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    scan_publish();
    xSemaphoreGive(s_scan_lock);
    vTaskDelete(NULL);
}

/* 流式发送: 模板头部 -> 逐 AP 行 -> 模板尾部, 不整页 malloc */
static esp_err_t page_root(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    ESP_LOGI(TAG, "GET %s", req->uri);

    const char *html = (const char *)_binary_portal_html_start;
    const char *mark = strstr(html, AP_ROWS_MARK);
    if (!mark) {
        ESP_LOGE(TAG, "portal.html missing AP_ROWS marker");
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, NULL);
    }

    wifi_ap_record_t recs[AP_MAX_SHOWN];
    int n = cache_snapshot(recs);

    httpd_resp_set_type(req, "text/html");
    ESP_RETURN_ON_ERROR(httpd_resp_send_chunk(req, html, mark - html), __func__, "head");

    for (int i = 0; i < n; i++) {
        char esc[33 * 6];
        web_html_escape((const char *)recs[i].ssid, esc, sizeof(esc));
        char row[1024]; /* esc 出现两次 + 内联 SVG, 最坏 ~750, 留余量 */
        int len = snprintf(row, sizeof(row),
                           "<label class=\"row\">"
                           "<input type=\"radio\" name=\"ssid\" value=\"%s\"%s%s>%s"
                           "<span class=\"n\">%s</span>"
                           "<span class=\"bars b%d\"><i></i><i></i><i></i><i></i></span>"
                           "</label>",
                           esc, i == 0 ? " checked" : "",
                           recs[i].authmode == WIFI_AUTH_OPEN ? " data-open=\"1\"" : "",
                           recs[i].authmode == WIFI_AUTH_OPEN ? SVG_OPEN : SVG_LOCK, esc,
                           rssi_bars(recs[i].rssi));
        if (len < 0 || (size_t)len >= sizeof(row)) {
            continue; /* 超长行(理论上不该有)跳过, 不致命 */
        }
        ESP_RETURN_ON_ERROR(httpd_send_str(req, row), __func__, "row");
    }
    if (n == 0) {
        char empty[160], empty_row[224];
        snprintf(empty, sizeof(empty), "%s", "未扫描到网络，点刷新重试");
        snprintf(empty_row, sizeof(empty_row), "<div class=\"empty\">%s</div>", empty);
        ESP_RETURN_ON_ERROR(httpd_send_str(req, empty_row), __func__, "empty");
    }

    ESP_RETURN_ON_ERROR(httpd_send_str(req, mark + strlen(AP_ROWS_MARK)), __func__, "tail");
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* 结果页: 复用模板 MSG_HEAD_END 之前的部分 (CSS + main 开头) + 消息片段 */
static esp_err_t page_msg(httpd_req_t *req, bool saved, const char *arg)
{
    const char *html = (const char *)_binary_portal_html_start;
    const char *mark = strstr(html, HEAD_END_MARK);
    if (!mark) {
        ESP_LOGE(TAG, "portal.html missing MSG_HEAD_END marker");
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, NULL);
    }

    httpd_resp_set_type(req, "text/html");
    ESP_RETURN_ON_ERROR(httpd_resp_send_chunk(req, html, mark - html), __func__, "head");
    char buf[640], escaped[256];
    if (saved) {
        char text[192];
        snprintf(text, sizeof(text), "已保存 %s，设备即将重启并连接", arg ? arg : "");
        web_html_escape(text, escaped, sizeof(escaped));
        snprintf(buf, sizeof(buf), "<div class=\"msg\"><h1>✓ 已保存</h1><p>%s</p></div>", escaped);
    } else {
        web_html_escape(arg ? arg : "", escaped, sizeof(escaped));
        snprintf(buf, sizeof(buf),
                 "<div class=\"msg\"><h1>保存失败</h1><p>%s</p><p class=\"note\">"
                 "<a href=\"/\">返回重试</a></p></div>",
                 escaped);
    }
    ESP_RETURN_ON_ERROR(httpd_send_str(req, buf), __func__, "msg");
    ESP_RETURN_ON_ERROR(httpd_send_str(req, "</main></body></html>"), __func__, "tail");
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* ---------------- 表单解析与保存 ---------------- */

static void schedule_reboot(void *arg)
{
    (void)arg;
    ESP_LOGW(TAG, "rebooting to apply wifi credentials");
    esp_restart();
}

/* 复用同一句柄: 重复保存不再累积未删除的一次性定时器 */
static esp_timer_handle_t s_reboot_timer;

static void arm_reboot_timer(void)
{
    if (s_reboot_timer) {
        esp_timer_stop(s_reboot_timer);
        esp_timer_delete(s_reboot_timer);
        s_reboot_timer = NULL;
    }
    const esp_timer_create_args_t timer = {
        .callback = schedule_reboot,
        .name = "reboot",
    };
    if (esp_timer_create(&timer, &s_reboot_timer) != ESP_OK) {
        ESP_LOGE(TAG, "reboot timer create failed");
        s_reboot_timer = NULL;
        return;
    }
    if (esp_timer_start_once(s_reboot_timer, 1500 * 1000) != ESP_OK) {
        ESP_LOGE(TAG, "reboot timer start failed");
        esp_timer_delete(s_reboot_timer);
        s_reboot_timer = NULL;
    }
}

static esp_err_t page_save(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    /* 超长/空 body 直接拒绝 (httpd_read_body 统一语义), 不再静默截断:
     * 截断的表单会把丢了一半的密码原样存进 NVS。 */
    char body[512] = {0};
    if (httpd_read_body(req, body, sizeof(body)) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, NULL);
    }

    char ssid[33] = {0}, pass[64] = {0}, manual[33] = {0};
    int slen = web_form_field(body, "ssid", ssid, sizeof(ssid));
    /* pass 字段缺失要记下来: 下面的手输名覆盖不能把这条错误冲掉,
     * 否则未初始化的 pass 会被当作密码存进 NVS */
    bool pass_present = web_form_field(body, "pass", pass, sizeof(pass)) >= 0;
    /* "其他网络"手输名优先 (隐藏网络/列表里没有的);
     * 选"其他网络"时 radio 的 ssid 为空串, 须先读手输名再判空 */
    const int manual_len = web_form_field(body, "ssid_manual", manual, sizeof(manual));
    if (manual_len > 0) {
        strlcpy(ssid, manual, sizeof(ssid));
        slen = manual_len;
    }
    /* 值过长/非法转义被拒 (-1) 且字段在: 明确报错 (web_form_field 不截断) */
    if (manual_len < 0 && web_form_has_field(body, "ssid_manual")) {
        return page_msg(req, false, "网络名过长（≤32 字节）");
    }
    if (slen < 0 && web_form_has_field(body, "ssid")) {
        return page_msg(req, false, "网络名过长（≤32 字节）");
    }
    if (!pass_present && web_form_has_field(body, "pass")) {
        return page_msg(req, false, "密码过长（≤63 字节）");
    }
    if (slen <= 0 || !pass_present) {
        /* 表单不完整时明确回显错误, 不假装保存成功去重定向 */
        return page_msg(req, false, "表单不完整：请选择网络并输入密码");
    }

    esp_err_t err = wifi_mgr_save_credentials(ssid, pass);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "credentials saved for \"%s\"", ssid);
        /* 先回包再重启: 1.5s 定时器, 给 httpd 时间把响应发完 */
        arm_reboot_timer();
        return page_msg(req, true, ssid);
    }
    return page_msg(req, false, esp_err_to_name(err));
}

/* 各系统联网探测路径 (及一切未匹配 GET) -> 302 首页, 触发"需要登录"弹窗.
 * Location 用绝对地址: 部分客户端 (尤其国产 ROM 的联网检测) 对相对路径不弹窗. */
static esp_err_t page_captive(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    char loc[32] = "http://192.168.4.1/";
    esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP");
    esp_netif_ip_info_t ip;
    if (ap && esp_netif_get_ip_info(ap, &ip) == ESP_OK) {
        char ipstr[16];
        esp_ip4addr_ntoa(&ip.ip, ipstr, sizeof(ipstr));
        snprintf(loc, sizeof(loc), "http://%s/", ipstr);
    }

    ESP_LOGI(TAG, "captive %s -> 302 %s", req->uri, loc);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", loc);
    return httpd_resp_send(req, NULL, 0);
}

/* 显式刷新: 扫一轮再 302 回 /. 等 ~1.5s 符合"刷新"语义 (用户主动要的) */
static esp_err_t page_rescan(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    ESP_LOGI(TAG, "GET %s", req->uri);
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    scan_publish();
    xSemaphoreGive(s_scan_lock);

    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/");
    return httpd_resp_send(req, NULL, 0);
}

/* 数据刷新: 扫一轮只回 JSON, 页面 JS 局部重填, 不整页刷新
 * (已选网络/已输密码不丢). 格式: [["ssid",bars,open],...] */
static esp_err_t page_scan_json(httpd_req_t *req)
{
    httpd_touch(&s_last_req_ms);
    ESP_LOGI(TAG, "GET %s", req->uri);
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    scan_publish();
    xSemaphoreGive(s_scan_lock);

    wifi_ap_record_t recs[AP_MAX_SHOWN];
    int n = cache_snapshot(recs);

    httpd_resp_set_type(req, "application/json");
    ESP_RETURN_ON_ERROR(httpd_send_str(req, "["), __func__, "open");
    for (int i = 0; i < n; i++) {
        char esc[33 * 2], row[256];
        web_json_escape((const char *)recs[i].ssid, esc, sizeof(esc));
        int len = snprintf(row, sizeof(row), "%s[\"%s\",%d,%d]", i ? "," : "", esc,
                           rssi_bars(recs[i].rssi), recs[i].authmode == WIFI_AUTH_OPEN);
        if (len < 0 || (size_t)len >= sizeof(row)) {
            continue; /* 超长行(理论上不该有)跳过, 不致命 */
        }
        ESP_RETURN_ON_ERROR(httpd_send_str(req, row), __func__, "row");
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* ---------------- 启动 ---------------- */

/* 注册内置 handler; 调用时 httpd 已启动 */
static esp_err_t register_handlers(void)
{
    static const httpd_uri_t root = {
        .uri = "/",
        .method = HTTP_GET,
        .handler = page_root,
    };
    static const httpd_uri_t rescan = {
        .uri = "/rescan",
        .method = HTTP_GET,
        .handler = page_rescan,
    };
    static const httpd_uri_t save = {
        .uri = "/save",
        .method = HTTP_POST,
        .handler = page_save,
    };
    static const httpd_uri_t scan_json = {
        .uri = "/scan.json",
        .method = HTTP_GET,
        .handler = page_scan_json,
    };
    /* 常见联网探测路径 (Android/Apple/Windows) */
    static const httpd_uri_t probes[] = {
        {.uri = "*/generate_204", .method = HTTP_GET, .handler = page_captive},
        {.uri = "*/gen_204", .method = HTTP_GET, .handler = page_captive},
        {.uri = "*/hotspot-detect.html", .method = HTTP_GET, .handler = page_captive},
        {.uri = "*/library/test/success.html", .method = HTTP_GET, .handler = page_captive},
        {.uri = "*/connecttest.txt", .method = HTTP_GET, .handler = page_captive},
        {.uri = "*/ncsi.txt", .method = HTTP_GET, .handler = page_captive},
    };
    /* 兜底: 任意未匹配的 GET 都 302 回首页 (httpd 按注册顺序匹配, 放最后) */
    static const httpd_uri_t catchall = {
        .uri = "*",
        .method = HTTP_GET,
        .handler = page_captive,
    };

    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &root), TAG, "root");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &rescan), TAG, "rescan");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &save), TAG, "save");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &scan_json), TAG, "scan.json");
    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &probes[i]), TAG, "probe");
    }
    return httpd_register_uri_handler(s_httpd, &catchall);
}

static void create_tasks(void)
{
    /* 手机还没连上来就先把第一轮扫完, 首屏大概率直接命中缓存 */
    if (xTaskCreate(scan_task, "portal_scan", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "scan task create failed");
    }
}

esp_err_t portal_start(void)
{
    if (s_httpd) {
        return ESP_OK;
    }
    atomic_store(&s_last_req_ms, httpd_now_ms());

    /* 先建锁再起 httpd: 手机一连上 AP 就可能打进探测请求,
     * handler 拿 NULL 锁会直接硬错 */
    s_scan_lock = xSemaphoreCreateMutex();
    s_cache_lock = xSemaphoreCreateMutex();
    esp_err_t err = (!s_scan_lock || !s_cache_lock) ? ESP_ERR_NO_MEM : ESP_OK;
    if (err == ESP_OK) {
        httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
        cfg.stack_size = 8192;     /* rescan 在 handler 里阻塞扫描, 栈留足 */
        cfg.max_uri_handlers = 20; /* 内置 4 个 + 6 个探测 + 兜底 */
        cfg.uri_match_fn = httpd_uri_match_wildcard;
        err = httpd_start(&s_httpd, &cfg);
    }
    if (err == ESP_OK) {
        err = register_handlers();
    }
    if (err != ESP_OK) {
        if (s_httpd) {
            httpd_stop(s_httpd);
            s_httpd = NULL;
        }
        if (s_scan_lock) {
            vSemaphoreDelete(s_scan_lock);
        }
        if (s_cache_lock) {
            vSemaphoreDelete(s_cache_lock);
        }
        s_scan_lock = s_cache_lock = NULL;
        return err;
    }

    create_tasks();
    if (wifi_dns_hijack_start() != ESP_OK) {
        ESP_LOGE(TAG, "dns hijack start failed");
    }
    return ESP_OK;
}
