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

- **`src/components/ble/ScanService.{h,cpp}`** — new GATT service
  `00040000-78fc-48fe-8e23-433b3a1942d0` ("neighbor scan"), a wrist-level
  BLE observer for the fleet relation map:

  | Char | UUID | Access | Payload |
  |------|------|--------|---------|
  | result | `00040001` | NOTIFY | `seq u8 | n u8 | n×(mac[6] rssi i8 nameLen u8 name[8])` |
  | control | `00040002` | WRITE | `0x01` start duty-cycled scan / `0x00` stop |

  A passive `ble_gap_disc` runs a 1.5 s window every 6 s (on by default);
  each window's strongest ≤8 MACs are deduplicated and flushed as
  notifications, 3 entries per packet. Scanning runs in every
  SystemTaskState — the watch keeps observing with the screen off.
  `NimbleController` gained the `scanService` member + subscribe routing.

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

Flash via the thoth-app "Firmware update" button — it drives the watch's
own `00001530` legacy DFU service over the live BLE link (the app-side
service writes the image to external flash, then mcuboot swaps it on
reboot). The `nordic_dfu` package is NOT compatible with this service —
it speaks Nordic Secure DFU, which the application image doesn't implement.
