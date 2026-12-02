#ifndef _THOTH_WEARPS_H_
#define _THOTH_WEARPS_H_

/**
 ****************************************************************************************
 * @addtogroup THOTH_WEARPS Thoth Wearable Profile Server (thoth.wear/v1)
 * @ingroup THOTH_WEAR
 * @brief INFO / STATUS / EVENT / CONTROL characteristics for Thoth gateways.
 *        Copyright 2026 Thothcraft — part of the thothBuds fork (THOTH_FORK.md).
 * @{
 ****************************************************************************************
 */

#include "rwip_config.h"

#if (BLE_THOTH_WEAR_SERVER)

#include "prf_types.h"
#include "prf.h"
#include "thoth_wearps_task.h"
#include "attm.h"
#include "prf_utils.h"

#define THOTH_WEARPS_MAX_LEN (16)
#define THOTH_WEARPS_IDX_MAX (0x01)

/// Possible states of the THOTH_WEARPS task
enum {
    THOTH_WEARPS_IDLE,
    THOTH_WEARPS_BUSY,
    THOTH_WEARPS_STATE_MAX,
};

/// Attribute indices
enum {
    THOTH_WEARPS_IDX_SVC,

    THOTH_WEARPS_IDX_INFO_CHAR,
    THOTH_WEARPS_IDX_INFO_VAL,

    THOTH_WEARPS_IDX_STATUS_CHAR,
    THOTH_WEARPS_IDX_STATUS_VAL,
    THOTH_WEARPS_IDX_STATUS_NTF_CFG,

    THOTH_WEARPS_IDX_EVENT_CHAR,
    THOTH_WEARPS_IDX_EVENT_VAL,
    THOTH_WEARPS_IDX_EVENT_NTF_CFG,

    THOTH_WEARPS_IDX_CONTROL_CHAR,
    THOTH_WEARPS_IDX_CONTROL_VAL,

    THOTH_WEARPS_IDX_NB,
};

/// Thoth Wearable Profile Server environment variable
struct thoth_wearps_env_tag {
    /// Profile environment
    prf_env_t prf_env;
    /// Service Start Handle
    uint16_t shdl;
    /// Per-connection CCC state
    bool status_ntf_enabled[BLE_CONNECTION_MAX];
    bool event_ntf_enabled[BLE_CONNECTION_MAX];
    /// State of different task instances
    ke_state_t state;
};

const struct prf_task_cbs *thoth_wearps_prf_itf_get(void);

void thoth_wearps_task_init(struct ke_task_desc *task_desc, struct thoth_wearps_env_tag *env);

#endif /* BLE_THOTH_WEAR_SERVER */

/// @} THOTH_WEARPS

#endif /* _THOTH_WEARPS_H_ */
