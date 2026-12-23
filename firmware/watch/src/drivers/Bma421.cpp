#include "drivers/Bma421.h"
#include <libraries/delay/nrf_delay.h>
#include <libraries/log/nrf_log.h>
#include "drivers/TwiMaster.h"
#include <drivers/Bma421_C/bma423.h>

using namespace Pinetime::Drivers;

namespace {
  int8_t user_i2c_read(uint8_t reg_addr, uint8_t* reg_data, uint32_t length, void* intf_ptr) {
    auto bma421 = static_cast<Bma421*>(intf_ptr);
    return bma421->Read(reg_addr, reg_data, length) ? BMA4_OK : BMA4_E_COM_FAIL;
  }

  int8_t user_i2c_write(uint8_t reg_addr, const uint8_t* reg_data, uint32_t length, void* intf_ptr) {
    auto bma421 = static_cast<Bma421*>(intf_ptr);
    return bma421->Write(reg_addr, reg_data, length) ? BMA4_OK : BMA4_E_COM_FAIL;
  }

  void user_delay(uint32_t period_us, void* /*intf_ptr*/) {
    nrf_delay_us(period_us);
  }

  // Scale factors to convert accelerometer counts to milli-g
  // from datasheet: https://files.pine64.org/doc/datasheet/pinetime/BST-BMA421-FL000.pdf
  // The array index to use is stored in accel_conf.range
  constexpr int16_t accelScaleFactors[] = {
    [BMA4_ACCEL_RANGE_2G] = 1024, // LSB/g +/- 2g range
    [BMA4_ACCEL_RANGE_4G] = 512,  // LSB/g +/- 4g range
    [BMA4_ACCEL_RANGE_8G] = 256,  // LSB/g +/- 8g range
    [BMA4_ACCEL_RANGE_16G] = 128  // LSB/g +/- 16g range
  };
}

Bma421::Bma421(TwiMaster& twiMaster, uint8_t twiAddress) : twiMaster {twiMaster}, deviceAddress {twiAddress} {
  bma.intf = BMA4_I2C_INTF;
  bma.bus_read = user_i2c_read;
  bma.bus_write = user_i2c_write;
  bma.variant = BMA42X_VARIANT;
  bma.intf_ptr = this;
  bma.delay_us = user_delay;
  bma.read_write_len = 16;
}

void Bma421::Init() {
  isOk = false;
  // The reset command can be accepted by the chip even when the TWIM
  // STOP transaction times out. Probe the chip after bus recovery rather
  // than permanently disabling motion solely on the reset result.
  if (not isResetOk) {
    NRF_LOG_WARNING("BMA4 reset not acknowledged; probing sensor");
  }

  auto ret = bma423_init(&bma);
  if (ret != BMA4_OK) {
    NRF_LOG_WARNING("BMA4 bma423_init failed: %d", ret);
    return;
  }

  switch (bma.chip_id) {
    case BMA423_CHIP_ID:
      deviceType = DeviceTypes::BMA421;
      break;
    case BMA425_CHIP_ID:
      deviceType = DeviceTypes::BMA425;
      break;
    default:
      deviceType = DeviceTypes::Unknown;
      break;
  }

  ret = bma423_write_config_file(&bma);
  if (ret != BMA4_OK) {
    NRF_LOG_WARNING("BMA4 bma423_write_config_file failed: %d", ret);
    return;
  }

  ret = bma4_set_interrupt_mode(BMA4_LATCH_MODE, &bma);
  if (ret != BMA4_OK) {
    NRF_LOG_WARNING("BMA4 bma4_set_interrupt_mode failed: %d", ret);
    return;
  }

  ret = bma423_feature_enable(BMA423_STEP_CNTR, 1, &bma);
  if (ret != BMA4_OK) {
    NRF_LOG_WARNING("BMA4 bma423_feature_enable failed: %d", ret);
    return;
  }

  ret = bma423_step_detector_enable(0, &bma);
  if (ret != BMA4_OK) {
    NRF_LOG_WARNING("BMA4 bma423_step_detector_enable failed: %d", ret);
    return;
  }

  ret = bma4_set_accel_enable(1, &bma);
  if (ret != BMA4_OK) {
    NRF_LOG_WARNING("BMA4 bma4_set_accel_enable failed: %d", ret);
    return;
  }

  accel_conf.odr = BMA4_OUTPUT_DATA_RATE_100HZ;
  accel_conf.range = BMA4_ACCEL_RANGE_2G;
  accel_conf.bandwidth = BMA4_ACCEL_NORMAL_AVG4;
  accel_conf.perf_mode = BMA4_CIC_AVG_MODE;
  ret = bma4_set_accel_config(&accel_conf, &bma);
  if (ret != BMA4_OK) {
    NRF_LOG_WARNING("BMA4 bma4_set_accel_config failed: %d", ret);
    return;
  }

  readFailures = 0;
  isOk = true;
}

void Bma421::Reset() {
  uint8_t data = 0xb6;
  twiMaster.Write(deviceAddress, 0x7E, &data, 1);
}

bool Bma421::Read(uint8_t registerAddress, uint8_t* buffer, size_t size) {
  return twiMaster.Read(deviceAddress, registerAddress, buffer, size) == TwiMaster::ErrorCodes::NoError;
}

bool Bma421::Write(uint8_t registerAddress, const uint8_t* data, size_t size) {
  return twiMaster.Write(deviceAddress, registerAddress, data, size) == TwiMaster::ErrorCodes::NoError;
}

Bma421::Values Bma421::Process() {
  if (not isOk)
    return {};
  struct bma4_accel rawData;
  struct bma4_accel data;
  const auto ret = bma4_read_accel_xyz(&rawData, &bma);
  if (ret != BMA4_OK || (rawData.x == 0 && rawData.y == 0 && rawData.z == 0)) {
    if (++readFailures >= 5) {
      NRF_LOG_WARNING("BMA4 invalid motion, status %d; recovery pending", ret);
      isOk = false;
    }
    return {};
  }
  readFailures = 0;

  // Scale the measured ADC counts to units of 'binary milli-g'
  // where 1g = 1024 'binary milli-g' units.
  // See https://github.com/InfiniTimeOrg/InfiniTime/pull/1950 for
  // discussion of why we opted for scaling to 1024 rather than 1000.
  data.x = 1024 * rawData.x / accelScaleFactors[accel_conf.range];
  data.y = 1024 * rawData.y / accelScaleFactors[accel_conf.range];
  data.z = 1024 * rawData.z / accelScaleFactors[accel_conf.range];

  uint32_t steps = 0;
  const bool stepsValid = bma423_step_counter_output(&steps, &bma) == BMA4_OK;

  // X and Y axis are swapped because of the way the sensor is mounted in the PineTime
  return {steps, data.y, data.x, data.z, true, stepsValid};
}

bool Bma421::IsOk() const {
  return isOk;
}

void Bma421::ResetStepCounter() {
  bma423_reset_step_counter(&bma);
}

void Bma421::SoftReset() {
  isOk = false;
  isResetOk = false;
  auto ret = bma4_soft_reset(&bma);
  // Allow the reset to settle even when its final I2C transaction failed.
  nrf_delay_ms(2);
  if (ret == BMA4_OK) {
    isResetOk = true;
  } else {
    NRF_LOG_WARNING("BMA4 soft reset failed: %d", ret);
  }
}

Bma421::DeviceTypes Bma421::DeviceType() const {
  return deviceType;
}
