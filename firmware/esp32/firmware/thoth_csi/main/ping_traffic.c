/* ping_traffic.c — high-rate CSI traffic generator.
 *
 * When the board is joined to an AP (wifi=<ssid>,<pass>), each UDP probe
 * to the gateway's closed discard port (:9) draws an ICMP port-
 * unreachable reply — one downlink frame per probe, and every frame lands
 * in the CSI callback (net_ap_addr() passes the BSSID filter). Result:
 * CSI_DATA at a steady, configurable rate while the board idles — no
 * second send-role board required, and the channel measured is the real
 * AP path a person walks through.
 *
 * Rate: NVS "thoth/ping_hz" (console `ping=<hz>`, `ping=0` disables,
 * `ping?` prints state). Live-applied — no reboot needed.
 */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"

#include "net_dash.h"
#include "ping_traffic.h"

static const char *TAG = "ping";

static TaskHandle_t s_task;
static volatile bool s_up;
static uint32_t s_sent;
static uint32_t s_hz = CONFIG_THOTH_CSI_PING_HZ;

uint32_t ping_traffic_rate(void)
{
    return s_hz;
}

uint32_t ping_traffic_sent(void)
{
    return s_sent;
}

bool ping_traffic_active(void)
{
    return s_up;
}

void ping_traffic_set_rate(uint32_t hz)
{
    if (hz > 200) hz = 200;
    s_hz = hz;
    nvs_handle_t h;
    if (nvs_open("thoth", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u32(h, "ping_hz", hz);
        nvs_commit(h);
        nvs_close(h);
    }
    printf("ping_hz=%lu%s\n", (unsigned long)hz, hz ? "" : " (disabled)");
}

static uint32_t nvs_hz(void)
{
    nvs_handle_t h;
    uint32_t hz = CONFIG_THOTH_CSI_PING_HZ;
    if (nvs_open("thoth", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, "ping_hz", &hz);
        nvs_close(h);
    }
    return hz;
}

/* Minimal DNS query ("aaa.com" A?) — gateways run a DNS forwarder on
 * :53 and reply 1:1 at full rate, unlike ICMP port-unreachable which
 * routers rate-limit (~1-2/s). Every reply is an AP→STA frame that
 * lands in the CSI callback. */
static uint8_t s_dns[] = {
    0x12,0x34, 0x01,0x00, 0x00,0x01, 0x00,0x00, 0x00,0x00, 0x00,0x00,
    0x03,'a','a','a', 0x03,'c','o','m', 0x00,
    0x00,0x01, 0x00,0x01
};

static uint16_t icmp_csum(const uint8_t *p, size_t len)
{
    uint32_t acc = 0;
    while (len > 1) { acc += (uint16_t)(p[0] << 8 | p[1]); p += 2; len -= 2; }
    if (len) acc += (uint16_t)(p[0] << 8);
    while (acc >> 16) acc = (acc & 0xFFFF) + (acc >> 16);
    return htons((uint16_t)~acc);
}

/* ICMP echo request — second downlink stimulus; echo replies are not
 * rate-limited the way unreachables are. SOCK_RAW is best-effort: if
 * lwIP raw is unavailable the DNS probes still carry the load. */
static int icmp_echo(int fd, const struct sockaddr_in *gw, uint16_t seq)
{
    uint8_t pkt[24] = {0};
    pkt[0] = 8;                         /* echo request */
    pkt[4] = 0x54; pkt[5] = 0x48;       /* id 'TH' */
    pkt[6] = (uint8_t)(seq >> 8); pkt[7] = (uint8_t)seq;
    uint16_t cs = icmp_csum(pkt, sizeof(pkt));
    pkt[2] = (uint8_t)(cs >> 8); pkt[3] = (uint8_t)cs;
    return sendto(fd, pkt, sizeof(pkt), 0,
                  (const struct sockaddr *)gw, sizeof(*gw));
}

static void ping_task(void *arg)
{
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    struct sockaddr_in gw = {
        .sin_family = AF_INET,
        .sin_port = htons(53),          /* gateway DNS — replies 1:1 */
    };
    if (!sta ||
        esp_netif_get_ip_info(sta, &ip) != ESP_OK || !ip.gw.addr) {
        ESP_LOGW(TAG, "no STA gateway — ping traffic off");
        s_up = false;
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    gw.sin_addr.s_addr = ip.gw.addr;
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
        ESP_LOGW(TAG, "socket failed");
        s_up = false;
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    /* Never block on RX — the replies we elicit are for the RF
     * front-end (CSI), the socket itself can drop them. */
    int rxbuf = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rxbuf, sizeof(rxbuf));
    struct timeval to = {.tv_sec = 0, .tv_usec = 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof(to));

    int rfd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    uint8_t drain[64];

    s_up = true;
    uint16_t seq = 0;
    ESP_LOGI(TAG, "gateway %s @ %lu Hz (dns%s)",
             ip4addr_ntoa((const ip4_addr_t *)&gw.sin_addr.s_addr),
             (unsigned long)s_hz, rfd >= 0 ? "+icmp" : "");
    while (s_up) {
        if (!s_hz) {                    /* ping=0 — idle, keep link only */
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        s_dns[0] = (uint8_t)(seq >> 8); s_dns[1] = (uint8_t)seq;
        sendto(fd, s_dns, sizeof(s_dns), 0,
               (struct sockaddr *)&gw, sizeof(gw));
        if (rfd >= 0) icmp_echo(rfd, &gw, seq);
        s_sent++;
        recv(fd, drain, sizeof(drain), MSG_DONTWAIT); /* drain any reply */
        if (rfd >= 0) recv(rfd, drain, sizeof(drain), MSG_DONTWAIT);
        seq++;
        uint32_t hz = s_hz;
        uint32_t ms = 1000 / (hz ? hz : 1);
        vTaskDelay(pdMS_TO_TICKS(ms < 1 ? 1 : ms));
    }
    close(fd);
    if (rfd >= 0) close(rfd);
    s_task = NULL;
    vTaskDelete(NULL);
}

void ping_traffic_start(void)
{
    if (s_task) return;
    s_hz = nvs_hz();            /* persisted `ping=` wins over Kconfig */
    if (!s_hz) return;
    xTaskCreate(ping_task, "ping_gw", 3072, NULL, 5, &s_task);
}

void ping_traffic_stop(void)
{
    s_up = false;
}
