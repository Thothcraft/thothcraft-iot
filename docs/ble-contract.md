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
