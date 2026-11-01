/**
 * @file wifi_mgr.c
 * @brief WiFi 管理. 凭据存 NVS (namespace "wifi", key "ssid"/"pass").
 *        STA: 阻塞式连接, 事件组等 IP/断开.
 *        配网: APSTA 模式, 开放 AP "inkdesk-XXXX" (192.168.4.1),
 *        网页与 DNS 劫持在 portal 模块.
 */

#include "wifi_mgr.h"

#include <stdatomic.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_mac.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_check.h"
#include "esp_log.h"

#include "portal.h"

#define WIFI_NVS_NS             "wifi"
#define WIFI_NVS_SSID           "ssid"
#define WIFI_NVS_PASS           "pass"
#define WIFI_NVS_PASS_MAX       64
#define WIFI_NVS_FAILS          "fails"
#define WIFI_CONNECT_TIMEOUT_MS 15000
#define WIFI_FAIL_FALLBACK      3 /* 连续开机连不上这么多次 -> 自动回配网 */

#define EV_CONNECTED_BIT BIT0
#define EV_FAIL_BIT      BIT1

static const char *TAG = "wifi_mgr";

static EventGroupHandle_t s_ev;
static char s_ap_name[20];
/* s_ip_str / s_ssid 的跨任务契约: 只在事件任务 (GOT_IP) / sta_connect
 * (主任务) 写一次且只写一次, 读者在收到 CONNECTED 事件位之后才访问
 * (事件组提供 happens-before), 短串在 32 位平台上单字写入可见。
 * 换言之: 不允许连接成功后再改写这两个串。 */
static char s_ip_str[16]; /* "255.255.255.255" 刚好 16 */
static char s_ssid[33];
static bool s_nvs_initialized;
static atomic_int s_ap_clients; /* 配网 AP 已关联的客户端数 (事件任务写, 主任务读) */

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_ev, EV_CONNECTED_BIT);
        xEventGroupSetBits(s_ev, EV_FAIL_BIT);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = data;
        esp_ip4addr_ntoa(&ev->ip_info.ip, s_ip_str, sizeof(s_ip_str));
        xEventGroupSetBits(s_ev, EV_CONNECTED_BIT);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        atomic_fetch_add(&s_ap_clients, 1);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        if (atomic_load(&s_ap_clients) > 0) {
            atomic_fetch_sub(&s_ap_clients, 1);
        }
    }
}

esp_err_t wifi_mgr_nvs_init(void)
{
    if (s_nvs_initialized) return ESP_OK;
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), __func__, "nvs erase");
        err = nvs_flash_init();
    }
    if (err == ESP_OK) s_nvs_initialized = true;
    return err;
}

static bool wifi_load_credentials(char *ssid, size_t ssid_len, char *pass, size_t pass_len)
{
    nvs_handle_t h;
    if (nvs_open(WIFI_NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len = ssid_len;
    bool ok = (nvs_get_str(h, WIFI_NVS_SSID, ssid, &len) == ESP_OK);
    len = pass_len;
    ok = ok && (nvs_get_str(h, WIFI_NVS_PASS, pass, &len) == ESP_OK);
    nvs_close(h);
    return ok;
}

/* 连接失败计数 (NVS): 连上清零; 满 WIFI_FAIL_FALLBACK 次自动回配网 */
static void fail_count_set(uint8_t v)
{
    nvs_handle_t h;
    if (nvs_open(WIFI_NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_u8(h, WIFI_NVS_FAILS, v);
    nvs_commit(h);
    nvs_close(h);
}

static uint8_t fail_count_bump(void)
{
    nvs_handle_t h;
    uint8_t n = 0;
    if (nvs_open(WIFI_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_get_u8(h, WIFI_NVS_FAILS, &n); /* 无 key 时 n 保持 0 */
        if (n < 255) {
            n++;
        }
        nvs_set_u8(h, WIFI_NVS_FAILS, n);
        nvs_commit(h);
        nvs_close(h);
    }
    return n;
}

/* 可恢复地检查 WiFi 栈调用: 记日志并走 FAILED 分支 (页面会提示), 不 panic.
 * 电池设备上 panic 重启循环会一直耗电, 初始化类错误应能落到"离线显示"。 */
#define WIFI_TRY(call, what)                                                  \
    do {                                                                      \
        esp_err_t err_ = (call);                                              \
        if (err_ != ESP_OK) {                                                 \
            ESP_LOGE(TAG, "%s: %s", (what), esp_err_to_name(err_));           \
            return WIFI_MGR_FAILED;                                           \
        }                                                                     \
    } while (0)

/* STA 模式下发起连接并等结果 */
static wifi_mgr_state_t sta_connect(const char *ssid, const char *pass)
{
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.sta.ssid, ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, pass, sizeof(cfg.sta.password));
    WIFI_TRY(esp_wifi_set_mode(WIFI_MODE_STA), "set_mode sta");
    WIFI_TRY(esp_wifi_set_config(WIFI_IF_STA, &cfg), "set_config sta");
    WIFI_TRY(esp_wifi_start(), "start");

    xEventGroupClearBits(s_ev, EV_CONNECTED_BIT | EV_FAIL_BIT);
    ESP_LOGI(TAG, "connecting to \"%s\" ...", ssid);
    if (esp_wifi_connect() != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_connect rejected");
        return WIFI_MGR_FAILED;
    }

    EventBits_t bits = xEventGroupWaitBits(s_ev, EV_CONNECTED_BIT | EV_FAIL_BIT, pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_MS));
    if (bits & EV_CONNECTED_BIT) {
        ESP_LOGI(TAG, "connected, ip=%s rssi=%d", s_ip_str, wifi_mgr_rssi());
        return WIFI_MGR_CONNECTED;
    }
    ESP_LOGW(TAG, "connect failed/timeout");
    return WIFI_MGR_FAILED;
}

/* AP 名取 MAC 后两字节; prefix 区分配网 (inkdesk) 与配置模式 (inkdesk-cfg) */
static esp_err_t set_ap_name(const char *prefix)
{
    uint8_t mac[6] = {0};
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP), TAG, "read mac");
    snprintf(s_ap_name, sizeof(s_ap_name), "%s-%02X%02X", prefix, mac[4], mac[5]);
    return ESP_OK;
}

/* WiFi 栈公共初始化: NVS / netif / 事件 / STA+AP netif / DNS 选项。
 * 配网扫描需要 APSTA, 配置模式可能先连 STA, 所以两个 netif 都建好。
 * 幂等: netif/事件循环/事件组只能建一次, 重复调用直接返回成功
 * (而不是在 esp_event_loop_create_default 处报错)。 */
static bool s_core_inited;

static esp_err_t wifi_core_init(void)
{
    if (s_core_inited) {
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(wifi_mgr_nvs_init(), TAG, "nvs init");
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif init");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");
    s_ev = xEventGroupCreate();
    if (!s_ev) {
        return ESP_ERR_NO_MEM;
    }

    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
                                                   wifi_event_handler, NULL),
                        TAG, "register disc");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                   wifi_event_handler, NULL),
                        TAG, "register gotip");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STACONNECTED,
                                                   wifi_event_handler, NULL),
                        TAG, "register apconn");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STADISCONNECTED,
                                                   wifi_event_handler, NULL),
                        TAG, "register apdisc");

    ESP_RETURN_ON_ERROR(set_ap_name("inkdesk"), TAG, "ap name");
    if (!esp_netif_create_default_wifi_sta()) {
        return ESP_ERR_NO_MEM;
    }
    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
    if (!ap_netif) {
        return ESP_ERR_NO_MEM;
    }

    /* DHCP 把自己 (192.168.4.1) 作为 DNS 下发, 手机的探测域名才会
     * 解析到本机 -> DNS 劫持 -> 探测 302 -> 弹出门户. 不设的话部分
     * 手机只标"无法上网"而不弹页. */
    esp_netif_ip_info_t ap_ip;
    if (esp_netif_get_ip_info(ap_netif, &ap_ip) == ESP_OK) {
        uint32_t dns = ap_ip.ip.addr;
        esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &dns,
                               sizeof(dns));
        ESP_LOGI(TAG, "ap dns option set");
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "wifi init");
    s_core_inited = true;
    return ESP_OK;
}

/* 启动 AP; mode=APSTA 供配网扫描, AP 供配置页 (无 STA 依赖) */
static esp_err_t start_ap(wifi_mode_t mode, wifi_auth_mode_t auth)
{
    atomic_store(&s_ap_clients, 0);
    wifi_config_t ap_cfg = {
        .ap =
            {
                .ssid_len = 0, /* 下面 strlen 填 */
                .channel = 1,
                .authmode = auth,
                .max_connection = 4,
                .ssid_hidden = 0,
            },
    };
    strlcpy((char *)ap_cfg.ap.ssid, s_ap_name, sizeof(ap_cfg.ap.ssid));
    ap_cfg.ap.ssid_len = strlen(s_ap_name);

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(mode), TAG, "set_mode ap");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg), TAG, "set_config ap");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start ap");
    ESP_LOGI(TAG, "AP \"%s\" started on 192.168.4.1", s_ap_name);
    return ESP_OK;
}

/* 进配网: APSTA (留 STA 接口供扫描), 开放 AP. 进来即清失败计数, 避免
 * 临时断网把设备锁死在配网态; 密码错等持久故障会重新攒满次数再回来. */
static wifi_mgr_state_t enter_provisioning(void)
{
    fail_count_set(0);
    if (start_ap(WIFI_MODE_APSTA, WIFI_AUTH_OPEN) != ESP_OK) {
        return WIFI_MGR_FAILED;
    }

    esp_err_t err = portal_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "portal_start: %s", esp_err_to_name(err));
        esp_wifi_stop();
        return WIFI_MGR_FAILED;
    }
    return WIFI_MGR_PROVISIONING;
}

wifi_mgr_state_t wifi_mgr_start(bool force_provisioning)
{
    esp_err_t err = wifi_core_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi init: %s", esp_err_to_name(err));
        return WIFI_MGR_FAILED;
    }

    char ssid[33] = {0}, pass[WIFI_NVS_PASS_MAX] = {0};
    if (!force_provisioning && wifi_load_credentials(ssid, sizeof(ssid), pass, sizeof(pass))) {
        wifi_mgr_state_t st = sta_connect(ssid, pass);
        if (st == WIFI_MGR_CONNECTED) {
            fail_count_set(0);
            return st;
        }
        uint8_t fails = fail_count_bump();
        if (fails >= WIFI_FAIL_FALLBACK) {
            ESP_LOGW(TAG, "%u consecutive connect failures, back to provisioning", fails);
            esp_wifi_stop(); /* STA 已启动, 换 APSTA 前先停 */
            return enter_provisioning();
        }
        return st;
    }

    return enter_provisioning();
}

/* 配置 AP: 无 STA 依赖, 只等手机连上来打开 settings 网页 */
static esp_err_t start_setup_ap(void)
{
    esp_err_t err = set_ap_name("inkdesk-cfg");
    if (err != ESP_OK) {
        return err;
    }
    return start_ap(WIFI_MODE_AP, WIFI_AUTH_OPEN);
}

wifi_mgr_state_t wifi_mgr_start_config(void)
{
    esp_err_t err = wifi_core_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi config init: %s", esp_err_to_name(err));
        return WIFI_MGR_FAILED;
    }

    char ssid[33] = {0}, pass[WIFI_NVS_PASS_MAX] = {0};
    if (wifi_load_credentials(ssid, sizeof(ssid), pass, sizeof(pass))) {
        ESP_LOGI(TAG, "config mode: trying STA \"%s\"", ssid);
        if (sta_connect(ssid, pass) == WIFI_MGR_CONNECTED) {
            fail_count_set(0);
            return WIFI_MGR_CONNECTED;
        }
        ESP_LOGW(TAG, "config mode: STA failed, falling back to AP");
        esp_wifi_stop(); /* STA 已启动, 换 AP 前先停 */
    }

    if (start_setup_ap() != ESP_OK) {
        return WIFI_MGR_FAILED;
    }
    return WIFI_MGR_SETUP_AP;
}

bool wifi_mgr_has_credentials(void)
{
    char ssid[33] = {0}, pass[WIFI_NVS_PASS_MAX] = {0};
    return wifi_load_credentials(ssid, sizeof(ssid), pass, sizeof(pass));
}

int wifi_mgr_rssi(void)
{
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return 0;
    }
    return ap.rssi;
}

const char *wifi_mgr_ssid(void)
{
    return s_ssid;
}

const char *wifi_mgr_ip(void)
{
    return s_ip_str;
}

const char *wifi_mgr_ap_name(void)
{
    return s_ap_name;
}

int wifi_mgr_ap_client_count(void)
{
    return atomic_load(&s_ap_clients);
}

esp_err_t wifi_mgr_get_password(char *out, size_t cap)
{
    if (!out || cap == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    out[0] = '\0';
    char ssid[33] = {0};
    char pass[WIFI_NVS_PASS_MAX] = {0};
    if (!wifi_load_credentials(ssid, sizeof(ssid), pass, sizeof(pass))) {
        return ESP_ERR_NOT_FOUND;
    }
    const size_t len = strlen(pass);
    if (len >= cap) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(out, pass, len + 1);
    return ESP_OK;
}

esp_err_t wifi_mgr_save_credentials(const char *ssid, const char *pass)
{
    if (!ssid || !pass || !*ssid || strlen(ssid) > 32 || strlen(pass) > 63) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(WIFI_NVS_NS, NVS_READWRITE, &h), __func__, "nvs open");
    esp_err_t err = nvs_set_str(h, WIFI_NVS_SSID, ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(h, WIFI_NVS_PASS, pass);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

int wifi_mgr_scan(wifi_ap_record_t *records, int max)
{
    if (!records || max <= 0) {
        return 0;
    }
    wifi_scan_config_t scan_cfg = {
        .show_hidden = false,
    };
    /* APSTA 模式下阻塞扫描 (~1.5s), 结果按 RSSI 降序 */
    if (esp_wifi_scan_start(&scan_cfg, true) != ESP_OK) {
        return 0;
    }
    uint16_t n = max;
    if (esp_wifi_scan_get_ap_records(&n, records) != ESP_OK) {
        return 0;
    }
    return n;
}
