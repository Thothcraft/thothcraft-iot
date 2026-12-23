"""Compile the real Bma421 driver with fake vendor/I2C functions on a host."""
import os
import subprocess
import tempfile
from pathlib import Path

SRC = Path(__file__).resolve().parents[1] / "src"
FILES = {
    "drivers/Bma421_C/bma4_defs.h": r"""
#pragma once
#include <cstdint>
#include <cstddef>
constexpr int BMA4_OK=0, BMA4_E_COM_FAIL=-1, BMA4_I2C_INTF=0, BMA42X_VARIANT=0;
constexpr int BMA423_CHIP_ID=1, BMA425_CHIP_ID=2, BMA4_LATCH_MODE=0, BMA423_STEP_CNTR=0;
constexpr int BMA4_OUTPUT_DATA_RATE_100HZ=0, BMA4_ACCEL_NORMAL_AVG4=0, BMA4_CIC_AVG_MODE=0;
constexpr int BMA4_ACCEL_RANGE_2G=0, BMA4_ACCEL_RANGE_4G=1, BMA4_ACCEL_RANGE_8G=2, BMA4_ACCEL_RANGE_16G=3;
struct bma4_dev {
  int intf, variant, read_write_len, chip_id;
  int8_t (*bus_read)(uint8_t, uint8_t*, uint32_t, void*);
  int8_t (*bus_write)(uint8_t, const uint8_t*, uint32_t, void*);
  void* intf_ptr;
  void (*delay_us)(uint32_t, void*);
};
struct bma4_accel_config { int odr, range, bandwidth, perf_mode; };
struct bma4_accel { int16_t x, y, z; };
""",
    "drivers/Bma421_C/bma423.h": r"""
#pragma once
#include "bma4_defs.h"
extern int resetStatus, initStatus, readStatus, stepStatus;
extern bma4_accel reading;
inline int bma4_soft_reset(bma4_dev*) { return resetStatus; }
inline int bma423_init(bma4_dev* dev) { dev->chip_id=BMA423_CHIP_ID; return initStatus; }
inline int bma423_write_config_file(bma4_dev*) { return 0; }
inline int bma4_set_interrupt_mode(int, bma4_dev*) { return 0; }
inline int bma423_feature_enable(int, int, bma4_dev*) { return 0; }
inline int bma423_step_detector_enable(int, bma4_dev*) { return 0; }
inline int bma4_set_accel_enable(int, bma4_dev*) { return 0; }
inline int bma4_set_accel_config(bma4_accel_config*, bma4_dev*) { return 0; }
inline int bma4_read_accel_xyz(bma4_accel* out, bma4_dev*) { *out=reading; return readStatus; }
inline int bma423_step_counter_output(uint32_t* out, bma4_dev*) { *out=25; return stepStatus; }
inline int bma423_reset_step_counter(bma4_dev*) { return 0; }
""",
    "drivers/TwiMaster.h": r"""
#pragma once
#include <cstddef>
#include <cstdint>
namespace Pinetime::Drivers {
class TwiMaster {
public:
  enum class ErrorCodes { NoError };
  ErrorCodes Read(uint8_t, uint8_t, uint8_t*, size_t) { return ErrorCodes::NoError; }
  ErrorCodes Write(uint8_t, uint8_t, const uint8_t*, size_t) { return ErrorCodes::NoError; }
};
}
""",
    "libraries/delay/nrf_delay.h": """
#pragma once
inline void nrf_delay_ms(unsigned) {}
inline void nrf_delay_us(unsigned) {}
""",
    "libraries/log/nrf_log.h": """
#pragma once
#define NRF_LOG_WARNING(...) do {} while (false)
""",
    "test.cpp": r"""
#include <cassert>
#include "drivers/Bma421.h"
#include "drivers/Bma421_C/bma423.h"
#include "drivers/TwiMaster.h"
using namespace Pinetime::Drivers;
int resetStatus=-1, initStatus=-1, readStatus=0, stepStatus=0;
bma4_accel reading={0,0,1024};
int main() {
  TwiMaster twi;
  Bma421 sensor(twi, 0x18);
  sensor.SoftReset();
  sensor.Init();
  assert(!sensor.Process().valid);
  initStatus=0; // STOP can NACK even when the chip resets.
  sensor.Init();
  assert(sensor.IsOk());
  auto valid=sensor.Process();
  assert(valid.valid && valid.z==1024 && valid.stepsValid && valid.steps==25);
  stepStatus=-1;
  valid=sensor.Process();
  assert(valid.valid && !valid.stepsValid);
  readStatus=-1;
  for (int i=0; i<5; ++i) assert(!sensor.Process().valid);
  assert(!sensor.IsOk());
  sensor.SoftReset();
  sensor.Init();
  assert(sensor.IsOk());
  readStatus=0;
  reading={0,0,0};
  assert(!sensor.Process().valid);
  reading={2,3,1024};
  valid=sensor.Process();
  assert(valid.valid && valid.x==3 && valid.y==2);
}
""",
}


def test_bma421_failure_and_recovery():
    with tempfile.TemporaryDirectory() as d:
        tmp = Path(d)
        for name, content in FILES.items():
            path = tmp / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        exe = tmp / "test"
        subprocess.run([os.getenv("CXX", "g++"), "-std=gnu++17",
                        "-I" + str(tmp), "-I" + str(SRC),
                        str(SRC / "drivers/Bma421.cpp"), str(tmp / "test.cpp"),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    test_bma421_failure_and_recovery()
    print("BMA421 failure/recovery host test passed")
