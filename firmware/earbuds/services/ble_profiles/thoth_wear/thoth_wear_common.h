/*
 * Thoth wearable service (thoth.wear/v1) — wire layout shared by the
 * BLE profile, the app wrapper and the gateways (thothApp, thothNode).
 * Spec: architecture/wearables-integration.md §3.
 *
 * Copyright 2026 Thothcraft. Part of the thothBuds fork; see THOTH_FORK.md.
 */
#ifndef _THOTH_WEAR_COMMON_H_
#define _THOTH_WEAR_COMMON_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THOTH_WEAR_PROTO 1

#define THOTH_WEAR_FW_MAJOR 1
#define THOTH_WEAR_FW_MINOR 4
#define THOTH_WEAR_FW_PATCH 0

// INFO.caps
#define THOTH_CAP_GESTURE_EVENTS (1u << 0)
#define THOTH_CAP_BATTERY (1u << 1)
#define THOTH_CAP_SESSION_FEEDBACK (1u << 2)
#define THOTH_CAP_ANC (1u << 3)
#define THOTH_CAP_TWS_PEER_STATUS (1u << 4)
#define THOTH_CAP_MIC_HFP (1u << 5)

// STATUS.flags
#define THOTH_FLAG_TWS_LINKED (1u << 0)
#define THOTH_FLAG_A2DP_STREAMING (1u << 1)
#define THOTH_FLAG_SCO_CALL (1u << 2)
#define THOTH_FLAG_ANC_ON (1u << 3)
#define THOTH_FLAG_CHARGING (1u << 4)
#define THOTH_FLAG_ROLE_MASTER (1u << 5)

typedef enum {
    THOTH_SIDE_UNKNOWN = 0,
    THOTH_SIDE_LEFT = 1,
    THOTH_SIDE_RIGHT = 2,
} thoth_side_t;

typedef enum {
    THOTH_GESTURE_NONE = 0,
    THOTH_GESTURE_SINGLE_TAP = 1,
    THOTH_GESTURE_DOUBLE_TAP = 2,
    THOTH_GESTURE_TRIPLE_TAP = 3,
    THOTH_GESTURE_LONG_PRESS = 4,
} thoth_gesture_t;

typedef enum {
    THOTH_SESSION_IDLE = 0,
    THOTH_SESSION_LISTENING = 1,
    THOTH_SESSION_PROCESSING = 2,
    THOTH_SESSION_SPEAKING = 3,
} thoth_session_t;

// CONTROL opcodes
#define THOTH_WEAR_CONTROL_MAX_LEN 9  // op + u64 epoch is the largest frame
#define THOTH_OP_SESSION_STATE 0x01  // + u8 thoth_session_t
#define THOTH_OP_EVENT_MASK 0x02     // + u8 (0 thoth-only, 1 all gestures)
#define THOTH_OP_EPOCH 0x03          // + u64 le gateway epoch ms

typedef struct __attribute__((packed)) {
    uint8_t proto;
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t fw_patch;
    uint8_t side;
    uint16_t caps;
    uint8_t reserved;
} thoth_wear_info_t;  // 8 bytes

typedef struct __attribute__((packed)) {
    uint8_t seq;
    uint32_t tick_ms;
    uint8_t batt_local;  // percent, 0xFF unknown
    uint8_t batt_peer;   // percent, 0xFF unknown
    uint8_t flags;
    uint8_t session;
} thoth_wear_status_t;  // 9 bytes

typedef struct __attribute__((packed)) {
    uint8_t seq;
    uint32_t tick_ms;
    uint8_t side;
    uint8_t gesture;
    uint16_t action;
} thoth_wear_event_t;  // 9 bytes

#ifdef __cplusplus
}
#endif

#endif  // _THOTH_WEAR_COMMON_H_
