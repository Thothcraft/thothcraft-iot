/* zb_radio.h — raw IEEE 802.15.4 scan + broadcast role for the unified
 * image ("zb" role). No Zigbee stack: the C6's native 802.15.4 radio
 * sniffs all MAC-layer traffic on channels 11-26 (per-MAC deduped
 * ZB_DATA lines) and can transmit raw broadcast frames. Host consumers
 * (whispy-sensor-csi ZB_DATA parser) turn these into zigbee_scan
 * observations.
 *
 * Console commands (only meaningful in the zb role):
 *   zb ch <11-26>       pin the radio to a channel (disables sweep)
 *   zb sweep            resume the 11-26 sweep
 *   zb tx <hex|text>    broadcast a raw payload (<= 100 bytes)
 *   zb?                 channel, rx/tx counters, uptime
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Run the zb role — never returns. Call instead of sender/receiver. */
void zb_role_run(void);

/* Console hook for "zb ..." lines. Returns true when the line was
 * consumed. Safe to call from any role (commands are ignored when the
 * radio isn't running). */
bool zb_console_cmd(const char *line);

/* Emit one raw frame as broadcast on the current channel. */
bool zb_broadcast(const uint8_t *payload, uint8_t len);

#ifdef __cplusplus
}
#endif
