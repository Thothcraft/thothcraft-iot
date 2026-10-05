#include "components/ble/ScanService.h"
#include "components/ble/NimbleController.h"
#include <cstring>
#include <nrf_log.h>

#define min // workaround: nimble's min/max macros conflict with libstdc++
#define max
#include <host/ble_hs_adv.h>
#include <host/ble_hs_id.h>
#undef max
#undef min

using namespace Pinetime::Controllers;

namespace {
  // 0004yyxx-78fc-48fe-8e23-433b3a1942d0
  constexpr ble_uuid128_t CharUuid(uint8_t x, uint8_t y) {
    return ble_uuid128_t {.u = {.type = BLE_UUID_TYPE_128},
                          .value = {0xd0, 0x42, 0x19, 0x3a, 0x3b, 0x43, 0x23, 0x8e,
                                    0xfe, 0x48, 0xfc, 0x78, x, y, 0x04, 0x00}};
  }

  // 00040000-78fc-48fe-8e23-433b3a1942d0
  constexpr ble_uuid128_t scanServiceUuid {CharUuid(0x00, 0x00)};
  // NOTIFY — packed window entries, see OnServiceData note below.
  constexpr ble_uuid128_t scanResultCharUuid {CharUuid(0x01, 0x00)};
  // WRITE — 0x01 start duty-cycled passive scan, 0x00 stop.
  constexpr ble_uuid128_t scanControlCharUuid {CharUuid(0x02, 0x00)};

  int ScanServiceCallback(uint16_t /*conn*/, uint16_t attr_handle,
                          struct ble_gatt_access_ctxt* ctxt, void* arg) {
    auto* svc = static_cast<ScanService*>(arg);
    return svc->OnServiceData(attr_handle, ctxt);
  }

  int ScanDiscCallback(ble_gap_event* event, void* arg) {
    auto* svc = static_cast<ScanService*>(arg);
    return svc->OnDiscEvent(event);
  }

  void ScanTimerCallback(TimerHandle_t timer) {
    auto* svc = static_cast<ScanService*>(pvTimerGetTimerID(timer));
    svc->OnTimer();
  }

  // 1.5 s passive window every 6 s — 25% radio duty, negligible battery
  // cost next to the display.
  constexpr int32_t scanWindowMs = 1500;
  constexpr int32_t scanCycleMs = 6000;
}

ScanService::ScanService(NimbleController& nimble)
  : nimble {nimble},
    characteristicDefinition {{.uuid = &scanResultCharUuid.u,
                               .access_cb = ScanServiceCallback,
                               .arg = this,
                               .flags = BLE_GATT_CHR_F_NOTIFY,
                               .val_handle = &scanResultHandle},
                              {.uuid = &scanControlCharUuid.u,
                               .access_cb = ScanServiceCallback,
                               .arg = this,
                               .flags = BLE_GATT_CHR_F_WRITE},
                              {0}},
    serviceDefinition {
      {.type = BLE_GATT_SVC_TYPE_PRIMARY,
       .uuid = &scanServiceUuid.u,
       .characteristics = characteristicDefinition},
      {0},
    } {
}

void ScanService::Init() {
  int res = ble_gatts_count_cfg(serviceDefinition);
  ASSERT(res == 0);
  res = ble_gatts_add_svcs(serviceDefinition);
  ASSERT(res == 0);

  scanTimer = xTimerCreate("bleScan", pdMS_TO_TICKS(scanCycleMs), pdTRUE,
                           this, ScanTimerCallback);
  // Scanning is on by default — the watch is a fleet observer; the
  // control char lets a central cut the duty cycle if needed.
  StartScan();
}

int ScanService::OnServiceData(uint16_t /*attributeHandle*/, ble_gatt_access_ctxt* ctxt) {
  if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR || OS_MBUF_PKTLEN(ctxt->om) < 1) {
    return 0;
  }
  uint8_t cmd = ctxt->om->om_data[0];
  if (cmd != 0) {
    StartScan();
  } else {
    StopScan();
  }
  return 0;
}

void ScanService::SubscribeNotification(uint16_t attributeHandle) {
  if (attributeHandle == scanResultHandle) {
    scanResultNotificationEnabled = true;
  }
}

void ScanService::UnsubscribeNotification(uint16_t attributeHandle) {
  if (attributeHandle == scanResultHandle) {
    scanResultNotificationEnabled = false;
  }
}

void ScanService::StartScan() {
  if (scanEnabled) {
    return;
  }
  scanEnabled = true;
  if (!addrResolved) {
    ble_hs_id_infer_auto(0, &ownAddrType);
    addrResolved = true;
  }
  if (scanTimer != nullptr) {
    xTimerStart(scanTimer, 0);
  }
  OnTimer(); // first window immediately
}

void ScanService::StopScan() {
  scanEnabled = false;
  if (scanTimer != nullptr) {
    xTimerStop(scanTimer, 0);
  }
  if (discActive) {
    ble_gap_disc_cancel();
    discActive = false;
  }
}

void ScanService::OnTimer() {
  if (!scanEnabled || discActive) {
    return;
  }
  struct ble_gap_disc_params params;
  memset(&params, 0, sizeof(params));
  params.passive = 1; // passive — never probes advertisers
  params.filter_duplicates = 0;
  params.itvl = 0x0010; // 10 ms
  params.window = 0x0010;
  int rc = ble_gap_disc(ownAddrType, scanWindowMs, &params,
                        ScanDiscCallback, this);
  if (rc == 0) {
    discActive = true;
    memset(window, 0, sizeof(window));
  }
}

int ScanService::OnDiscEvent(ble_gap_event* event) {
  switch (event->type) {
    case BLE_GAP_EVENT_DISC: {
      const auto* desc = &event->disc;
      // Advertiser name (complete or shortened) for the map label.
      struct ble_hs_adv_fields fields;
      memset(&fields, 0, sizeof(fields));
      ble_hs_adv_parse_fields(&fields, desc->data, desc->length_data);
      const char* name = nullptr;
      uint8_t nameLen = 0;
      if (fields.name != nullptr) {
        name = reinterpret_cast<const char*>(fields.name);
        nameLen = fields.name_len;
      }
      Remember(desc->addr.val, desc->rssi, name, nameLen);
      return 0;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
      discActive = false;
      FlushWindow();
      return 0;
    default:
      return 0;
  }
}

void ScanService::Remember(const uint8_t* mac, int8_t rssi, const char* name, uint8_t nameLen) {
  Entry* slot = nullptr;
  Entry* weakest = &window[0];
  for (auto& e : window) {
    if (!e.used) {
      slot = &e;
      break;
    }
    if (memcmp(e.mac, mac, 6) == 0) {
      slot = &e;
      break;
    }
    if (e.rssi < weakest->rssi) {
      weakest = &e;
    }
  }
  if (slot == nullptr) {
    if (rssi <= weakest->rssi) {
      return; // window full of stronger signals
    }
    slot = weakest;
  }
  if (slot->used && slot->rssi > rssi) {
    return; // existing sighting is stronger
  }
  memcpy(slot->mac, mac, 6);
  slot->rssi = rssi;
  slot->used = true;
  if (name != nullptr && nameLen > 0) {
    const uint8_t n = nameLen < 8 ? nameLen : 8;
    memcpy(slot->name, name, n);
    slot->name[n] = '\0';
  }
}

void ScanService::FlushWindow() {
  if (!scanResultNotificationEnabled) {
    return;
  }
  uint16_t conn = nimble.connHandle();
  if (conn == 0 || conn == BLE_HS_CONN_HANDLE_NONE) {
    return;
  }
  // Packet: seq | nEntries | entries {mac[6] rssi nameLen name[8]}
  // ≤ 3 entries per notify keeps the payload under the default MTU;
  // loop until the window is fully drained.
  while (true) {
    uint8_t buf[1 + 1 + 3 * (6 + 1 + 1 + 8)];
    size_t written = 0;
    for (size_t i = 0; i < windowSize && written < 3; i++) {
      auto& e = window[i];
      if (!e.used) {
        continue;
      }
      size_t off = 2 + written * (6 + 1 + 1 + 8);
      memcpy(buf + off, e.mac, 6);
      buf[off + 6] = static_cast<uint8_t>(e.rssi);
      const uint8_t nameLen = static_cast<uint8_t>(strlen(e.name));
      buf[off + 7] = nameLen;
      memcpy(buf + off + 8, e.name, 8);
      written++;
      e.used = false; // drained
    }
    if (written == 0) {
      return;
    }
    buf[0] = seq++;
    buf[1] = static_cast<uint8_t>(written);
    const size_t len = 2 + written * (6 + 1 + 1 + 8);
    auto* om = ble_hs_mbuf_from_flat(buf, len);
    if (om != nullptr) {
      ble_gattc_notify_custom(conn, scanResultHandle, om);
    }
  }
}
