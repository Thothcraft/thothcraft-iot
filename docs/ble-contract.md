# thothcraft BLE contract

Every fleet device advertises a `thoth*` name; apps discover devices by
service UUID, not name. This document is the single source of truth —
change it when any device's GATT surface changes.

## Advertised names

Canonical advert format: `thothcraft-<role>-<id6>` (id6 = machine-id/device-id
prefix). Legacy names keep matching app-side for already-flashed nodes.

| Device | BLE name | Notes |
|---|---|---|
| room node (RPi) | `thothcraft-room1-<id6>` | provisioning shim + daemon both advertise this (always-on) |
| ESP32 CSI | `thoth-csi-rx` / `thoth-csi-tx` / `thoth-csi-zb` | per-variant |
| watch | `thothcraft-watch-<id6>` (target; ships `thothWatch` until firmware rename) | InfiniTime fork |
| earbuds | `thothBuds` | EriksPineBuds fork |
| necklace | `thoth` → `thothNecklace` | record-only; renamed via device-name char on connect |

## Services / characteristics

| UUID | Device | Purpose |
|---|---|---|
| `a0630100-…` | room node | WiFi commissioning (unprovisioned beacon `thoth-setup-*`) |
| `a0630101-…` | room node | WiFi creds write char — app posts `{"ssid","psk"}`; `{"forget":true}` drops the saved connection → state returns to `idle` |
| `32403790-…` | watch | IMU service (accel stream → `imu.window.v1` subject `watch`) |
| DIS `2a26` | all | firmware revision string |
| DFU / SMP | watch, necklace | MCUboot OTA (see `firmware/necklace/docs/cv1-bootloader.md`) |

## App-side rules

- Scan filter: any `thoth*` prefix or known service UUID.
- IMU source is the **watch** — the necklace is record-only, no IMU
  subscription (prevents the 3.0.21 CCCD retry storm).
- Necklace OTA requires SD card ejected — stock MCUboot shares SPI3
  between external NOR and SD (see `firmware/necklace/docs/cv1-bootloader.md`).

## Sense→compute credential chaining (room1 → brain)

The edge brain ships headless — the user's only onboarding action is the
existing phone→room1 BLE write. The brain must then receive the same
Wi-Fi credentials **over BLE from room1**, never from the phone.

- The brain advertises `thothcraft-brain-<id6>` with the **same**
  commissioning service `a0630100` and the same characteristic layout
  (`a0630101` CONFIGURE write, `a0630102` STATUS read+notify,
  `a0630104` DEVICE_ID, `a0630105` NODE_INFO). From room1's perspective
  commissioning the brain is identical to how the phone commissioned it.
- room1 acts as BLE **central** toward the brain: it opens a managed
  connection (reconnect-on-drop), writes
  `{"ssid","psk","node":{device_id,name,ip,port}}` to `a0630101` — the
  extra `node` object identifies the sense partner so the brain records
  who owns it — then subscribes to `a0630102`.
- Brain STATUS values: `unprovisioned` → `provisioning` → `online` |
  `failed:<reason>`. On `failed:*` or while room1 has no LAN creds, the
  link **stays up**: room1 re-pushes credentials when its own Wi-Fi
  (re)connects. The brain keeps advertising and accepts re-writes until
  `online`.
- On `online`, room1 reads `a0630105` NODE_INFO to learn the brain's
  `{ip, port}` HTTP API for the periodic sensory-data handoff, and
  records the link (`compute:` in room1's own NODE_INFO, plus the
  `compute.link` observation). The Devices UI reads the brain's
  `/v1/local/compute-link` for the reverse direction.
- `a0630102` notifications on the brain carry the same JSON state shape
  room1 exposes for phone commissioning.

## PineTime companion settings

Encrypted write on `00030004-78fc-48fe-8e23-433b3a1942d0` in the existing
motion service. Exactly five bytes carry version 1, layout (0 Cell, 1 Digital,
2 City), RGB565 little-endian and a six-bit launcher favorites mask (Timer,
Alarm, Steps, Music, Stopwatch, Weather in ascending bit order). The phone
restores Edge Brain preferences after reconnect. The launcher moves favorites
first when reopened. Other apps remain available. The phone sends selected
alerts over the existing Alert Notification Service. The watch has no microphone.
