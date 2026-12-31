#include "displayapp/screens/WatchFaceThothcraft.h"

#include <lvgl/lvgl.h>
#include <cstdio>
#include "components/ble/CompanionStyle.h"

#include "displayapp/screens/NotificationIcon.h"
#include "displayapp/screens/Symbols.h"
#include "components/battery/BatteryController.h"
#include "components/ble/BleController.h"
#include "components/ble/NotificationManager.h"
#include "components/motion/MotionController.h"
#include "components/settings/Settings.h"

using namespace Pinetime::Applications::Screens;

namespace {
  // Thothcraft palette (matches the app/website brand).
  constexpr uint32_t kCream = 0xF4F1E9;
  constexpr uint32_t kRust = 0xA3502E;
  constexpr uint32_t kStone = 0x8A8474;
  constexpr uint32_t kDim = 0x3A372E;

  // Thoth Cell: hexagon centred at (120, 50), radius ~28 px.
  constexpr lv_coord_t cx = 120;
  constexpr lv_coord_t cy = 50;

  lv_obj_t* MakeLine(lv_point_t* pts, uint16_t n, uint32_t color, uint8_t width) {
    lv_obj_t* line = lv_line_create(lv_scr_act(), nullptr);
    lv_line_set_points(line, pts, n);
    lv_obj_set_style_local_line_color(line, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, lv_color_hex(color));
    lv_obj_set_style_local_line_width(line, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, width);
    lv_obj_set_style_local_line_rounded(line, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, true);
    return line;
  }

  lv_obj_t* MakeLabel(uint32_t color) {
    lv_obj_t* label = lv_label_create(lv_scr_act(), nullptr);
    lv_obj_set_style_local_text_color(label, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, lv_color_hex(color));
    return label;
  }
}

WatchFaceThothcraft::WatchFaceThothcraft(Controllers::DateTime& dateTimeController,
                                         const Controllers::Battery& batteryController,
                                         const Controllers::Ble& bleController,
                                         const Controllers::AlarmController& alarmController,
                                         Controllers::NotificationManager& notificationManager,
                                         Controllers::Settings& settingsController,
                                         Controllers::MotionController& motionController)
  : currentDateTime {{}},
    dateTimeController {dateTimeController},
    bleController {bleController},
    notificationManager {notificationManager},
    settingsController {settingsController},
    motionController {motionController},
    statusIcons(batteryController, bleController, alarmController) {

  statusIcons.Create();

  notificationIcon = MakeLabel(kRust);
  lv_label_set_text_static(notificationIcon, NotificationIcon::GetIcon(false));
  lv_obj_align(notificationIcon, nullptr, LV_ALIGN_IN_TOP_LEFT, 0, 0);

  // Thoth Cell mark: outline hexagon + three inner ridges + core dot.
  hexPoints[0] = {cx, cy - 28};
  hexPoints[1] = {cx + 24, cy - 14};
  hexPoints[2] = {cx + 24, cy + 14};
  hexPoints[3] = {cx, cy + 28};
  hexPoints[4] = {cx - 24, cy + 14};
  hexPoints[5] = {cx - 24, cy - 14};
  hexPoints[6] = {cx, cy - 28};
  hex = MakeLine(hexPoints, 7, kCream, 2);

  ridgeA[0] = {cx, cy};
  ridgeA[1] = {cx, cy + 28};
  ridge1 = MakeLine(ridgeA, 2, kStone, 2);
  ridgeB[0] = {cx, cy};
  ridgeB[1] = {cx - 24, cy - 14};
  ridge2 = MakeLine(ridgeB, 2, kStone, 2);
  ridgeC[0] = {cx, cy};
  ridgeC[1] = {cx + 24, cy - 14};
  ridge3 = MakeLine(ridgeC, 2, kRust, 3);

  core = lv_obj_create(lv_scr_act(), nullptr);
  lv_obj_set_size(core, 10, 10);
  lv_obj_set_style_local_radius(core, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, LV_RADIUS_CIRCLE);
  lv_obj_set_style_local_bg_color(core, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, lv_color_hex(kCream));
  lv_obj_set_style_local_border_width(core, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, 0);
  lv_obj_set_pos(core, cx - 5, cy - 5);

  brand = MakeLabel(kStone);
  lv_label_set_text_static(brand, "THOTHCRAFT");
  lv_obj_align(brand, nullptr, LV_ALIGN_IN_TOP_MID, 0, 84);

  label_time = MakeLabel(kCream);
  lv_obj_set_style_local_text_font(label_time, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, &jetbrains_mono_42);
  lv_obj_align(label_time, nullptr, LV_ALIGN_CENTER, 0, 18);

  label_ampm = MakeLabel(kStone);
  lv_label_set_text_static(label_ampm, "");
  lv_obj_align(label_ampm, label_time, LV_ALIGN_OUT_RIGHT_TOP, 4, 0);

  label_date = MakeLabel(kStone);
  lv_obj_align(label_date, nullptr, LV_ALIGN_CENTER, 0, 52);

  // Link line: wearables only stream once paired with the Thothcraft app.
  label_link = MakeLabel(kRust);
  lv_label_set_text_static(label_link, "Open Thothcraft app");
  lv_obj_align(label_link, nullptr, LV_ALIGN_CENTER, 0, 76);

  stepValue = MakeLabel(kCream);
  lv_label_set_text_static(stepValue, "0");
  lv_obj_align(stepValue, nullptr, LV_ALIGN_IN_BOTTOM_RIGHT, 0, 0);

  taskRefresh = lv_task_create(RefreshTaskCallback, LV_DISP_DEF_REFR_PERIOD, LV_TASK_PRIO_MID, this);
  Refresh();
}

WatchFaceThothcraft::~WatchFaceThothcraft() {
  lv_task_del(taskRefresh);
  lv_obj_clean(lv_scr_act());
}

void WatchFaceThothcraft::Refresh() {
  statusIcons.Update();
  const auto style = Pinetime::Controllers::CompanionStyle::value.load();
  const auto tint = lv_color_hex(Pinetime::Controllers::CompanionStyle::Color(style));
  if (lastStyle != style) {
    lastStyle = style;
    const auto mode = (style >> 16) & 3;
    lv_label_set_text_static(brand, mode == 2 ? "LIVING CITY" : "THOTHCRAFT");
    lv_obj_realign(brand);
    lv_obj_set_hidden(hex, mode == 1);
    lv_obj_set_hidden(core, mode != 0);
    lv_obj_set_hidden(ridge1, mode != 0);
    lv_obj_set_hidden(ridge2, mode != 0);
    lv_obj_set_hidden(ridge3, mode != 0);
    if (mode != 1) {
      if (mode == 2) {
        hexPoints[0] = {cx - 36, cy + 20};
        hexPoints[1] = {cx, cy - 24};
        hexPoints[2] = {cx + 36, cy + 20};
        hexPoints[3] = hexPoints[0];
        hexPoints[4] = {cx + 10, cy + 20};
        hexPoints[5] = hexPoints[1];
      } else {
        hexPoints[0] = {cx, cy - 28};
        hexPoints[1] = {cx + 24, cy - 14};
        hexPoints[2] = {cx + 24, cy + 14};
        hexPoints[3] = {cx, cy + 28};
        hexPoints[4] = {cx - 24, cy + 14};
        hexPoints[5] = {cx - 24, cy - 14};
        hexPoints[6] = hexPoints[0];
      }
      lv_line_set_points(hex, hexPoints, mode == 2 ? 6 : 7);
    }
    lv_obj_set_style_local_line_color(hex, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, tint);
    lv_obj_set_style_local_text_color(label_time, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, tint);
    lv_obj_set_style_local_text_color(notificationIcon, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, tint);
    lv_obj_align(brand, nullptr, LV_ALIGN_IN_TOP_MID, 0, mode == 1 ? 62 : 84);
  }

  notificationState = notificationManager.AreNewNotificationsAvailable();
  if (notificationState.IsUpdated()) {
    lv_label_set_text_static(notificationIcon, NotificationIcon::GetIcon(notificationState.Get()));
  }

  linked = bleController.IsConnected();
  if (linked.IsUpdated()) {
    if (linked.Get()) {
      lv_label_set_text_static(label_link, "linked");
      lv_obj_set_style_local_text_color(label_link, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, lv_color_hex(kStone));
      lv_obj_set_style_local_line_color(ridge3, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, lv_color_hex(kRust));
    } else {
      lv_label_set_text_static(label_link, "Open Thothcraft app");
      lv_obj_set_style_local_text_color(label_link, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, lv_color_hex(kRust));
      lv_obj_set_style_local_line_color(ridge3, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, lv_color_hex(kDim));
    }
    lv_obj_realign(label_link);
  }

  currentDateTime = std::chrono::time_point_cast<std::chrono::minutes>(dateTimeController.CurrentDateTime());
  if (currentDateTime.IsUpdated()) {
    uint8_t hour = dateTimeController.Hours();
    uint8_t minute = dateTimeController.Minutes();
    if (settingsController.GetClockType() == Controllers::Settings::ClockType::H12) {
      const char* ampm = hour >= 12 ? "PM" : "AM";
      hour = hour % 12;
      if (hour == 0) {
        hour = 12;
      }
      lv_label_set_text_static(label_ampm, ampm);
      lv_label_set_text_fmt(label_time, "%d:%02d", hour, minute);
    } else {
      lv_label_set_text_static(label_ampm, "");
      lv_label_set_text_fmt(label_time, "%02d:%02d", hour, minute);
    }
    lv_obj_realign(label_time);
    lv_obj_realign(label_ampm);

    currentDate = std::chrono::time_point_cast<std::chrono::days>(currentDateTime.Get());
    if (currentDate.IsUpdated()) {
      lv_label_set_text_fmt(label_date,
                            "%s %d %s",
                            dateTimeController.DayOfWeekShortToString(),
                            dateTimeController.Day(),
                            dateTimeController.MonthShortToString());
      lv_obj_realign(label_date);
    }
  }



  stepCount = motionController.NbSteps();
  if (stepCount.IsUpdated()) {
    lv_label_set_text_fmt(stepValue, "%lu %s", stepCount.Get(), Symbols::shoe);
    lv_obj_realign(stepValue);
  }
}
