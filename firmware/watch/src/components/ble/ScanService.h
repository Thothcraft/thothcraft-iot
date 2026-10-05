#pragma once
#include <cstdint>

#define min // workaround: nimble's min/max macros conflict with libstdc++
#define max
#include <host/ble_gap.h>
#include <host/ble_hs.h>
#undef max
#undef min
#include <FreeRTOS.h>
#include <timers.h>
#include <atomic>

namespace Pinetime {
  namespace Controllers {
    class NimbleController;

    /// thoth-fork: passive neighbor scan — the watch contributes its own
    /// view of nearby BLE advertisers to the fleet relation map (a second
    /// observer for triangulation). A duty-cycled ble_gap_disc passively
    /// collects {mac, rssi, name} and pushes each window's strongest
    /// reports on char 00040001 while a central subscribes.
    ///
    /// Scan runs regardless of display/sleep state — the whole point is
    /// a wrist-level observer that keeps feeding the map when pockets
    /// put phones to sleep.
    class ScanService {
    public:
      ScanService(NimbleController& nimble);
      void Init();
      int OnServiceData(uint16_t attributeHandle, ble_gatt_access_ctxt* ctxt);
      void SubscribeNotification(uint16_t attributeHandle);
      void UnsubscribeNotification(uint16_t attributeHandle);

      void StartScan();
      void StopScan();
      void OnTimer();
      int OnDiscEvent(ble_gap_event* event);

      bool Running() const {
        return scanEnabled;
      }

    private:
      NimbleController& nimble;
      struct ble_gatt_chr_def characteristicDefinition[3];
      struct ble_gatt_svc_def serviceDefinition[2];
      uint16_t scanResultHandle = 0;
      std::atomic_bool scanResultNotificationEnabled {false};
      std::atomic_bool scanEnabled {false};
      TimerHandle_t scanTimer = nullptr;
      uint8_t ownAddrType = 0;
      bool addrResolved = false;
      bool discActive = false;
      uint8_t seq = 0;

      // Strongest-N reports of the current window (dedup by MAC).
      static constexpr size_t windowSize = 8;
      struct Entry {
        uint8_t mac[6] = {0};
        int8_t rssi = -128;
        char name[9] = {0}; // truncated advertiser name
        bool used = false;
      };
      Entry window[windowSize];
      void FlushWindow();
      void Remember(const uint8_t* mac, int8_t rssi, const char* name, uint8_t nameLen);
    };
  }
}
