/**
 ****************************************************************************************
 * @addtogroup THOTH_WEARPS
 * @brief Thoth wearable service (thoth.wear/v1) — attribute database + lifecycle.
 *        Copyright 2026 Thothcraft — part of the thothBuds fork (THOTH_FORK.md).
 * @{
 ****************************************************************************************
 */

#include "rwip_config.h"

#if (BLE_THOTH_WEAR_SERVER)

#include "attm.h"
#include "thoth_wearps.h"
#include "thoth_wearps_task.h"
#include "gap.h"
#include "gapc_task.h"
#include "gattc_task.h"
#include "prf_utils.h"
#include "co_utils.h"
#include "ke_mem.h"
#include <string.h>

/*
 * UUIDs — Thoth vendor space a06302xx-01c4-4d1e-9b2f-0011778899aa
 * (little-endian byte order as required by the attribute database).
 ****************************************************************************************
 */
#define THOTH_WEAR_UUID_128(b3, b2)                                              \
  {                                                                             \
    0xAA, 0x99, 0x88, 0x77, 0x11, 0x00, 0x2F, 0x9B, 0x1E, 0x4D, 0xC4, 0x01, b2, \
        b3, 0x63, 0xA0                                                          \
  }

// a0630200 — service
#define thoth_wear_service_uuid_128_content THOTH_WEAR_UUID_128(0x02, 0x00)
// a0630201 — INFO (read)
#define thoth_wear_info_uuid_128_content THOTH_WEAR_UUID_128(0x02, 0x01)
// a0630202 — STATUS (read + notify)
#define thoth_wear_status_uuid_128_content THOTH_WEAR_UUID_128(0x02, 0x02)
// a0630203 — EVENT (notify)
#define thoth_wear_event_uuid_128_content THOTH_WEAR_UUID_128(0x02, 0x03)
// a0630204 — CONTROL (write)
#define thoth_wear_control_uuid_128_content THOTH_WEAR_UUID_128(0x02, 0x04)

#define ATT_DECL_PRIMARY_SERVICE_UUID { 0x00, 0x28 }
#define ATT_DECL_CHARACTERISTIC_UUID { 0x03, 0x28 }
#define ATT_DESC_CLIENT_CHAR_CFG_UUID { 0x02, 0x29 }

static const uint8_t THOTH_WEAR_SERVICE_UUID_128[ATT_UUID_128_LEN] =
    thoth_wear_service_uuid_128_content;

/// Full attribute database. Every value attribute requires an encrypted
/// (bonded) link — UNAUTH is the ceiling for a Just Works device.
const struct attm_desc_128 thoth_wearps_att_db[THOTH_WEARPS_IDX_NB] = {
    [THOTH_WEARPS_IDX_SVC] = {ATT_DECL_PRIMARY_SERVICE_UUID, PERM(RD, ENABLE), 0, 0},

    [THOTH_WEARPS_IDX_INFO_CHAR] = {ATT_DECL_CHARACTERISTIC_UUID, PERM(RD, ENABLE), 0, 0},
    [THOTH_WEARPS_IDX_INFO_VAL] = {thoth_wear_info_uuid_128_content,
                                   PERM(RD, UNAUTH),
                                   PERM(RI, ENABLE) | PERM_VAL(UUID_LEN, PERM_UUID_128),
                                   sizeof(thoth_wear_info_t)},

    [THOTH_WEARPS_IDX_STATUS_CHAR] = {ATT_DECL_CHARACTERISTIC_UUID, PERM(RD, ENABLE), 0, 0},
    [THOTH_WEARPS_IDX_STATUS_VAL] = {thoth_wear_status_uuid_128_content,
                                     PERM(RD, UNAUTH) | PERM(NTF, UNAUTH),
                                     PERM(RI, ENABLE) | PERM_VAL(UUID_LEN, PERM_UUID_128),
                                     sizeof(thoth_wear_status_t)},
    [THOTH_WEARPS_IDX_STATUS_NTF_CFG] = {ATT_DESC_CLIENT_CHAR_CFG_UUID,
                                         PERM(RD, UNAUTH) | PERM(WRITE_REQ, UNAUTH), 0, 0},

    [THOTH_WEARPS_IDX_EVENT_CHAR] = {ATT_DECL_CHARACTERISTIC_UUID, PERM(RD, ENABLE), 0, 0},
    [THOTH_WEARPS_IDX_EVENT_VAL] = {thoth_wear_event_uuid_128_content,
                                    PERM(NTF, UNAUTH),
                                    PERM(RI, ENABLE) | PERM_VAL(UUID_LEN, PERM_UUID_128),
                                    sizeof(thoth_wear_event_t)},
    [THOTH_WEARPS_IDX_EVENT_NTF_CFG] = {ATT_DESC_CLIENT_CHAR_CFG_UUID,
                                        PERM(RD, UNAUTH) | PERM(WRITE_REQ, UNAUTH), 0, 0},

    [THOTH_WEARPS_IDX_CONTROL_CHAR] = {ATT_DECL_CHARACTERISTIC_UUID, PERM(RD, ENABLE), 0, 0},
    [THOTH_WEARPS_IDX_CONTROL_VAL] = {thoth_wear_control_uuid_128_content,
                                      PERM(WRITE_REQ, UNAUTH) | PERM(WRITE_COMMAND, UNAUTH),
                                      PERM(RI, ENABLE) | PERM_VAL(UUID_LEN, PERM_UUID_128),
                                      THOTH_WEAR_CONTROL_MAX_LEN},
};

static uint8_t thoth_wearps_init(struct prf_task_env *env, uint16_t *start_hdl,
                                 uint16_t app_task, uint8_t sec_lvl, void *params) {
  uint8_t status = attm_svc_create_db_128(
      start_hdl, THOTH_WEAR_SERVICE_UUID_128, NULL, THOTH_WEARPS_IDX_NB, NULL, env->task,
      &thoth_wearps_att_db[0],
      (sec_lvl & (PERM_MASK_SVC_DIS | PERM_MASK_SVC_AUTH | PERM_MASK_SVC_EKS)) |
          PERM(SVC_MI, DISABLE) | PERM_VAL(SVC_UUID_LEN, PERM_UUID_128));

  TRACE(2, "[THOTH_WEAR_PRF] db create status=0x%02x start_hdl=0x%04x", status, *start_hdl);

  if (status == ATT_ERR_NO_ERROR) {
    struct thoth_wearps_env_tag *penv = (struct thoth_wearps_env_tag *)ke_malloc(
        sizeof(struct thoth_wearps_env_tag), KE_MEM_ATT_DB);
    memset((uint8_t *)penv, 0, sizeof(struct thoth_wearps_env_tag));

    env->env = (prf_env_t *)penv;
    penv->shdl = *start_hdl;
    penv->prf_env.app_task =
        app_task | (PERM_GET(sec_lvl, SVC_MI) ? PERM(PRF_MI, ENABLE) : PERM(PRF_MI, DISABLE));
    penv->prf_env.prf_task = env->task | PERM(PRF_MI, DISABLE);

    env->id = TASK_ID_THOTH_WEARPS;
    thoth_wearps_task_init(&(env->desc), penv);
    ke_state_set(env->task, THOTH_WEARPS_IDLE);
  }
  return status;
}

static void thoth_wearps_destroy(struct prf_task_env *env) {
  struct thoth_wearps_env_tag *penv = (struct thoth_wearps_env_tag *)env->env;
  env->env = NULL;
  ke_free(penv);
}

static void thoth_wearps_create(struct prf_task_env *env, uint8_t conidx) {
  struct thoth_wearps_env_tag *penv = (struct thoth_wearps_env_tag *)env->env;
  if (penv != NULL && conidx < BLE_CONNECTION_MAX) {
    penv->status_ntf_enabled[conidx] = false;
    penv->event_ntf_enabled[conidx] = false;
  }
}

static void thoth_wearps_cleanup(struct prf_task_env *env, uint8_t conidx, uint8_t reason) {
  // Subscriptions do not survive a disconnect (CCC is per-bond in spec,
  // but gateways re-subscribe on every connect anyway).
  thoth_wearps_create(env, conidx);
}

const struct prf_task_cbs thoth_wearps_itf = {
    thoth_wearps_init,
    thoth_wearps_destroy,
    thoth_wearps_create,
    thoth_wearps_cleanup,
};

const struct prf_task_cbs *thoth_wearps_prf_itf_get(void) {
  return &thoth_wearps_itf;
}

#endif /* BLE_THOTH_WEAR_SERVER */

/// @} THOTH_WEARPS
