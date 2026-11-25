#pragma once

#include <lvgl/src/lv_core/lv_obj.h>
#include <chrono>
#include <cstdint>
#include <memory>
#include "displayapp/screens/Screen.h"
#include "components/datetime/DateTimeController.h"
#include "components/ble/BleController.h"
#include "displayapp/widgets/StatusIcons.h"
#include "utility/DirtyValue.h"
#include "displayapp/apps/Apps.h"

namespace Pinetime {
  namespace Controllers {
    class Settings;
    class Battery;
    class Ble;
    class AlarmController;
    class NotificationManager;
    class HeartRateController;
    class MotionController;
  }

  namespace Applications {
    namespace Screens {

      // Thothcraft default face: brand palette, Thoth Cell mark, and a link
      // line that tells the wearer whether the Thothcraft app is connected.
      class WatchFaceThothcraft : public Screen {
      public:
        WatchFaceThothcraft(Controllers::DateTime& dateTimeController,
                            const Controllers::Battery& batteryController,
                            const Controllers::Ble& bleController,
                            const Controllers::AlarmController& alarmController,
                            Controllers::NotificationManager& notificationManager,
                            Controllers::Settings& settingsController,
                            Controllers::HeartRateController& heartRateController,
                            Controllers::MotionController& motionController);
        ~WatchFaceThothcraft() override;

        void Refresh() override;

      private:
        Utility::DirtyValue<std::chrono::time_point<std::chrono::system_clock, std::chrono::minutes>> currentDateTime {};
        Utility::DirtyValue<std::chrono::time_point<std::chrono::system_clock, std::chrono::days>> currentDate;
        Utility::DirtyValue<uint32_t> stepCount {};
        Utility::DirtyValue<uint8_t> heartbeat {};
        Utility::DirtyValue<bool> heartbeatRunning {};
        Utility::DirtyValue<bool> notificationState {};
        Utility::DirtyValue<bool> linked {};

        lv_point_t hexPoints[7];
        lv_point_t ridgeA[2];
        lv_point_t ridgeB[2];
        lv_point_t ridgeC[2];

        lv_obj_t* hex;
        lv_obj_t* ridge1;
        lv_obj_t* ridge2;
        lv_obj_t* ridge3;
        lv_obj_t* core;
        lv_obj_t* brand;
        lv_obj_t* label_time;
        lv_obj_t* label_ampm;
        lv_obj_t* label_date;
        lv_obj_t* label_link;
        lv_obj_t* heartbeatValue;
        lv_obj_t* stepValue;
        lv_obj_t* notificationIcon;

        Controllers::DateTime& dateTimeController;
        const Controllers::Ble& bleController;
        Controllers::NotificationManager& notificationManager;
        Controllers::Settings& settingsController;
        Controllers::HeartRateController& heartRateController;
        Controllers::MotionController& motionController;

        lv_task_t* taskRefresh;
        Widgets::StatusIcons statusIcons;
      };
    }

    template <>
    struct WatchFaceTraits<WatchFace::Thothcraft> {
      static constexpr WatchFace watchFace = WatchFace::Thothcraft;
      static constexpr const char* name = "Thothcraft";

      static Screens::Screen* Create(AppControllers& controllers) {
        return new Screens::WatchFaceThothcraft(controllers.dateTimeController,
                                                controllers.batteryController,
                                                controllers.bleController,
                                                controllers.alarmController,
                                                controllers.notificationManager,
                                                controllers.settingsController,
                                                controllers.heartRateController,
                                                controllers.motionController);
      };

      static bool IsAvailable(Pinetime::Controllers::FS& /*filesystem*/) {
        return true;
      }
    };
  }
}
