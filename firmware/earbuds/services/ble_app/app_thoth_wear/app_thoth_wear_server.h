#ifndef APP_THOTH_WEAR_SERVER_H_
#define APP_THOTH_WEAR_SERVER_H_

/**
 ****************************************************************************************
 * @addtogroup APP
 * @brief Thoth wearable service (thoth.wear/v1) — application layer.
 *        Copyright 2026 Thothcraft — part of the thothBuds fork (THOTH_FORK.md).
 * @{
 ****************************************************************************************
 */

#include "rwip_config.h"

#if (BLE_APP_THOTH_WEAR)

#include <stdint.h>
#include <stdbool.h>
#include "ke_task.h"
#include "thoth_wear_common.h"

#ifdef __cplusplus
extern "C" {
#endif

struct app_thoth_wear_env_tag {
    uint8_t status_seq;
    uint8_t event_seq;
    uint8_t session;         // thoth_session_t (gateway-driven)
    bool event_all_gestures; // CONTROL op 0x02
    uint64_t gateway_epoch_ms;
    uint32_t epoch_tick_ms;
    thoth_wear_status_t last_status;
    bool status_valid;
};

extern struct app_thoth_wear_env_tag app_thoth_wear_env;
extern const struct ke_state_handler app_thoth_wear_table_handler;

void app_thoth_wear_server_init(void);
void app_thoth_wear_add_server(void);

/// Called from the profile task on READ of INFO / STATUS.
void app_thoth_wear_fill_info(thoth_wear_info_t *info);
void app_thoth_wear_fill_status(thoth_wear_status_t *status);

/// Gesture hook (key_handler.cpp). Routes to the gateway link: emits an
/// EVENT notification locally when this bud owns the BLE link, otherwise
/// forwards over TWS to the peer. Returns true when the event was taken
/// by the Thoth path (i.e. the caller must not act locally).
bool app_thoth_wear_on_gesture(bool is_left, thoth_gesture_t gesture, uint16_t action);

/// TWS peer delivered a forwarded gesture — emit it on our link.
void app_thoth_wear_emit_forwarded_event(const thoth_wear_event_t *event);

/// Re-sample status and notify if anything changed (≤1 Hz).
void app_thoth_wear_status_poll(void);

#ifdef __cplusplus
}
#endif

#endif //(BLE_APP_THOTH_WEAR)

/// @} APP

#endif // APP_THOTH_WEAR_SERVER_H_
