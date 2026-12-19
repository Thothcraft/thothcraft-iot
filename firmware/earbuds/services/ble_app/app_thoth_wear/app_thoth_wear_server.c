/**
 ****************************************************************************************
 * @addtogroup APP
 * @brief Thoth wearable service (thoth.wear/v1) — application layer:
 *        status sampling, gesture → EVENT routing, CONTROL handling.
 *        Copyright 2026 Thothcraft — part of the thothBuds fork (THOTH_FORK.md).
 * @{
 ****************************************************************************************
 */

#include "rwip_config.h"

#if (BLE_APP_THOTH_WEAR)

#include <string.h>
#include <stddef.h>
#include "app.h"
#include "app_task.h"
#include "app_thoth_wear_server.h"
#include "thoth_wearps_task.h"
#include "arch.h"
#include "co_bt.h"
#include "prf.h"
#include "prf_types.h"
#include "prf_utils.h"
#include "hal_trace.h"
#include "hal_timer.h"
#include "app_ble_mode_switch.h"
#include "app_battery.h"

#ifdef IBRT
#include "app_tws_ibrt.h"
#include "app_tws_if.h"
#include "app_ibrt_customif_cmd.h"
/* app_ibrt_if.h is C++-only (literal `extern "C"`, bare enum params); we only
 * need this one prototype. */
ibrt_role_e app_ibrt_if_get_ibrt_role(void);
#endif

#ifdef ANC_APP
#include "app_anc.h"
#endif

#include "app_bt.h"
#include "btapp.h"

struct app_thoth_wear_env_tag app_thoth_wear_env;
static uint32_t thoth_session_updated_ms;

/*
 * Helpers
 ****************************************************************************************
 */
static uint32_t thoth_tick_ms(void) {
  return TICKS_TO_MS(hal_sys_timer_get());
}

static uint8_t thoth_side(void) {
#ifdef IBRT
  return app_tws_is_left_side() ? THOTH_SIDE_LEFT : THOTH_SIDE_RIGHT;
#else
  return THOTH_SIDE_UNKNOWN;
#endif
}

static bool thoth_owns_gateway_link(void) {
#ifdef IBRT
  // The bud holding the mobile (phone/gateway) link is the one whose
  // GATT server the gateway is subscribed to.
  if (!app_tws_ibrt_tws_link_connected()) {
    return true;  // single-bud mode — nobody else can forward
  }
  return app_ibrt_if_get_ibrt_role() == IBRT_MASTER;
#else
  return true;
#endif
}

static void thoth_sample_status(thoth_wear_status_t *st) {
  memset(st, 0, sizeof(*st));
  st->batt_local = 0xFF;
  st->batt_peer = 0xFF;

  APP_BATTERY_MV_T volt = 0;
  uint8_t level = 0;
  enum APP_BATTERY_STATUS_T bstatus = APP_BATTERY_STATUS_INVALID;
  if (app_battery_get_info(&volt, &level, &bstatus) == 0) {
    // app_battery levels are 0..APP_BATTERY_LEVEL_NUM-1 steps; map to %.
    if (level <= 100) {
      st->batt_local = (uint8_t)((level * 100u) / (APP_BATTERY_LEVEL_NUM > 1 ? (APP_BATTERY_LEVEL_NUM - 1) : 1));
      if (st->batt_local > 100) st->batt_local = 100;
    }
    if (bstatus == APP_BATTERY_STATUS_CHARGING) {
      st->flags |= THOTH_FLAG_CHARGING;
    }
  }

#ifdef IBRT
  if (app_tws_ibrt_tws_link_connected()) {
    st->flags |= THOTH_FLAG_TWS_LINKED;
    ibrt_ctrl_t *ctrl = app_tws_ibrt_get_bt_ctrl_ctx();
    if (ctrl != NULL && ctrl->peer_battery_volt > 0) {
      // Peer reports millivolts; linear map over the LiPo working band.
      int32_t mv = (int32_t)ctrl->peer_battery_volt;
      int32_t pct = (mv - 3300) * 100 / (4200 - 3300);
      if (pct < 0) pct = 0;
      if (pct > 100) pct = 100;
      st->batt_peer = (uint8_t)pct;
    }
  }
  if (app_ibrt_if_get_ibrt_role() == IBRT_MASTER) {
    st->flags |= THOTH_FLAG_ROLE_MASTER;
  }
#endif

  if (app_bt_is_a2dp_streaming(BT_DEVICE_ID_1)) {
    st->flags |= THOTH_FLAG_A2DP_STREAMING;
  }
  if (app_bt_is_hfp_audio_on()) {
    st->flags |= THOTH_FLAG_SCO_CALL;
  }
#ifdef ANC_APP
  if (app_anc_work_status()) {
    st->flags |= THOTH_FLAG_ANC_ON;
  }
#endif
  st->session = app_thoth_wear_env.session;
}

/*
 * Profile READ callbacks
 ****************************************************************************************
 */
void app_thoth_wear_fill_info(thoth_wear_info_t *info) {
  memset(info, 0, sizeof(*info));
  info->proto = THOTH_WEAR_PROTO;
  info->fw_major = THOTH_WEAR_FW_MAJOR;
  info->fw_minor = THOTH_WEAR_FW_MINOR;
  info->fw_patch = THOTH_WEAR_FW_PATCH;
  info->side = thoth_side();
  info->caps = THOTH_CAP_GESTURE_EVENTS | THOTH_CAP_BATTERY | THOTH_CAP_SESSION_FEEDBACK |
               THOTH_CAP_MIC_HFP;
#ifdef ANC_APP
  info->caps |= THOTH_CAP_ANC;
#endif
#ifdef IBRT
  info->caps |= THOTH_CAP_TWS_PEER_STATUS;
#endif
}

void app_thoth_wear_fill_status(thoth_wear_status_t *status) {
  thoth_sample_status(status);
  status->seq = app_thoth_wear_env.status_seq;
  status->tick_ms = thoth_tick_ms();
}

/*
 * Notifications
 ****************************************************************************************
 */
static void thoth_send_status(const thoth_wear_status_t *st) {
  struct thoth_wearps_send_status_cmd *cmd = KE_MSG_ALLOC(
      THOTH_WEARPS_SEND_STATUS_CMD, prf_get_task_from_id(TASK_ID_THOTH_WEARPS), TASK_APP,
      thoth_wearps_send_status_cmd);
  cmd->status = *st;
  ke_msg_send(cmd);
}

static void thoth_send_event(const thoth_wear_event_t *ev) {
  struct thoth_wearps_send_event_cmd *cmd = KE_MSG_ALLOC(
      THOTH_WEARPS_SEND_EVENT_CMD, prf_get_task_from_id(TASK_ID_THOTH_WEARPS), TASK_APP,
      thoth_wearps_send_event_cmd);
  cmd->event = *ev;
  ke_msg_send(cmd);
}

void app_thoth_wear_status_poll(void) {
  // Gateway voice-state lease. Never leave the LEDs indicating a dead session.
  if (app_thoth_wear_env.session != THOTH_SESSION_IDLE &&
      (uint32_t)(thoth_tick_ms() - thoth_session_updated_ms) > 180000u) {
    app_thoth_wear_env.session = THOTH_SESSION_IDLE;
  }
  thoth_wear_status_t st;
  thoth_sample_status(&st);
  // Compare everything except seq/tick.
  if (app_thoth_wear_env.status_valid &&
      memcmp(&st.batt_local, &app_thoth_wear_env.last_status.batt_local,
             sizeof(st) - offsetof(thoth_wear_status_t, batt_local)) == 0) {
    return;
  }
  app_thoth_wear_env.status_seq++;
  st.seq = app_thoth_wear_env.status_seq;
  st.tick_ms = thoth_tick_ms();
  app_thoth_wear_env.last_status = st;
  app_thoth_wear_env.status_valid = true;
  thoth_send_status(&st);
}

void app_thoth_wear_emit_forwarded_event(const thoth_wear_event_t *event) {
  thoth_wear_event_t ev = *event;
  app_thoth_wear_env.event_seq++;
  ev.seq = app_thoth_wear_env.event_seq;
  TRACE(3, "[THOTH_WEAR] fwd event side=%d gesture=%d action=0x%04x", ev.side, ev.gesture,
        ev.action);
  thoth_send_event(&ev);
}

bool app_thoth_wear_on_gesture(bool is_left, thoth_gesture_t gesture, uint16_t action) {
  const bool thoth_action = (action >= 0x0010);
  if (!thoth_action && !app_thoth_wear_env.event_all_gestures) {
    return false;
  }
  thoth_wear_event_t ev;
  memset(&ev, 0, sizeof(ev));
  ev.tick_ms = thoth_tick_ms();
  ev.side = is_left ? THOTH_SIDE_LEFT : THOTH_SIDE_RIGHT;
  ev.gesture = (uint8_t)gesture;
  ev.action = action;

  if (thoth_owns_gateway_link()) {
    app_thoth_wear_env.event_seq++;
    ev.seq = app_thoth_wear_env.event_seq;
    TRACE(3, "[THOTH_WEAR] event side=%d gesture=%d action=0x%04x", ev.side, ev.gesture,
          ev.action);
    thoth_send_event(&ev);
  } else {
#ifdef IBRT
    TRACE(0, "[THOTH_WEAR] forwarding gesture to TWS master");
    app_ibrt_customif_thoth_event_send((uint8_t *)&ev, sizeof(ev));
#endif
  }
  // Thoth actions are consumed here; stock actions still run locally.
  return thoth_action;
}

/*
 * Profile → app messages
 ****************************************************************************************
 */
static int app_thoth_wear_control_ind_handler(ke_msg_id_t const msgid,
                                              struct thoth_wearps_control_ind *param,
                                              ke_task_id_t const dest_id,
                                              ke_task_id_t const src_id) {
  if (param->length < 1) {
    return (KE_MSG_CONSUMED);
  }
  switch (param->data[0]) {
    case THOTH_OP_SESSION_STATE:
      if (param->length >= 2 && param->data[1] <= THOTH_SESSION_SPEAKING) {
        app_thoth_wear_env.session = param->data[1];
        thoth_session_updated_ms = thoth_tick_ms();
        TRACE(1, "[THOTH_WEAR] session=%d", app_thoth_wear_env.session);
        app_thoth_wear_status_poll();
      }
      break;
    case THOTH_OP_EVENT_MASK:
      if (param->length >= 2) {
        app_thoth_wear_env.event_all_gestures = (param->data[1] != 0);
        TRACE(1, "[THOTH_WEAR] event_all=%d", app_thoth_wear_env.event_all_gestures);
      }
      break;
    case THOTH_OP_EPOCH:
      if (param->length >= 9) {
        memcpy(&app_thoth_wear_env.gateway_epoch_ms, &param->data[1], sizeof(uint64_t));
        app_thoth_wear_env.epoch_tick_ms = thoth_tick_ms();
        TRACE(2, "[THOTH_WEAR] epoch ref lo=%u tick=%u",
              (uint32_t)app_thoth_wear_env.gateway_epoch_ms, app_thoth_wear_env.epoch_tick_ms);
      }
      break;
    default:
      TRACE(1, "[THOTH_WEAR] unknown control op 0x%02x", param->data[0]);
      break;
  }
  return (KE_MSG_CONSUMED);
}

static int app_thoth_wear_ntf_cfg_ind_handler(ke_msg_id_t const msgid,
                                              struct thoth_wearps_ntf_cfg_ind *param,
                                              ke_task_id_t const dest_id,
                                              ke_task_id_t const src_id) {
  TRACE(3, "[THOTH_WEAR] conidx=%d %s ntf=%d", param->conidx,
        param->which == 0 ? "STATUS" : "EVENT", param->enabled);
  if (param->which == 0 && param->enabled) {
    // Fresh subscriber — push the current snapshot immediately.
    app_thoth_wear_env.status_valid = false;
    app_thoth_wear_status_poll();
  }
  return (KE_MSG_CONSUMED);
}

static int app_thoth_wear_default_handler(ke_msg_id_t const msgid, void const *param,
                                          ke_task_id_t const dest_id, ke_task_id_t const src_id) {
  return (KE_MSG_CONSUMED);
}

const struct ke_msg_handler app_thoth_wear_msg_handler_list[] = {
    {KE_MSG_DEFAULT_HANDLER, (ke_msg_func_t)app_thoth_wear_default_handler},
    {THOTH_WEARPS_CONTROL_IND, (ke_msg_func_t)app_thoth_wear_control_ind_handler},
    {THOTH_WEARPS_NTF_CFG_IND, (ke_msg_func_t)app_thoth_wear_ntf_cfg_ind_handler},
};

const struct ke_state_handler app_thoth_wear_table_handler = {
    &app_thoth_wear_msg_handler_list[0],
    (sizeof(app_thoth_wear_msg_handler_list) / sizeof(struct ke_msg_handler))};

/*
 * Lifecycle
 ****************************************************************************************
 */
void app_thoth_wear_server_init(void) {
  TRACE(0, "[THOTH_WEAR] init");
  memset(&app_thoth_wear_env, 0, sizeof(app_thoth_wear_env));
  app_thoth_wear_env.session = THOTH_SESSION_IDLE;
}

void app_thoth_wear_add_server(void) {
  TRACE(0, "[THOTH_WEAR] adding thoth.wear/v1 to GATT database");
  struct gapm_profile_task_add_cmd *req = KE_MSG_ALLOC_DYN(
      GAPM_PROFILE_TASK_ADD_CMD, TASK_GAPM, TASK_APP, gapm_profile_task_add_cmd, 0);
  req->operation = GAPM_PROFILE_TASK_ADD;
  // Encrypted (bonded) link required — see thoth_wearps.c.
  req->sec_lvl = PERM(SVC_AUTH, UNAUTH);
  req->prf_task_id = TASK_ID_THOTH_WEARPS;
  req->app_task = TASK_APP;
  req->start_hdl = 0;
  ke_msg_send(req);
}

#endif //(BLE_APP_THOTH_WEAR)

/// @} APP
