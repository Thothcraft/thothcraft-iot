/* net_dash.h — device identity, optional Wi-Fi STA uplink, local
 * dashboard (HTTP :5000) and mDNS (thoth-<name>.local).
 *
 * Name:   NVS "thoth/name" (console `name=<label>`), else
 *         "esp32-<last 2 bytes of factory MAC>". Advertised everywhere as
 *         "thoth-<name>" — identical across roles (one image, no tx/rx).
 * Wi-Fi:  NVS "thoth/ssid" + "thoth/pass" (console `wifi=<ssid>,<pass>`,
 *         `wifi=` clears, `wifi?` prints state). When set the board joins
 *         the AP, serves the dashboard on :5000 and publishes mDNS. CSI then
 *         runs on the AP's channel (an associated STA cannot hop).
 * Sweep:  NVS "thoth/sweep" (console `sweep=0|1`, default Kconfig) — CSI
 *         channel sweep when the board is NOT associated.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THOTH_HTTP_PORT 5000

/* Live CSI counters, written by the CSI path, read by the dashboard. */
extern volatile uint32_t g_csi_frames;
extern volatile uint8_t  g_csi_channel;
/* True while the CSI channel sweep owns the radio channel. */
extern volatile bool     g_csi_sweep;

/* Resolve "thoth-<name>" into g_thoth_device_name. Call after NVS init. */
void net_name_init(void);

/* Stored STA credentials exist (board will associate). */
bool net_wifi_configured(void);

/* Stored SSID ("" when none) and current STA IPv4 ("" while
 * unassociated) — surfaced on the serial SELF_DATA identity line so
 * hosts can see "board not on Wi-Fi" without probing. */
const char *net_ssid(void);
const char *net_ip(void);

/* Sweep requested in NVS/Kconfig (caller also gates on !associated). */
bool net_sweep_enabled(void);

/* Sweep channel list: NVS "thoth/chans" (console `chans=1,6,11`), else
 * Kconfig THOTH_CSI_SWEEP_CHANNELS. Returns count written to `out`. */
int net_sweep_channels(uint8_t *out, int max);

/* Join the AP (if configured), then start HTTP :5000 + mDNS on got-IP.
 * Requires wifi started. `role` is the runtime role string. */
void net_dash_start(const char *role);

/* BSSID of the joined AP, NULL while unassociated. The CSI filter
 * accepts these source MACs so AP traffic yields CSI_DATA frames. */
const uint8_t *net_ap_addr(void);

/* Console hook: handles name=/wifi=/wifi?/sweep=/ping=. True when
 * consumed. */
bool net_console_cmd(const char *line);

#ifdef __cplusplus
}
#endif
