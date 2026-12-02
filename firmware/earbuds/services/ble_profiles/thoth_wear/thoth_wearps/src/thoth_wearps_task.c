/**
 ****************************************************************************************
 * @addtogroup THOTH_WEARPSTASK
 * @brief Thoth wearable service — ATT read/write/CCC handling and notifications.
 *        Copyright 2026 Thothcraft — part of the thothBuds fork (THOTH_FORK.md).
 * @{
 ****************************************************************************************
 */

#include "rwip_config.h"

#if (BLE_THOTH_WEAR_SERVER)
#include "attm.h"
#include "thoth_wearps.h"
#include "thoth_wearps_task.h"
#include "thoth_wear_common.h"
#include "gap.h"
#include "gapc_task.h"
#include "gattc_task.h"
#include "prf_utils.h"
#include "co_utils.h"
#include "ke_mem.h"
#include <string.h>

// Provided by the app wrapper (services/ble_app/app_thoth_wear).
extern void app_thoth_wear_fill_info(thoth_wear_info_t *info);
extern void app_thoth_wear_fill_status(thoth_wear_status_t *status);

static void thoth_wearps_notify(struct thoth_wearps_env_tag *env, uint8_t conidx,
                                uint16_t idx, const uint8_t *data, uint16_t length) {
  struct gattc_send_evt_cmd *ntf = KE_MSG_ALLOC_DYN(
      GATTC_SEND_EVT_CMD, KE_BUILD_ID(TASK_GATTC, conidx),
      prf_src_task_get(&env->prf_env, conidx), gattc_send_evt_cmd, length);
  ntf->operation = GATTC_NOTIFY;
  ntf->handle = env->shdl + idx;
  ntf->length = length;
  memcpy(ntf->value, data, length);
  ke_msg_send(ntf);
}

static int gattc_read_req_ind_handler(ke_msg_id_t const msgid,
                                      struct gattc_read_req_ind const *param,
                                      ke_task_id_t const dest_id, ke_task_id_t const src_id) {
  struct thoth_wearps_env_tag *env = PRF_ENV_GET(THOTH_WEARPS, thoth_wearps);
  uint8_t conidx = KE_IDX_GET(src_id);
  uint8_t status = ATT_ERR_NO_ERROR;
  uint8_t value[THOTH_WEARPS_MAX_LEN];
  uint8_t length = 0;

  if (env == NULL) {
    status = ATT_ERR_APP_ERROR;
  } else if (param->handle == env->shdl + THOTH_WEARPS_IDX_INFO_VAL) {
    thoth_wear_info_t info;
    app_thoth_wear_fill_info(&info);
    memcpy(value, &info, sizeof(info));
    length = sizeof(info);
  } else if (param->handle == env->shdl + THOTH_WEARPS_IDX_STATUS_VAL) {
    thoth_wear_status_t st;
    app_thoth_wear_fill_status(&st);
    memcpy(value, &st, sizeof(st));
    length = sizeof(st);
  } else if (param->handle == env->shdl + THOTH_WEARPS_IDX_STATUS_NTF_CFG) {
    uint16_t ccc = env->status_ntf_enabled[conidx] ? PRF_CLI_START_NTF : PRF_CLI_STOP_NTFIND;
    memcpy(value, &ccc, sizeof(ccc));
    length = sizeof(ccc);
  } else if (param->handle == env->shdl + THOTH_WEARPS_IDX_EVENT_NTF_CFG) {
    uint16_t ccc = env->event_ntf_enabled[conidx] ? PRF_CLI_START_NTF : PRF_CLI_STOP_NTFIND;
    memcpy(value, &ccc, sizeof(ccc));
    length = sizeof(ccc);
  } else {
    status = ATT_ERR_REQUEST_NOT_SUPPORTED;
  }

  struct gattc_read_cfm *cfm =
      KE_MSG_ALLOC_DYN(GATTC_READ_CFM, src_id, dest_id, gattc_read_cfm, length);
  cfm->handle = param->handle;
  cfm->status = status;
  cfm->length = length;
  if (status == ATT_ERR_NO_ERROR && length > 0) {
    memcpy(cfm->value, value, length);
  }
  ke_msg_send(cfm);
  return (KE_MSG_CONSUMED);
}

static uint8_t handle_ccc_write(struct thoth_wearps_env_tag *env, uint8_t conidx, bool *slot,
                                uint8_t which, const struct gattc_write_req_ind *param) {
  uint16_t value = 0;
  if (param->length < sizeof(uint16_t)) {
    return ATT_ERR_INVALID_ATTRIBUTE_VAL_LEN;
  }
  memcpy(&value, param->value, sizeof(uint16_t));
  if (value == PRF_CLI_STOP_NTFIND) {
    *slot = false;
  } else if (value == PRF_CLI_START_NTF) {
    *slot = true;
  } else {
    return PRF_APP_ERROR;
  }
  struct thoth_wearps_ntf_cfg_ind *ind =
      KE_MSG_ALLOC(THOTH_WEARPS_NTF_CFG_IND, prf_dst_task_get(&env->prf_env, conidx),
                   prf_src_task_get(&env->prf_env, conidx), thoth_wearps_ntf_cfg_ind);
  ind->conidx = conidx;
  ind->which = which;
  ind->enabled = *slot;
  ke_msg_send(ind);
  return ATT_ERR_NO_ERROR;
}

static int gattc_write_req_ind_handler(ke_msg_id_t const msgid,
                                       struct gattc_write_req_ind const *param,
                                       ke_task_id_t const dest_id, ke_task_id_t const src_id) {
  struct thoth_wearps_env_tag *env = PRF_ENV_GET(THOTH_WEARPS, thoth_wearps);
  uint8_t conidx = KE_IDX_GET(src_id);
  uint8_t status = ATT_ERR_NO_ERROR;

  if (env == NULL) {
    status = ATT_ERR_APP_ERROR;
  } else if (param->handle == env->shdl + THOTH_WEARPS_IDX_STATUS_NTF_CFG) {
    status = handle_ccc_write(env, conidx, &env->status_ntf_enabled[conidx], 0, param);
  } else if (param->handle == env->shdl + THOTH_WEARPS_IDX_EVENT_NTF_CFG) {
    status = handle_ccc_write(env, conidx, &env->event_ntf_enabled[conidx], 1, param);
  } else if (param->handle == env->shdl + THOTH_WEARPS_IDX_CONTROL_VAL) {
    if (param->length == 0 || param->length > THOTH_WEAR_CONTROL_MAX_LEN) {
      status = ATT_ERR_INVALID_ATTRIBUTE_VAL_LEN;
    } else {
      struct thoth_wearps_control_ind *ind =
          KE_MSG_ALLOC(THOTH_WEARPS_CONTROL_IND, prf_dst_task_get(&env->prf_env, conidx),
                       prf_src_task_get(&env->prf_env, conidx), thoth_wearps_control_ind);
      ind->conidx = conidx;
      ind->length = (uint8_t)param->length;
      memcpy(ind->data, param->value, param->length);
      ke_msg_send(ind);
    }
  } else {
    status = ATT_ERR_REQUEST_NOT_SUPPORTED;
  }

  struct gattc_write_cfm *cfm = KE_MSG_ALLOC(GATTC_WRITE_CFM, src_id, dest_id, gattc_write_cfm);
  cfm->handle = param->handle;
  cfm->status = status;
  ke_msg_send(cfm);
  return (KE_MSG_CONSUMED);
}

static int gattc_att_info_req_ind_handler(ke_msg_id_t const msgid,
                                          struct gattc_att_info_req_ind *param,
                                          ke_task_id_t const dest_id, ke_task_id_t const src_id) {
  struct thoth_wearps_env_tag *env = PRF_ENV_GET(THOTH_WEARPS, thoth_wearps);
  struct gattc_att_info_cfm *cfm =
      KE_MSG_ALLOC(GATTC_ATT_INFO_CFM, src_id, dest_id, gattc_att_info_cfm);
  cfm->handle = param->handle;
  if (env != NULL && (param->handle == env->shdl + THOTH_WEARPS_IDX_STATUS_NTF_CFG ||
                      param->handle == env->shdl + THOTH_WEARPS_IDX_EVENT_NTF_CFG)) {
    cfm->length = 2;
    cfm->status = GAP_ERR_NO_ERROR;
  } else if (env != NULL && param->handle == env->shdl + THOTH_WEARPS_IDX_CONTROL_VAL) {
    cfm->length = 0;
    cfm->status = GAP_ERR_NO_ERROR;
  } else {
    cfm->length = 0;
    cfm->status = ATT_ERR_WRITE_NOT_PERMITTED;
  }
  ke_msg_send(cfm);
  return (KE_MSG_CONSUMED);
}

static int send_status_cmd_handler(ke_msg_id_t const msgid,
                                   struct thoth_wearps_send_status_cmd const *param,
                                   ke_task_id_t const dest_id, ke_task_id_t const src_id) {
  struct thoth_wearps_env_tag *env = PRF_ENV_GET(THOTH_WEARPS, thoth_wearps);
  if (env != NULL) {
    for (uint8_t conidx = 0; conidx < BLE_CONNECTION_MAX; conidx++) {
      if (env->status_ntf_enabled[conidx]) {
        thoth_wearps_notify(env, conidx, THOTH_WEARPS_IDX_STATUS_VAL,
                            (const uint8_t *)&param->status, sizeof(param->status));
      }
    }
  }
  return (KE_MSG_CONSUMED);
}

static int send_event_cmd_handler(ke_msg_id_t const msgid,
                                  struct thoth_wearps_send_event_cmd const *param,
                                  ke_task_id_t const dest_id, ke_task_id_t const src_id) {
  struct thoth_wearps_env_tag *env = PRF_ENV_GET(THOTH_WEARPS, thoth_wearps);
  if (env != NULL) {
    for (uint8_t conidx = 0; conidx < BLE_CONNECTION_MAX; conidx++) {
      if (env->event_ntf_enabled[conidx]) {
        thoth_wearps_notify(env, conidx, THOTH_WEARPS_IDX_EVENT_VAL,
                            (const uint8_t *)&param->event, sizeof(param->event));
      }
    }
  }
  return (KE_MSG_CONSUMED);
}

static int gattc_cmp_evt_handler(ke_msg_id_t const msgid, struct gattc_cmp_evt const *param,
                                 ke_task_id_t const dest_id, ke_task_id_t const src_id) {
  // Notification completion — nothing to track; payloads are fire-and-forget.
  return (KE_MSG_CONSUMED);
}

KE_MSG_HANDLER_TAB(thoth_wearps){
    {GATTC_READ_REQ_IND, (ke_msg_func_t)gattc_read_req_ind_handler},
    {GATTC_WRITE_REQ_IND, (ke_msg_func_t)gattc_write_req_ind_handler},
    {GATTC_ATT_INFO_REQ_IND, (ke_msg_func_t)gattc_att_info_req_ind_handler},
    {GATTC_CMP_EVT, (ke_msg_func_t)gattc_cmp_evt_handler},
    {THOTH_WEARPS_SEND_STATUS_CMD, (ke_msg_func_t)send_status_cmd_handler},
    {THOTH_WEARPS_SEND_EVENT_CMD, (ke_msg_func_t)send_event_cmd_handler},
};

void thoth_wearps_task_init(struct ke_task_desc *task_desc, struct thoth_wearps_env_tag *env) {
  task_desc->msg_handler_tab = thoth_wearps_msg_handler_tab;
  task_desc->msg_cnt = ARRAY_LEN(thoth_wearps_msg_handler_tab);
  task_desc->state = &(env->state);
  task_desc->idx_max = BLE_CONNECTION_MAX;
}

#endif /* BLE_THOTH_WEAR_SERVER */

/// @} THOTH_WEARPSTASK
