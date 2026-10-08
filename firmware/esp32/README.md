# thoth-esp32

ESP32-C6 firmware for the Thothcraft Wi-Fi sensing nodes.

## Projects

| Project | Role | Output |
|---------|------|--------|
| `firmware/csi_send` | TX broadcaster — raw CSI frames + BLE/self stats injected into the air | UDP broadcast CSI stream on the sensing channel |
| `firmware/csi_recv` | Serial receiver — feeds `whispy-sensor-csi` on the host | UART lines: `CSI_DATA`, `WIFI_DATA`, `BLE_DATA`, `SELF_DATA` |

Radio-scan extension (Wi-Fi scan + BLE advert + radio env telemetry): `docs/SCAN_EXTENSION.md`.

## Build

Requires ESP-IDF **v5.5** (`C:\Users\ggad\esp\esp-idf` on the Windows dev box).

```powershell
# Windows (PowerShell)
& C:\Users\ggad\esp\esp-idf\export.ps1
cd firmware\csi_send   # or firmware\csi_recv
idf.py set-target esp32c6 build
```

```bash
# Linux/macOS
. ~/esp/esp-idf/export.sh
cd firmware/csi_recv
idf.py set-target esp32c6 build
```

## Flash

Requires `esptool` (`pip install esptool`). Flash from the project `build/`
dir with `idf.py -p <PORT> flash`, or use the checked-in prebuilt images:

```powershell
python flash.py --port COM10 --image csi_send
```

Offsets (ESP32-C6, 2MB flash, DIO @ 80MHz):

| Offset | Image |
|--------|-------|
| `0x0` | `bootloader.bin` |
| `0xa000` | `partition-table.bin` |
| `0x20000` | `<project>.bin` |

`prebuilt/<project>/` carries the last verified images (built 2026-10-06,
IDF v5.5, radio-scan extension included).

## Host side

The receiver emits line-delimited records at **921600 baud**; the
`whispy-sensor-csi` adapter binds them. On a Thoth node the serial port is
auto-detected via ESP32 USB descriptors (see `sensor_detection.py`).
