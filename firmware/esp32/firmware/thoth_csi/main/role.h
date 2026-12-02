/* role.h — runtime node role for the unified firmware.
 *
 * One image serves both roles. Resolution order at boot:
 *   1. NVS key "thoth/role" ("send" | "recv") — set over the console
 *   2. Kconfig THOTH_CSI_ROLE_* default when NVS is unset
 *
 * Console commands (on the stdio UART, LF/CRLF terminated):
 *   role=send | role=recv   persist + reboot into the role
 *   role?                   print the current role
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CSI_ROLE_RECV = 0,
    CSI_ROLE_SEND = 1,
    CSI_ROLE_ZB   = 2,
} csi_role_t;

/* Role for this boot. NVS-first, Kconfig fallback. Never fails. */
csi_role_t role_get(void);

const char *role_name(csi_role_t role);

/* Persist a role. Caller decides when to esp_restart(). */
void role_set(csi_role_t role);

/* Active device name for this boot ("thoth-<name>", role-independent).
 * Set by app_main before BLE/scan modules read it. */
extern const char *g_thoth_device_name;

/* stdin parser task — start once from app_main. */
void role_console_start(void);

#ifdef __cplusplus
}
#endif
