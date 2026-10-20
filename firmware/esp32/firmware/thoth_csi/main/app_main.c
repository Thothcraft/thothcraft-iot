/* thoth_csi — unified ESP32-C6 CSI firmware.
 *
 * One binary, two roles:
 *   send — ESP-NOW probe broadcaster on the sensing channel + BLE beacon
 *   recv — CSI capture -> UART CSI_DATA + radio-environment scan
 *          (WIFI_DATA/BLE_DATA/SELF_DATA) feeding whispy-sensor-csi
 *
 * Role: NVS "thoth/role" wins, else Kconfig THOTH_CSI_ROLE_*.
 * Flip over the serial console: `role=send` / `role=recv`.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

#include "nvs_flash.h"

#include "esp_mac.h"
#include "rom/ets_sys.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "role.h"
#include "scan_radio.h"
#include "ble_adv.h"
#include "zb_radio.h"
#include "net_dash.h"

#if CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32C6
    #define CONFIG_WIFI_BAND_MODE   WIFI_BAND_MODE_2G_ONLY
    #define CONFIG_WIFI_2G_BANDWIDTHS           WIFI_BW_HT20
    #define CONFIG_WIFI_5G_BANDWIDTHS           WIFI_BW_HT20
    #define CONFIG_WIFI_2G_PROTOCOL             WIFI_PROTOCOL_11N
    #define CONFIG_WIFI_5G_PROTOCOL             WIFI_PROTOCOL_11N
    #define CONFIG_ESP_NOW_PHYMODE           WIFI_PHY_MODE_HT20
#else
    #define CONFIG_WIFI_BANDWIDTH           WIFI_BW_HT40
#endif
#define CONFIG_ESP_NOW_RATE             WIFI_PHY_RATE_MCS0_LGI
#define CONFIG_SEND_FREQUENCY           CONFIG_THOTH_CSI_PROBE_RATE_HZ

#define CONFIG_FORCE_GAIN                   1
#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32C3 || CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32C6
    #define CONFIG_GAIN_CONTROL                 1
#endif

static const uint8_t CONFIG_CSI_SEND_MAC[] = {0x1a, 0x00, 0x00, 0x00, 0x00, 0x00};
static const char *TAG = "thoth_csi";

/* ESP-NOW probe payload. Every probe announces the sweep schedule so
 * receivers hop in lockstep: hop to `next_ch` in `remain_ms`. A non-
 * sweeping sender announces next_ch == ch and remain_ms == 0xFFFF. */
typedef struct __attribute__((packed)) {
    uint32_t count;
    uint8_t  magic[2];          /* 'T','C' */
    uint8_t  ch;
    uint8_t  next_ch;
    uint16_t remain_ms;
} csi_probe_t;

static inline int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

/* --------------------------------------------------------------------
 * Shared Wi-Fi init — identical for both roles: STA, fixed sensing
 * channel, HT20, no PS, shared 1a:00:.. ESP-NOW identity MAC.
 * ------------------------------------------------------------------ */
static void wifi_init(csi_role_t role)
{
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_netif_init());
    esp_netif_create_default_wifi_sta();   /* DHCP for the optional AP link */
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

#if CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32C6
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_band_mode(CONFIG_WIFI_BAND_MODE);
    wifi_protocols_t protocols = {
        .ghz_2g = CONFIG_WIFI_2G_PROTOCOL
    };
    ESP_ERROR_CHECK(esp_wifi_set_protocols(ESP_IF_WIFI_STA, &protocols));
    wifi_bandwidths_t bandwidth = {
        .ghz_2g = CONFIG_WIFI_2G_BANDWIDTHS
    };
    ESP_ERROR_CHECK(esp_wifi_set_bandwidths(ESP_IF_WIFI_STA, &bandwidth));
#else
    ESP_ERROR_CHECK(esp_wifi_set_bandwidth(ESP_IF_WIFI_STA, CONFIG_WIFI_BANDWIDTH));
    ESP_ERROR_CHECK(esp_wifi_start());
#endif

#if CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32C3 || CONFIG_IDF_TARGET_ESP32S3
    ESP_ERROR_CHECK(esp_wifi_config_espnow_rate(ESP_IF_WIFI_STA, CONFIG_ESP_NOW_RATE));
#endif
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

#if CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32C6
    ESP_ERROR_CHECK(esp_wifi_set_channel(CONFIG_THOTH_CSI_CHANNEL, WIFI_SECOND_CHAN_NONE));
#else
    if (CONFIG_WIFI_BANDWIDTH == WIFI_BW_HT20) {
        ESP_ERROR_CHECK(esp_wifi_set_channel(CONFIG_THOTH_CSI_CHANNEL, WIFI_SECOND_CHAN_NONE));
    } else {
        ESP_ERROR_CHECK(esp_wifi_set_channel(CONFIG_THOTH_CSI_CHANNEL, WIFI_SECOND_CHAN_BELOW));
    }
#endif
    g_csi_channel = CONFIG_THOTH_CSI_CHANNEL;
    /* Only the sender wears the shared ESP-NOW identity MAC; receivers
     * keep their factory MAC so several can join the same AP. */
    if (role == CSI_ROLE_SEND) {
        ESP_ERROR_CHECK(esp_wifi_set_mac(WIFI_IF_STA, CONFIG_CSI_SEND_MAC));
    }
}

/* --------------------------------------------------------------------
 * Sender role — ESP-NOW probe broadcast.
 * ------------------------------------------------------------------ */
static void wifi_esp_now_init(esp_now_peer_info_t peer)
{
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_set_pmk((uint8_t *)"pmk1234567890123"));
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));
#if CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32C6
    esp_now_rate_config_t rate_config = {
        .phymode = CONFIG_ESP_NOW_PHYMODE,
        .rate = CONFIG_ESP_NOW_RATE,
        .ersu = false,
        .dcm = false
    };
    ESP_ERROR_CHECK(esp_now_set_peer_rate_config(peer.peer_addr, &rate_config));
#endif
}

static void sender_run(void)
{
    esp_now_peer_info_t peer = {
        .channel   = 0,             /* current channel — follows hops */
        .ifidx     = WIFI_IF_STA,
        .encrypt   = false,
        .peer_addr = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff},
    };
    wifi_esp_now_init(peer);

    /* BLE identity beacon ("thoth-<name>" + owner tag). */
    ble_adv_init();

    uint8_t chans[14];
    int nch = 0;
    if (g_csi_sweep) {
        nch = net_sweep_channels(chans, 14);
        if (nch < 2) g_csi_sweep = false;
    }
    int idx = 0;
    uint8_t ch = CONFIG_THOTH_CSI_CHANNEL;
    if (g_csi_sweep) {
        ch = chans[0];
        esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    }
    int64_t dwell_end = now_ms() + CONFIG_THOTH_CSI_SWEEP_DWELL_MS;

    ESP_LOGI(TAG, "================ CSI SEND ================");
    ESP_LOGI(TAG, "wifi_channel: %d, sweep: %d (%d ch, %d ms), send_frequency: %d, mac: " MACSTR,
             ch, g_csi_sweep, nch, CONFIG_THOTH_CSI_SWEEP_DWELL_MS,
             CONFIG_SEND_FREQUENCY, MAC2STR(CONFIG_CSI_SEND_MAC));

    csi_probe_t probe = {.magic = {'T', 'C'}};
    for (uint32_t count = 0; ;++count) {
        int64_t now = now_ms();
        if (g_csi_sweep && now >= dwell_end) {
            idx = (idx + 1) % nch;
            ch = chans[idx];
            esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
            dwell_end = now + CONFIG_THOTH_CSI_SWEEP_DWELL_MS;
        } else if (!g_csi_sweep && (count % 100) == 0) {
            wifi_second_chan_t sc;
            esp_wifi_get_channel(&ch, &sc);   /* AP channel when joined */
        }
        probe.count = count;
        probe.ch = ch;
        probe.next_ch = g_csi_sweep ? chans[(idx + 1) % nch] : ch;
        probe.remain_ms = g_csi_sweep ? (uint16_t)(dwell_end - now) : 0xFFFF;
        esp_err_t ret = esp_now_send(peer.peer_addr, (const uint8_t *)&probe, sizeof(probe));
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "free_heap: %ld <%s> ESP-NOW send error",
                     esp_get_free_heap_size(), esp_err_to_name(ret));
        } else {
            g_csi_frames++;
        }
        g_csi_channel = ch;
        usleep(1000 * 1000 / CONFIG_SEND_FREQUENCY);
    }
}

/* --------------------------------------------------------------------
 * Receiver role — CSI capture + radio-environment scan to UART.
 * ------------------------------------------------------------------ */
typedef struct
{
    unsigned : 32; /**< reserved */
    unsigned : 32; /**< reserved */
    unsigned : 32; /**< reserved */
    unsigned : 32; /**< reserved */
    unsigned : 32; /**< reserved */
#if CONFIG_IDF_TARGET_ESP32S2
    unsigned : 32; /**< reserved */
#elif CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32C3 || CONFIG_IDF_TARGET_ESP32C5 ||CONFIG_IDF_TARGET_ESP32C6
    unsigned : 16; /**< reserved */
    unsigned fft_gain : 8;
    unsigned agc_gain : 8;
    unsigned : 32; /**< reserved */
#endif
    unsigned : 32; /**< reserved */
#if CONFIG_IDF_TARGET_ESP32S2
      signed : 8;  /**< reserved */
    unsigned : 24; /**< reserved */
#elif CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32C3 || CONFIG_IDF_TARGET_ESP32C5
    unsigned : 32; /**< reserved */
    unsigned : 32; /**< reserved */
    unsigned : 32; /**< reserved */
#endif
    unsigned : 32; /**< reserved */
} wifi_pkt_rx_ctrl_phy_t;

#if CONFIG_FORCE_GAIN
    extern void phy_fft_scale_force(bool force_en, uint8_t force_value);
    extern void phy_force_rx_gain(int force_en, int force_value);
#endif

static void wifi_csi_rx_cb(void *ctx, wifi_csi_info_t *info)
{
    if (!info || !info->buf) {
        ESP_LOGW(TAG, "<%s> wifi_csi_cb", esp_err_to_name(ESP_ERR_INVALID_ARG));
        return;
    }

    /* ESP-NOW probes wear the shared send MAC; when the board is joined
     * to an AP the real path (beacons + ping replies) is the AP's BSSID —
     * accept both so router traffic produces CSI_DATA too. */
    const uint8_t *ap = net_ap_addr();
    if (memcmp(info->mac, CONFIG_CSI_SEND_MAC, 6) &&
        !(ap && !memcmp(info->mac, ap, 6))) {
        return;
    }

    wifi_pkt_rx_ctrl_phy_t *phy_info = (wifi_pkt_rx_ctrl_phy_t *)info;
    static int s_count = 0;
#if CONFIG_GAIN_CONTROL
    static uint16_t agc_gain_sum=0;
    static uint16_t fft_gain_sum=0;
    static uint8_t agc_gain_force_value=0;
    static uint8_t fft_gain_force_value=0;
    if (s_count<100) {
        agc_gain_sum += phy_info->agc_gain;
        fft_gain_sum += phy_info->fft_gain;
    }else if (s_count == 100) {
        agc_gain_force_value = agc_gain_sum/100;
        fft_gain_force_value = fft_gain_sum/100;
    #if CONFIG_FORCE_GAIN
        phy_fft_scale_force(1,fft_gain_force_value);
        phy_force_rx_gain(1,agc_gain_force_value);
    #endif
        ESP_LOGI(TAG,"fft_force %d, agc_force %d",fft_gain_force_value,agc_gain_force_value);
    }
#endif
    uint32_t rx_id = info->rx_ctrl.timestamp;

    const wifi_pkt_rx_ctrl_t *rx_ctrl = &info->rx_ctrl;
    g_csi_frames++;
    g_csi_channel = rx_ctrl->channel;
#if CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32C6
    if (!s_count) {
        ESP_LOGI(TAG, "================ CSI RECV ================");
        ets_printf("type,seq,mac,rssi,rate,noise_floor,fft_gain,agc_gain,channel,local_timestamp,sig_len,rx_state,len,first_word,data\n");
    }

#if CONFIG_IDF_TARGET_ESP32C6
    char header[256];
    int header_size = snprintf(header, sizeof(header),
            "CSI_DATA,%lu," MACSTR ",%d,%d,%d,%d,%d,%d,%lu,%d,%d",
            (unsigned long)rx_id, MAC2STR(info->mac), rx_ctrl->rssi, rx_ctrl->rate,
            rx_ctrl->noise_floor, phy_info->fft_gain, phy_info->agc_gain, rx_ctrl->channel,
            (unsigned long)rx_ctrl->timestamp, rx_ctrl->sig_len, rx_ctrl->rx_state);
    if (header_size >= 0 && header_size < sizeof(header)) {
        scan_csi_log(header, info->buf, info->len, info->first_word_invalid);
    }
    s_count++;
    return;
#else
    ets_printf("CSI_DATA,%d," MACSTR ",%d,%d,%d,%d,%d,%d,%d,%d,%d",
            rx_id, MAC2STR(info->mac), rx_ctrl->rssi, rx_ctrl->rate,
            rx_ctrl->noise_floor, phy_info->fft_gain, phy_info->agc_gain,rx_ctrl->channel,
            rx_ctrl->timestamp, rx_ctrl->sig_len, rx_ctrl->rx_state);
#endif
#else
    if (!s_count) {
        ESP_LOGI(TAG, "================ CSI RECV ================");
        ets_printf("type,id,mac,rssi,rate,sig_mode,mcs,bandwidth,smoothing,not_sounding,aggregation,stbc,fec_coding,sgi,noise_floor,ampdu_cnt,channel,secondary_channel,local_timestamp,ant,sig_len,rx_state,len,first_word,data\n");
    }

    ets_printf("CSI_DATA,%d," MACSTR ",%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
            rx_id, MAC2STR(info->mac), rx_ctrl->rssi, rx_ctrl->rate, rx_ctrl->sig_mode,
            rx_ctrl->mcs, rx_ctrl->cwb, rx_ctrl->smoothing, rx_ctrl->not_sounding,
            rx_ctrl->aggregation, rx_ctrl->stbc, rx_ctrl->fec_coding, rx_ctrl->sgi,
            rx_ctrl->noise_floor, rx_ctrl->ampdu_cnt, rx_ctrl->channel, rx_ctrl->secondary_channel,
            rx_ctrl->timestamp, rx_ctrl->ant, rx_ctrl->sig_len, rx_ctrl->rx_state);
#endif
    ets_printf(",%d,%d,\"[%d", info->len, info->first_word_invalid, info->buf[0]);
    for (int i = 1; i < info->len; i++) {
        ets_printf(",%d", info->buf[i]);
    }
    ets_printf("]\"\n");
    s_count++;
}

static void wifi_csi_init()
{
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));

#if CONFIG_IDF_TARGET_ESP32C6
    wifi_csi_config_t csi_config = {
        .enable                 = true,
        .acquire_csi_legacy     = true,   /* beacons + legacy-rate AP
                                          * traffic produces CSI too —
                                          * maximizes frames/s yield */
        .acquire_csi_ht20       = true,
        .acquire_csi_ht40       = true,
        .acquire_csi_su         = true,
        .acquire_csi_mu         = true,
        .acquire_csi_dcm        = true,
        .acquire_csi_beamformed = true,
        .acquire_csi_he_stbc    = 2,
        .val_scale_cfg          = false,
        .dump_ack_en            = false,
        .reserved               = false
    };
#else
    wifi_csi_config_t csi_config = {
        .lltf_en           = true,
        .htltf_en          = true,
        .stbc_htltf2_en    = true,
        .ltf_merge_en      = true,
        .channel_filter_en = true,
        .manu_scale        = false,
        .shift             = false,
    };
#endif
    ESP_ERROR_CHECK(esp_wifi_set_csi_config(&csi_config));
    ESP_ERROR_CHECK(esp_wifi_set_csi_rx_cb(wifi_csi_rx_cb, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_csi(true));
}

/* --------------------------------------------------------------------
 * Receiver channel follower — tracks the sender's announced schedule.
 * ------------------------------------------------------------------ */
#define FOLLOW_LOST_MS   1500   /* no probe this long -> hunt */
#define FOLLOW_HUNT_MS   250    /* hunt dwell per channel */

static volatile uint8_t s_follow_next;
static volatile int64_t s_follow_at;      /* 0 = no hop scheduled */
static volatile int64_t s_last_probe_ms;

static void espnow_rx_cb(const esp_now_recv_info_t *info,
                         const uint8_t *data, int len)
{
    if (!info || memcmp(info->src_addr, CONFIG_CSI_SEND_MAC, 6)) return;
    if (len < (int)sizeof(csi_probe_t)) return;
    const csi_probe_t *p = (const csi_probe_t *)data;
    if (p->magic[0] != 'T' || p->magic[1] != 'C') return;
    int64_t now = now_ms();
    s_last_probe_ms = now;
    if (p->next_ch != p->ch && p->remain_ms != 0xFFFF) {
        s_follow_next = p->next_ch;
        s_follow_at = now + p->remain_ms;
    } else {
        s_follow_at = 0;            /* sender parked — stay put */
    }
}

static void follower_task(void *arg)
{
    uint8_t cur = CONFIG_THOTH_CSI_CHANNEL;
    uint8_t hunt = cur;
    int64_t hunt_next = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2));
        int64_t now = now_ms();
        int64_t at = s_follow_at;
        if (at && now >= at) {
            s_follow_at = 0;
            if (s_follow_next != cur) {
                cur = s_follow_next;
                esp_wifi_set_channel(cur, WIFI_SECOND_CHAN_NONE);
            }
            continue;
        }
        if (now - s_last_probe_ms > FOLLOW_LOST_MS && now >= hunt_next) {
            hunt = hunt % 13 + 1;
            cur = hunt;
            esp_wifi_set_channel(cur, WIFI_SECOND_CHAN_NONE);
            hunt_next = now + FOLLOW_HUNT_MS;
        }
    }
}

static void receiver_run(void)
{
    wifi_csi_init();

    /* Joined to an AP: channel is the AP's, no following. Otherwise
     * follow the sender's hop schedule (also finds a parked sender). */
    if (!net_wifi_configured()) {
        g_csi_sweep = true;
        if (esp_now_init() == ESP_OK) {
            esp_now_register_recv_cb(espnow_rx_cb);
            xTaskCreate(follower_task, "ch_follow", 2560, NULL, 6, NULL);
        } else {
            g_csi_sweep = false;
        }
    }

    /* Radio-environment metadata. The output queue is already running
     * (scan_output_init in app_main) so producers can start directly.
     * Scanning costs CSI frames — see scan_radio.h tuning. */
    scan_wifi_init();      /* promiscuous harvest + channel sweep */
    scan_ble_init();       /* NimBLE observer (duty-cycled) + identity adv */
}

/* Re-announce identity+link state periodically — hosts that attach
 * after boot (or reboot mid-session) must still learn ssid/ip. */
static void self_report_task(void *arg)
{
    const char *role = (const char *)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(30000));
        scan_emit_self(role);
    }
}

/* ------------------------------------------------------------------ */
void app_main()
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
      ESP_ERROR_CHECK(nvs_flash_erase());
      ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    csi_role_t role = role_get();
    /* One name per board, independent of role: thoth-<name>. */
    net_name_init();
    g_csi_sweep = role == CSI_ROLE_SEND && net_sweep_enabled()
                  && !net_wifi_configured();

    /* Serialized output queue must exist before any producer (CSI cb,
     * scan harvester, SELF_DATA) can queue a line. */
    scan_output_init();

    wifi_init(role);

    /* Serial role console is live in both roles. */
    role_console_start();

    /* Identity line first — hosts anchor radios before data flows. */
    scan_emit_self(role_name(role));
    xTaskCreate(self_report_task, "self_rpt", 2048,
                (void *)role_name(role), 4, NULL);

    /* Optional AP uplink: dashboard http://thoth-<name>.local:5000. */
    net_dash_start(role_name(role));

    if (role == CSI_ROLE_SEND) {
        sender_run();        /* never returns */
    } else if (role == CSI_ROLE_ZB) {
        zb_role_run();       /* never returns */
    } else {
        receiver_run();
    }
}
