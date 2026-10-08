/* zb_radio.c — see zb_radio.h. Raw 802.15.4 sniffer + broadcaster. */
#include "zb_radio.h"

#include <stdio.h>
#include <string.h>
#include <ctype.h>

#include "esp_check.h"
#include "esp_ieee802154.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "scan_radio.h"   /* scan_logf / scan_emit_self */
#include "ble_adv.h"      /* ble_adv_init (identity beacon) */
#include "role.h"         /* g_thoth_device_name */

static const char *TAG = "zb_radio";

#define ZB_CHAN_MIN        11
#define ZB_CHAN_MAX        26
#define ZB_SWEEP_DWELL_MS  250
#define ZB_TX_QUEUE_MAX    4
#define ZB_FRAME_MAX       127
#define ZB_PAN_ID          0x1AAA   /* arbitrary PAN for TX broadcasts */

static volatile int  s_channel   = ZB_CHAN_MIN;
static volatile bool s_sweep     = true;
static volatile bool s_running   = false;
static uint32_t      s_rx_count  = 0;
static uint32_t      s_tx_count  = 0;
static uint32_t      s_tx_fail   = 0;
static uint32_t      s_drop      = 0;
static int64_t       s_started_us;

/* per-source dedupe: last emit time per src addr (tiny LRU) */
#define ZB_DEDUP_N    16
#define ZB_DEDUP_MS   800
static struct { uint64_t src; int64_t at_us; } s_seen[ZB_DEDUP_N];
static int s_seen_i = 0;

/* ---- frame parse helpers (802.15.4 MPDU) --------------------------- */

typedef struct {
    uint8_t  type;        /* 0 beacon 1 data 2 ack 3 command */
    uint8_t  seq;
    uint16_t dst_pan;
    uint64_t dst, src;
    uint8_t  dst_mode, src_mode;
    int      hdr_len;
} zb_hdr_t;

static bool zb_parse(const uint8_t *f, int len, zb_hdr_t *h)
{
    if (len < 5) return false;
    uint16_t fcf = f[0] | (f[1] << 8);
    h->type     = fcf & 0x7;
    bool pan_c  = fcf & (1 << 6);
    h->dst_mode = (fcf >> 10) & 0x3;
    h->src_mode = (fcf >> 14) & 0x3;
    h->seq      = f[2];
    int i = 3;
    h->dst_pan = 0; h->dst = 0; h->src = 0;
    if (h->dst_mode) {
        if (i + 2 > len) return false;
        h->dst_pan = f[i] | (f[i+1] << 8); i += 2;
        int n = (h->dst_mode == 2) ? 2 : 8;
        if (i + n > len) return false;
        for (int b = 0; b < n; b++) h->dst |= (uint64_t)f[i + b] << (8 * b);
        i += n;
    }
    if (h->src_mode) {
        if (!pan_c || !h->dst_mode) {
            if (i + 2 > len) return false;
            i += 2;                     /* src PAN (own field) */
        }
        int n = (h->src_mode == 2) ? 2 : 8;
        if (i + n > len) return false;
        for (int b = 0; b < n; b++) h->src |= (uint64_t)f[i + b] << (8 * b);
        i += n;
    }
    h->hdr_len = i;
    return true;
}

static const char *zb_type_name(uint8_t t)
{
    switch (t) {
    case 0: return "bcn";
    case 1: return "data";
    case 2: return "ack";
    case 3: return "cmd";
    default: return "rsv";
    }
}

/* ---- RX path ---------------------------------------------------------
 * esp_ieee802154_receive_done() runs in ISR context — no printf, no
 * non-FromISR queue ops. We copy the MPDU into a tiny ring and wake a
 * drain task; the frame buffer is handed back to the driver at once.
 * -------------------------------------------------------------------- */

typedef struct {
    uint8_t len;
    int8_t  rssi;
    uint8_t lqi;
    uint8_t data[ZB_FRAME_MAX];
} zb_rx_t;

#define ZB_RING_N 8
static zb_rx_t   s_ring[ZB_RING_N];
static volatile int s_wr = 0, s_rd = 0;
static SemaphoreHandle_t s_rx_sem;

void esp_ieee802154_receive_done(uint8_t *frame,
                                 esp_ieee802154_frame_info_t *info)
{
    int len = frame[0];
    if (s_running && len >= 5 && len <= ZB_FRAME_MAX) {
        zb_rx_t *slot = &s_ring[s_wr];
        slot->len  = len;
        slot->rssi = info ? info->rssi : 0;
        slot->lqi  = info ? info->lqi  : 0;
        memcpy(slot->data, frame + 1, len);
        s_wr = (s_wr + 1) % ZB_RING_N;
        if (s_rx_sem) {
            BaseType_t hp = pdFALSE;
            xSemaphoreGiveFromISR(s_rx_sem, &hp);
            portYIELD_FROM_ISR(hp);
        }
    }
    /* Driver contract: always hand the frame buffer back (ISR-safe). */
    esp_ieee802154_receive_handle_done(frame);
}

static void zb_rx_task(void *arg)
{
    for (;;) {
        xSemaphoreTake(s_rx_sem, portMAX_DELAY);
        while (s_rd != s_wr) {
            zb_rx_t slot = s_ring[s_rd];
            s_rd = (s_rd + 1) % ZB_RING_N;

            zb_hdr_t h;
            if (!zb_parse(slot.data, slot.len, &h)) continue;
            if (h.type == 2) continue;         /* ack floods — skip */

            int64_t now = esp_timer_get_time();
            s_rx_count++;

            int64_t cutoff = now - ZB_DEDUP_MS * 1000;
            bool dup = false;
            for (int i = 0; i < ZB_DEDUP_N; i++) {
                if (s_seen[i].src == h.src && s_seen[i].at_us > cutoff) {
                    dup = true;
                    break;
                }
            }
            if (dup) { s_drop++; continue; }
            s_seen[s_seen_i] = (typeof(s_seen[0])){h.src, now};
            s_seen_i = (s_seen_i + 1) % ZB_DEDUP_N;

            int plen = slot.len - h.hdr_len - 2;   /* minus FCS */
            if (plen < 0) plen = 0;
            int pmax = plen > 12 ? 12 : plen;
            char phex[26] = {0};
            for (int i = 0; i < pmax; i++)
                snprintf(phex + i * 2, 3, "%02x", slot.data[h.hdr_len + i]);

            /* ZB_DATA,ms,ch,type,seq,src,dst_pan,dst,rssi,lqi,plen,hex */
            scan_logf("ZB_DATA,%lld,%d,%s,%u,%llx,%04x,%llx,%d,%d,%d,%s",
                      (long long)(now / 1000), s_channel,
                      zb_type_name(h.type), h.seq,
                      (unsigned long long)h.src, h.dst_pan,
                      (unsigned long long)h.dst, slot.rssi, slot.lqi,
                      plen, phex);
        }
    }
}

void esp_ieee802154_transmit_done(const uint8_t *frame, const uint8_t *ack,
                                  esp_ieee802154_frame_info_t *ack_frame_info)
{
    (void)frame; (void)ack; (void)ack_frame_info;
}

void esp_ieee802154_transmit_failed(const uint8_t *frame,
                                    esp_ieee802154_tx_error_t error)
{
    (void)frame; (void)error;
    s_tx_fail++;
}

void esp_ieee802154_receive_sfd_done(void) {}
void esp_ieee802154_transmit_sfd_done(uint8_t *frame) { (void)frame; }
void esp_ieee802154_energy_detect_done(int8_t power) { (void)power; }
void esp_ieee802154_receive_at_done(void) {}

/* ---- TX ------------------------------------------------------------- */

bool zb_broadcast(const uint8_t *payload, uint8_t len)
{
    if (!s_running || !payload || len == 0 || len > 100) return false;

    static uint8_t seq = 0;
    uint8_t f[ZB_FRAME_MAX];
    int i = 0;
    uint64_t ext = 0;
    esp_read_mac((uint8_t *)&ext, ESP_MAC_IEEE802154);

    /* FCF: data frame, intra-PAN, dst short, src long */
    f[i++] = 0x61;                      /* type=data(1) pan_compress(6) */
    f[i++] = (0x2 << 2) | (0x3 << 6);   /* dst=short(10-11b=10? see below) */
    /* dst_mode=short(2)<<10 | src_mode=long(3)<<14 — build directly: */
    f[0] = 0x01 | (1 << 6);             /* data + pan compression */
    f[1] = (0x2 << 2) | (0x3 << 6);     /* dst short, src long */
    f[i++] = seq++;
    f[i++] = ZB_PAN_ID & 0xFF; f[i++] = ZB_PAN_ID >> 8;
    f[i++] = 0xFF; f[i++] = 0xFF;       /* dst short = broadcast */
    for (int b = 0; b < 8; b++) f[i++] = (ext >> (8 * b)) & 0xFF;
    memcpy(&f[i], payload, len); i += len;
    f[i++] = 0x00; f[i++] = 0x00;       /* FCS placeholder (hw appends) */

    /* tx path uses a frame buffer WITH the leading length byte */
    uint8_t txbuf[ZB_FRAME_MAX + 1];
    txbuf[0] = i - 2;                   /* len without FCS placeholder */
    memcpy(txbuf + 1, f, i - 2);

    esp_err_t r = esp_ieee802154_transmit(txbuf, false);
    if (r == ESP_OK) {
        s_tx_count++;
        return true;
    }
    ESP_LOGW(TAG, "zb tx fail %s", esp_err_to_name(r));
    return false;
}

/* ---- console -------------------------------------------------------- */

bool zb_console_cmd(const char *line)
{
    if (strncmp(line, "zb", 2)) return false;
    const char *a = line + 2;
    while (*a == ' ') a++;

    if (!strncmp(a, "?", 1)) {
        printf("zb: running=%d ch=%d sweep=%d rx=%lu tx=%lu txfail=%lu dropped=%lu "
               "up_s=%lld\n", s_running, s_channel, s_sweep,
               (unsigned long)s_rx_count, (unsigned long)s_tx_count,
               (unsigned long)s_tx_fail, (unsigned long)s_drop,
               (long long)((esp_timer_get_time() - s_started_us) / 1000000));
        return true;
    }
    if (!s_running) {
        printf("zb: radio not running (role=zb needed)\n");
        return true;
    }
    if (!strncmp(a, "ch", 2)) {
        int ch = atoi(a + 2);
        if (ch >= ZB_CHAN_MIN && ch <= ZB_CHAN_MAX) {
            s_sweep = false;
            s_channel = ch;
            esp_ieee802154_set_channel(ch);
            printf("zb: pinned ch=%d\n", ch);
        } else {
            printf("zb: ch must be 11-26\n");
        }
        return true;
    }
    if (!strncmp(a, "sweep", 5)) {
        s_sweep = true;
        printf("zb: sweep 11-26\n");
        return true;
    }
    if (!strncmp(a, "tx", 2)) {
        const char *p = a + 2;
        while (*p == ' ') p++;
        if (!*p) { printf("zb: tx needs a payload\n"); return true; }
        uint8_t buf[100]; int n = 0;
        /* hex string if all hex+digits, else raw text */
        bool hex = true;
        for (const char *q = p; *q && *q != ' '; q++)
            if (!isxdigit((unsigned char)*q)) { hex = false; break; }
        if (hex && strlen(p) % 2 == 0) {
            while (p[0] && p[1] && n < 100) {
                unsigned v;
                if (sscanf(p, "%02x", &v) != 1) break;
                buf[n++] = v; p += 2;
            }
        } else {
            n = strlen(p) > 100 ? 100 : strlen(p);
            memcpy(buf, p, n);
        }
        printf("zb: bcast %dB -> %s\n", n,
               zb_broadcast(buf, n) ? "ok" : "fail");
        return true;
    }
    printf("zb: cmds: zb? zb ch <11-26> | zb sweep | zb tx <hex|text>\n");
    return true;
}

/* ---- role entry ----------------------------------------------------- */

static void zb_sweep_task(void *arg)
{
    for (;;) {
        if (s_sweep) {
            int ch = s_channel + 1;
            if (ch > ZB_CHAN_MAX) ch = ZB_CHAN_MIN;
            s_channel = ch;
            esp_ieee802154_set_channel(ch);
        }
        vTaskDelay(pdMS_TO_TICKS(ZB_SWEEP_DWELL_MS));
    }
}

void zb_role_run(void)
{
    s_rx_sem = xSemaphoreCreateBinary();
    xTaskCreate(zb_rx_task, "zb_rx", 4096, NULL, 6, NULL);

    esp_ieee802154_enable();
    esp_ieee802154_set_coordinator(false);
    esp_ieee802154_set_panid(0xFFFF);          /* accept all PANs */
    esp_ieee802154_set_short_address(0xFFFF);
    esp_ieee802154_set_promiscuous(true);
    esp_ieee802154_set_rx_when_idle(true);
    esp_ieee802154_set_channel(s_channel);
    s_running = true;
    s_started_us = esp_timer_get_time();
    esp_ieee802154_receive();

    /* BLE identity beacon still runs (board keeps announcing itself). */
    ble_adv_init();

    ESP_LOGI(TAG, "================ ZB SCAN ================");
    ESP_LOGI(TAG, "sweep ch %d-%d @ %dms dwell; 'zb tx <hex|text>' "
                  "broadcasts raw frames", ZB_CHAN_MIN, ZB_CHAN_MAX,
                  ZB_SWEEP_DWELL_MS);
    scan_logf("ZB_INFO,mode=scan+bcast,ch=%d-%d,dwell_ms=%d",
              ZB_CHAN_MIN, ZB_CHAN_MAX, ZB_SWEEP_DWELL_MS);

    xTaskCreate(zb_sweep_task, "zb_sweep", 2048, NULL, 4, NULL);

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        scan_logf("HEALTH_DATA,%lld,%lu,%lu,%lu",
                  (long long)(esp_timer_get_time() / 1000),
                  (unsigned long)s_rx_count, (unsigned long)s_tx_count,
                  (unsigned long)s_drop);
    }
}
