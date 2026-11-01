#include "dns_hijack.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_netif.h"

static const char *TAG = "ap_dns";
static bool s_started;

/* 记一条查询日志, 便于排查手机探测行为 (名字截断到 48 字节)。
 * n 传问题段结束偏移 qend: 域名只能出现在 qend-4 之前。 */
static void dns_log_query(const uint8_t *req, int n, uint16_t qtype)
{
    char qname[52] = {0};
    size_t qo = 0;
    for (int off = 12; off < n - 4 && req[off] != 0 && qo < sizeof(qname) - 2;) {
        int len = req[off];
        if (qo > 0 && qo < sizeof(qname) - 2) {
            qname[qo++] = '.';
        }
        for (int k = 1; k <= len && off + k < n && qo < sizeof(qname) - 2; k++) {
            qname[qo++] = (char)req[off + k];
        }
        off += 1 + len;
    }
    ESP_LOGI(TAG, "dns q %s type=%u", qname, qtype);
}

static void dns_task(void *arg)
{
    (void)arg;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        ESP_LOGE(TAG, "dns socket failed");
        vTaskDelete(NULL);
    }

    struct sockaddr_in bind_addr = {
        .sin_family = AF_INET,
        .sin_port = htons(53),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        ESP_LOGE(TAG, "dns bind failed");
        close(fd);
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "dns hijack on :53");

    /* 标准 UDP DNS 查询上限 512B; 缓冲放宽到 600 以便完整收到超限包
     * 再明确丢弃 (截断包无法安全应答)。仅本任务使用, 放 static 省栈。 */
    static uint8_t req[600];
    static uint8_t resp[600 + 16];
    for (;;) {
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        int n = recvfrom(fd, req, sizeof(req), 0, (struct sockaddr *)&peer, &plen);
        if (n < 17 || n > 512) { /* 头 12 + 最短问题 5; 超长直接丢弃 */
            continue;
        }

        /* 只应答标准查询: QR=0 且 QDCOUNT=1 (多数客户端满足;
         * 多问题段应答需要逐段拷贝, 收益为零, 不做) */
        if ((req[2] & 0x80) != 0 || req[4] != 0 || req[5] != 1) {
            continue;
        }

        /* 沿 QNAME 的 label 链走到问题段末尾。问题段不允许压缩指针
         * (指针只能指向更早的域名), 高两位置位的长度字节按畸形丢弃。 */
        int off = 12;
        while (off < n && req[off] != 0) {
            if (req[off] & 0xC0) {
                off = -1;
                break;
            }
            off += 1 + req[off];
        }
        if (off < 0 || off + 1 + 4 > n) { /* 终结符 + qtype/qclass 越界 */
            continue;
        }
        const int qend = off + 1 + 4; /* 问题段结束处 = 应答区起点 */
        const uint16_t qtype = (uint16_t)((req[qend - 4] << 8) | req[qend - 3]);
        dns_log_query(req, qend, qtype);

        /* 只回填头 12B 的标志/计数, 问题段原样保留, 其后的附加段
         * (EDNS0 OPT 等) 一律丢弃: 把应答追加在 OPT 之后会得到
         * ANCOUNT 与实际记录错位的畸形包, 严格解析器直接拒收。 */
        memcpy(resp, req, (size_t)qend);
        resp[2] = 0x85; /* QR=1 AA=1 RD=1 */
        resp[3] = 0x80; /* RA=1, rcode 0 */
        resp[6] = 0;
        resp[7] = (uint8_t)(qtype == 1 ? 1 : 0); /* ANCOUNT */
        resp[8] = 0;
        resp[9] = 0; /* NSCOUNT */
        resp[10] = 0;
        resp[11] = 0; /* ARCOUNT */

        int out = qend;
        if (qtype == 1) {
            esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP");
            esp_netif_ip_info_t ip;
            uint32_t addr = 0;
            if (ap && esp_netif_get_ip_info(ap, &ip) == ESP_OK) {
                addr = ip.ip.addr;
            }
            /* clang-format off */
            uint8_t tail[] = {
                0xC0, 0x0C,             /* 指针指回问题区的域名 */
                0x00, 0x01, 0x00, 0x01, /* A / IN */
                0x00, 0x00, 0x00, 0x3C, /* TTL 60s */
                0x00, 0x04,             /* RDLENGTH 4 */
                (uint8_t)(addr & 0xFF), (uint8_t)(addr >> 8),
                (uint8_t)(addr >> 16), (uint8_t)(addr >> 24),
            };
            /* clang-format on */
            memcpy(&resp[out], tail, sizeof(tail));
            out += sizeof(tail);
        }
        sendto(fd, resp, out, 0, (struct sockaddr *)&peer, plen);
    }
}

esp_err_t wifi_dns_hijack_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    if (xTaskCreate(dns_task, "ap_dns", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    return ESP_OK;
}
