# thoth-fork delta

This fork of [InfiniTime](https://github.com/InfiniTimeOrg/InfiniTime)
serves the Thothcraft data-collection pipeline (watch → phone app → Brain).
Delta vs upstream is intentionally minimal and additive.

## Changes

- **`CMakeLists.txt`** — `VERSION 1.16.0 → 1.16.99` so the build is
  identifiable via the Device Information Service firmware revision
  and watch settings.
- **`src/components/ble/MotionService.{h,cpp}`** — new characteristic
  **`00030003-78fc-48fe-8e23-433b3a1942d0`** ("motion stamped"), READ+NOTIFY,
  packed 11-byte payload:

  | Offset | Type    | Field        |
  |--------|---------|--------------|
  | 0      | int16le | acc_x (1g=1024) |
  | 2      | int16le | acc_y         |
  | 4      | int16le | acc_z         |
  | 6      | uint32le| tick_ms (FreeRTOS tick, ms since boot) |
  | 10     | uint8   | seq (wraps at 255) |

  Emitted alongside the stock `00030002` raw-values notifications whenever
  `MotionController::Update` produces a changed sample (~10 Hz system poll,
  unchanged while sleeping). `seq` lets the gateway detect dropped
  notifications; `tick_ms` gives a device-side timestamp for Brain
  `SensorSampleV1` uplink.

## Not changed (deliberately)

- System poll period stays 100 ms — it also drives the BLE service-discovery
  deferral timer and watchdog handling.
- Stock `00030001/00030002` characteristics unchanged — Gadgetbridge/InfiniLink
  compatibility preserved.
- No screen-gating added: `UpdateMotion()` already runs unconditionally, so
  accel streams continue with the screen off.

## Build

```sh
docker run --rm -v ${PWD}:/sources infinitime/infinitime-build
# → build/output/pinetime-mcuboot-app-dfu-1.16.99.zip
```

Flash via the thoth-app "Firmware update" button (Nordic Secure DFU) or any
DFU-capable companion app.
