/* net_dash.c — see net_dash.h */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mdns.h"
#include "nvs.h"
#include "sdkconfig.h"

#include "net_dash.h"
#include "net_sink.h"
#include "ping_traffic.h"
#include "role.h"
#include "scan_radio.h"

static const char *TAG = "net_dash";

volatile uint32_t g_csi_frames;
volatile uint8_t  g_csi_channel;
volatile bool     g_csi_sweep;

static char s_name[40] = "thoth-esp32";
static char s_role[8]  = "recv";
static char s_ssid[33];
static char s_ip[16];
static int  s_wifi_cfg = -1;          /* -1 unknown, 0 no, 1 yes */
static uint8_t s_ap_bssid[6];          /* zeroed while unassociated */
static httpd_handle_t s_httpd;
static bool s_mdns_up;

/* BSSID of the joined AP — the CSI filter accepts its frames so AP
 * traffic (beacons, ping replies) produces CSI_DATA. Zero MAC while
 * unassociated (the filter then only matches the send-role MAC). */
const uint8_t *net_ap_addr(void)
{
    static const uint8_t zero[6] = {0};
    return memcmp(s_ap_bssid, zero, 6) ? s_ap_bssid : NULL;
}

/* -- NVS helpers ------------------------------------------------------- */

static bool nvs_str(const char *key, char *out, size_t len)
{
    nvs_handle_t h;
    if (nvs_open("thoth", NVS_READONLY, &h) != ESP_OK) return false;
    size_t n = len;
    esp_err_t err = nvs_get_str(h, key, out, &n);
    nvs_close(h);
    return err == ESP_OK;
}

static void nvs_put_str(const char *key, const char *val)
{
    nvs_handle_t h;
    if (nvs_open("thoth", NVS_READWRITE, &h) != ESP_OK) return;
    if (val && *val) nvs_set_str(h, key, val);
    else nvs_erase_key(h, key);
    nvs_commit(h);
    nvs_close(h);
}

static void restart_soon(void)
{
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

/* -- identity ------------------------------------------------------------ */

void net_name_init(void)
{
    char label[32] = {0};
    if (!nvs_str("name", label, sizeof(label)) || !label[0]) {
        uint8_t mac[6];
        esp_read_mac(mac, ESP_MAC_BT);
        snprintf(label, sizeof(label), "esp32-%02x%02x", mac[4], mac[5]);
    }
    if (!strncmp(label, "thoth-", 6)) {
        snprintf(s_name, sizeof(s_name), "%s", label);
    } else {
        snprintf(s_name, sizeof(s_name), "thoth-%s", label);
    }
    g_thoth_device_name = s_name;
}

bool net_wifi_configured(void)
{
    if (s_wifi_cfg < 0) {
        s_ssid[0] = '\0';
        s_wifi_cfg = nvs_str("ssid", s_ssid, sizeof(s_ssid)) && s_ssid[0];
    }
    return s_wifi_cfg == 1;
}

/* Stored SSID ("" when none) — lazy NVS load via net_wifi_configured. */
const char *net_ssid(void)
{
    (void)net_wifi_configured();
    return s_ssid;
}

/* Current STA IPv4 ("" while unassociated). */
const char *net_ip(void)
{
    return s_ip;
}

bool net_sweep_enabled(void)
{
    char v[4] = {0};
    if (nvs_str("sweep", v, sizeof(v))) return v[0] == '1';
#if CONFIG_THOTH_CSI_SWEEP
    return true;
#else
    return false;
#endif
}

int net_sweep_channels(uint8_t *out, int max)
{
    char list[48] = {0};
    if (!nvs_str("chans", list, sizeof(list)) || !list[0]) {
        snprintf(list, sizeof(list), "%s", CONFIG_THOTH_CSI_SWEEP_CHANNELS);
    }
    int n = 0;
    for (char *p = list; *p && n < max;) {
        long ch = strtol(p, &p, 10);
        if (ch >= 1 && ch <= 13) out[n++] = (uint8_t)ch;
        while (*p && (*p < '0' || *p > '9')) p++;
    }
    return n;
}

/* -- HTTP dashboard ------------------------------------------------------ */

static const char DASH_HTML[] =
"<!doctype html><html><head><meta charset=utf-8>"
"<meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>thoth esp32</title><style>"
"body{font:15px system-ui,sans-serif;background:#f4f1ea;color:#2b2a26;margin:0;padding:24px}"
"h1{font-size:20px;margin:0 0 4px}.sub{color:#7a7468;margin-bottom:18px}"
".g{display:grid;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));gap:12px}"
".c{background:#fff;border:1px solid #e3ddd0;border-radius:10px;padding:12px}"
".k{font-size:11px;letter-spacing:.08em;text-transform:uppercase;color:#8a8376}"
".v{font-size:20px;margin-top:4px;font-variant-numeric:tabular-nums}"
"#chs span{display:inline-block;min-width:26px;text-align:center;margin:2px;padding:3px;"
"border-radius:5px;background:#ece6d9}#chs span.on{background:#a3502e;color:#fff}"
"</style></head><body><h1 id=n>thoth esp32</h1><div class=sub id=h></div>"
"<div class=g>"
"<div class=c><div class=k>role</div><div class=v id=role>-</div></div>"
"<div class=c><div class=k>csi frames/s</div><div class=v id=fps>-</div></div>"
"<div class=c><div class=k>channel</div><div class=v id=ch>-</div></div>"
"<div class=c><div class=k>sweep</div><div class=v id=sw>-</div></div>"
"<div class=c><div class=k>ip</div><div class=v id=ip>-</div></div>"
"<div class=c><div class=k>ap rssi</div><div class=v id=rssi>-</div></div>"
"<div class=c><div class=k>uptime</div><div class=v id=up>-</div></div>"
"<div class=c><div class=k>free heap</div><div class=v id=heap>-</div></div>"
"</div><p class=k style='margin-top:18px'>channels</p><div id=chs></div>"
"<script>let last=null;"
"async function t(){try{const s=await(await fetch('/api/v1/status')).json();"
"const $=i=>document.getElementById(i);$('n').textContent=s.name;"
"$('h').textContent=s.hostname+':'+s.port+'  \\u00b7  '+s.mac;"
"$('role').textContent=s.role;$('ch').textContent=s.channel;"
"$('sw').textContent=s.sweep?'on':'off';$('ip').textContent=s.ip||'-';"
"$('rssi').textContent=s.ap_rssi?s.ap_rssi+' dBm':'-';"
"$('up').textContent=Math.floor(s.uptime_s/60)+' min';"
"$('heap').textContent=Math.round(s.free_heap/1024)+' KB';"
"if(last){$('fps').textContent=((s.csi_frames-last.f)/((s.uptime_s-last.u)||1)).toFixed(0)}"
"last={f:s.csi_frames,u:s.uptime_s};"
"$('chs').innerHTML=Array.from({length:13},(_,i)=>`<span class=${i+1==s.channel?'on':''}>${i+1}</span>`).join('')"
"}catch(e){}}t();setInterval(t,1000)</script></body></html>";

static esp_err_t dash_get(httpd_req_t *r)
{
    httpd_resp_set_type(r, "text/html");
    return httpd_resp_send(r, DASH_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t status_get(httpd_req_t *r)
{
    char buf[480];
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_BT);
    wifi_ap_record_t ap;
    int rssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
    uint32_t sink_lines, sink_errs;
    net_sink_stats(&sink_lines, &sink_errs);
    int n = snprintf(buf, sizeof(buf),
        "{\"name\":\"%s\",\"hostname\":\"%s.local\",\"kind\":\"esp32\","
        "\"firmware\":\"thoth_csi\",\"role\":\"%s\",\"mac\":\"" MACSTR "\","
        "\"ip\":\"%s\",\"port\":%d,\"channel\":%u,\"sweep\":%s,"
        "\"csi_frames\":%lu,\"uptime_s\":%lld,\"free_heap\":%lu,"
        "\"sink_clients\":%d,\"sink_lines\":%lu,\"sink_errs\":%lu,"
        "\"ap_rssi\":%d,\"ping_hz\":%lu,\"ping_sent\":%lu}",
        s_name, s_name, s_role, MAC2STR(mac), s_ip, THOTH_HTTP_PORT,
        (unsigned)g_csi_channel, g_csi_sweep ? "true" : "false",
        (unsigned long)g_csi_frames,
        (long long)(esp_timer_get_time() / 1000000),
        (unsigned long)esp_get_free_heap_size(),
        net_sink_clients(), sink_lines, sink_errs, rssi,
        (unsigned long)ping_traffic_rate(),
        (unsigned long)ping_traffic_sent());
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(r, buf, n);
}

static void http_up(void)
{
    if (s_httpd) return;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = THOTH_HTTP_PORT;
    cfg.ctrl_port = THOTH_HTTP_PORT + 1;   /* internal UDP ctrl socket */
    cfg.stack_size = 6144;
    if (httpd_start(&s_httpd, &cfg) != ESP_OK) {
        ESP_LOGW(TAG, "httpd start failed");
        s_httpd = NULL;
        return;
    }
    const httpd_uri_t uris[] = {
        {.uri = "/",              .method = HTTP_GET, .handler = dash_get},
        {.uri = "/api/v1/status", .method = HTTP_GET, .handler = status_get},
        {.uri = "/api/status",    .method = HTTP_GET, .handler = status_get},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_httpd, &uris[i]);
    }
}

static void mdns_up(void)
{
    if (s_mdns_up) return;
    if (mdns_init() != ESP_OK) {
        ESP_LOGW(TAG, "mdns init failed");
        return;
    }
    mdns_hostname_set(s_name);
    mdns_instance_name_set(s_name);
    mdns_txt_item_t txt[] = {
        {"kind", "esp32"}, {"role", s_role}, {"path", "/"},
    };
    mdns_service_add(s_name, "_thoth", "_tcp", THOTH_HTTP_PORT, txt, 3);
    mdns_service_add(s_name, "_http", "_tcp", THOTH_HTTP_PORT, txt, 3);
    s_mdns_up = true;
}

/* GOT_IP bookkeeping is heavy — httpd_start + mdns_init + ping task +
 * printf — far beyond the ~2.8KB sys_evt stack (crashed as a stack
 * protection fault on every join). The handler only captures the event
 * payload and wakes a worker task which does the real work in its own
 * stack. */
static TaskHandle_t s_join_task;
static esp_ip4_addr_t s_join_ip;

static void join_worker(void *arg)
{
    ip_event_got_ip_t e = {0};
    e.ip_info.ip = s_join_ip;
    snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e.ip_info.ip));
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        memcpy(s_ap_bssid, ap.bssid, sizeof(s_ap_bssid));
    }
    uint8_t ch = 0;
    wifi_second_chan_t sc;
    if (esp_wifi_get_channel(&ch, &sc) == ESP_OK) g_csi_channel = ch;
    http_up();
    mdns_up();
    net_sink_start();
    ping_traffic_start();
    /* Hosts surface the hostname/IP on the device card. */
    scan_logf("NET_DATA,%s,%s.local,%d,%u", s_ip, s_name,
              THOTH_HTTP_PORT, (unsigned)ch);
    scan_emit_self(s_role);   /* self line now carries ssid+ip */
    ESP_LOGI(TAG, "dashboard http://%s.local:%d (%s)", s_name,
             THOTH_HTTP_PORT, s_ip);
    s_join_task = NULL;
    vTaskDelete(NULL);
}

static void on_net_event(void *arg, esp_event_base_t base, int32_t id,
                         void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_ip[0] = '\0';
        memset(s_ap_bssid, 0, sizeof(s_ap_bssid));
        ping_traffic_stop();
        /* Reconnect in the event task is just a driver call — cheap.
         * scan_emit_self (printf) stays in the worker-less path too but
         * a single CSV line is small enough for sys_evt. */
        scan_emit_self(s_role);
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        s_join_ip = e->ip_info.ip;
        if (!s_join_task) {
            xTaskCreate(join_worker, "net_join", 4096, NULL, 5,
                        &s_join_task);
        }
    }
}

void net_dash_start(const char *role)
{
    snprintf(s_role, sizeof(s_role), "%s", role);
    if (!net_wifi_configured()) {
        ESP_LOGI(TAG, "no wifi credentials — dashboard off (wifi=<ssid>,<pass>)");
        return;
    }
    char pass[65] = {0};
    nvs_str("pass", pass, sizeof(pass));
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
                               on_net_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                               on_net_event, NULL);
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta) esp_netif_set_hostname(sta, s_name);
    wifi_config_t wc = {0};
    strncpy((char *)wc.sta.ssid, s_ssid, sizeof(wc.sta.ssid));
    strncpy((char *)wc.sta.password, pass, sizeof(wc.sta.password));
    wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wc.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    esp_wifi_connect();
    ESP_LOGI(TAG, "joining '%s' as %s", s_ssid, s_name);
}

/* -- console ------------------------------------------------------------- */

bool net_console_cmd(const char *line)
{
    if (!strncmp(line, "name=", 5)) {
        nvs_put_str("name", line + 5);
        printf("name persisted — restarting\n");
        restart_soon();
        return true;
    }
    if (!strcmp(line, "name?")) {
        printf("name=%s\n", s_name);
        return true;
    }
    if (!strcmp(line, "wifi?")) {
        printf("wifi ssid=%s ip=%s dashboard=http://%s.local:%d\n",
               net_wifi_configured() ? s_ssid : "-",
               s_ip[0] ? s_ip : "-", s_name, THOTH_HTTP_PORT);
        return true;
    }
    if (!strncmp(line, "wifi=", 5)) {
        const char *v = line + 5;
        char ssid[33] = {0};
        const char *comma = strchr(v, ',');
        size_t n = comma ? (size_t)(comma - v) : strlen(v);
        if (n >= sizeof(ssid)) n = sizeof(ssid) - 1;
        memcpy(ssid, v, n);
        nvs_put_str("ssid", ssid);
        nvs_put_str("pass", comma ? comma + 1 : "");
        printf(ssid[0] ? "wifi persisted — restarting\n"
                       : "wifi cleared — restarting\n");
        restart_soon();
        return true;
    }
    if (!strncmp(line, "sweep=", 6)) {
        nvs_put_str("sweep", line[6] == '1' ? "1" : "0");
        printf("sweep=%c persisted — restarting\n", line[6] == '1' ? '1' : '0');
        restart_soon();
        return true;
    }
    if (!strncmp(line, "chans=", 6)) {
        nvs_put_str("chans", line + 6);
        printf("chans persisted — restarting\n");
        restart_soon();
        return true;
    }
    if (!strncmp(line, "sink=", 5)) {
        /* sink=1 / sink=0 — enable/disable the :5003 line stream. */
        net_sink_set(line + 5, 0);
        printf("sink=%s\n", net_sink_target());
        return true;
    }
    if (!strcmp(line, "sink?")) {
        printf("sink=%s connected=%d\n", net_sink_target(),
               net_sink_clients());
        return true;
    }
    if (!strncmp(line, "ping=", 5)) {
        ping_traffic_set_rate((uint32_t)strtoul(line + 5, NULL, 10));
        return true;
    }
    if (!strcmp(line, "ping?")) {
        printf("ping_hz=%lu active=%d sent=%lu\n",
               (unsigned long)ping_traffic_rate(),
               (int)ping_traffic_active(),
               (unsigned long)ping_traffic_sent());
        return true;
    }
    if (!strcmp(line, "self?")) {
        scan_emit_self(s_role);
        return true;
    }
    if (!strcmp(line, "sweep?")) {
        uint8_t ch[14];
        int n = net_sweep_channels(ch, 14);
        printf("sweep=%d active=%d chans=", net_sweep_enabled(), g_csi_sweep);
        for (int i = 0; i < n; i++) printf(i ? ",%u" : "%u", ch[i]);
        printf(" dwell_ms=%d\n", CONFIG_THOTH_CSI_SWEEP_DWELL_MS);
        return true;
    }
    return false;
}
