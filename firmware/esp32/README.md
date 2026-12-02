# thoth-esp32

ESP32-C6 firmware for the Thothcraft Wi-Fi sensing nodes.

## Firmware

**One unified image** — `firmware/thoth_csi` — serves all roles. The
role is resolved at boot from NVS (`thoth/role`), falling back to the
Kconfig `THOTH_CSI_ROLE_*` default (`recv`).

| Role | Behavior |
|------|----------|
| `send` | ESP-NOW probe broadcaster (1a:00:00:00:00:00 → broadcast, configured rate) + `thoth-csi-tx` BLE beacon |
| `recv` | CSI capture → UART `CSI_DATA` + radio-env scan `WIFI_DATA`/`BLE_DATA`/`SELF_DATA` + `thoth-csi-rx` BLE beacon — feeds `whispy-sensor-csi` |
| `zb`   | Raw IEEE 802.15.4 scanner + broadcaster (ch 11–26 sweep): `ZB_DATA` frame lines → `zigbee_scan` observations; `zb tx <hex|text>` console broadcast; `thoth-csi-zb` BLE beacon. No Zigbee stack (ZBOSS/ZCL) — frames are MAC-layer only; it detects ZB traffic but can't join networks or address bulbs. |

**Role flip without reflash** — serial console (921600 baud):

```
role=send     # persist + reboot as transmitter
role=recv     # persist + reboot as receiver
role=zb       # persist + reboot as 802.15.4 scanner/broadcaster
role?         # print current role
zb?           # zb-role counters (running/ch/sweep/rx/tx/dropped)
zb ch 15      # pin the radio to channel 15 (stops sweeping)
zb sweep      # resume 11-26 sweep
zb tx cafe00  # broadcast a raw payload (hex or text, <=100B)
```

Radio-scan extension details: `docs/SCAN_EXTENSION.md`.

## Build

Requires ESP-IDF **v5.5** (`C:\Users\ggad\esp\esp-idf` on the Windows dev box).

```powershell
# Windows (PowerShell)
& C:\Users\ggad\esp\esp-idf\export.ps1
cd firmware\thoth_csi
idf.py set-target esp32c6 build
```

```bash
# Linux/macOS
. ~/esp/esp-idf/export.sh
cd firmware/thoth_csi
idf.py set-target esp32c6 build
```

## Flash

Requires `esptool` (`pip install esptool`). Flash from the project `build/`
dir with `idf.py -p <PORT> flash`, or use the checked-in prebuilt images:

```powershell
python flash.py --port COM10    # flashes thoth_csi
```

Offsets (ESP32-C6, 2MB flash, DIO @ 80MHz):

| Offset | Image |
|--------|-------|
| `0x0` | `bootloader.bin` |
| `0xa000` | `partition-table.bin` |
| `0x20000` | `<project>.bin` |

`prebuilt/thoth_csi/` carries the last verified image (built 2026-10-08,
IDF v5.5, radio-scan extension included). Defaults to `recv` — send
`role=send` over the console to make a broadcaster.

## Host side

The receiver emits line-delimited records at **921600 baud**; the
`whispy-sensor-csi` adapter binds them. On a Thoth node the serial port is
auto-detected via ESP32 USB descriptors (see `sensor_detection.py`).
