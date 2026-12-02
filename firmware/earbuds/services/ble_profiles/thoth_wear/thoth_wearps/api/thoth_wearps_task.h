#ifndef _THOTH_WEARPS_TASK_H_
#define _THOTH_WEARPS_TASK_H_

/**
 ****************************************************************************************
 * @addtogroup THOTH_WEARPSTASK Task
 * @ingroup THOTH_WEARPS
 * @brief Thoth Wearable Profile Server Task — messages between the app layer
 *        and the profile task. Copyright 2026 Thothcraft (thothBuds fork).
 * @{
 ****************************************************************************************
 */

#include "prf_types.h"
#include "rwip_task.h"
#include "thoth_wear_common.h"

/// Messages for the Thoth Wearable Server
enum thoth_wearps_msg_id {
    /// App → profile: notify a STATUS payload on every subscribed link
    THOTH_WEARPS_SEND_STATUS_CMD = TASK_FIRST_MSG(TASK_ID_THOTH_WEARPS),
    /// App → profile: notify an EVENT payload on every subscribed link
    THOTH_WEARPS_SEND_EVENT_CMD,
    /// Profile → app: CONTROL characteristic written by a gateway
    THOTH_WEARPS_CONTROL_IND,
    /// Profile → app: CCC state changed (status/event subscription)
    THOTH_WEARPS_NTF_CFG_IND,
};

/// Database Configuration
struct thoth_wearps_db_cfg {
    uint8_t dummy;
};

struct thoth_wearps_send_status_cmd {
    thoth_wear_status_t status;
};

struct thoth_wearps_send_event_cmd {
    thoth_wear_event_t event;
};

struct thoth_wearps_control_ind {
    uint8_t conidx;
    uint8_t length;
    uint8_t data[THOTH_WEAR_CONTROL_MAX_LEN];
};

struct thoth_wearps_ntf_cfg_ind {
    uint8_t conidx;
    /// 0 = STATUS, 1 = EVENT
    uint8_t which;
    bool enabled;
};

/// @} THOTH_WEARPSTASK

#endif /* _THOTH_WEARPS_TASK_H_ */
