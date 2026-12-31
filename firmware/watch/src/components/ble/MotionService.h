#pragma once
#define min // workaround: nimble's min/max macros conflict with libstdc++
#define max
#include <host/ble_gap.h>
#include <atomic>
#undef max
#undef min

namespace Pinetime {
  namespace Controllers {
    class NimbleController;
    class MotionController;

    class MotionService {
    public:
      MotionService(NimbleController& nimble, Controllers::MotionController& motionController);
      void Init();
      int OnStepCountRequested(uint16_t attributeHandle, ble_gatt_access_ctxt* context);
      void OnNewStepCountValue(uint32_t stepCount);
      void OnNewMotionValues(int16_t x, int16_t y, int16_t z);

      // thoth-fork: true while a central subscribes the timestamped char —
      // MotionController uses this to keep emitting every tick even when
      // x/y/z are unchanged (constant stream for the IMU gateway).
      bool StampedNotificationsEnabled() const {
        return motionStampedNotificationEnabled;
      }

      void SubscribeNotification(uint16_t attributeHandle);
      void UnsubscribeNotification(uint16_t attributeHandle);

    private:
      NimbleController& nimble;
      Controllers::MotionController& motionController;

      struct ble_gatt_chr_def characteristicDefinition[5];
      struct ble_gatt_svc_def serviceDefinition[2];

      uint16_t styleHandle;
      uint16_t stepCountHandle;
      uint16_t motionValuesHandle;
      // thoth-fork: timestamped+sequenced raw-motion characteristic
      uint16_t motionStampedHandle;
      std::atomic_bool stepCountNotificationEnabled {false};
      std::atomic_bool motionValuesNotificationEnabled {false};
      std::atomic_bool motionStampedNotificationEnabled {false};
      std::atomic<uint8_t> stampedSeq {0};
    };
  }
}
