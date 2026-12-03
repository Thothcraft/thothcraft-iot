# thothcraft-iot — design

## Position in the system

```
 watch / buds / necklace ──BLE──► phone/desktop app ──► edge brain
                     └────BLE──► room node ──MQTT/HTTP──► edge brain ──WSS tunnel──► cloud brain
 ESP32 CSI ──USB serial──► room node
```

The room node is a **sense node**: it hosts drivers (whispy plugins), does
light feature extraction, and forwards events. Fusion, timeline storage and
inference run on the edge brain (`thothcraft-brain`, `BRAIN_PROFILE=edge`).

## Components

### firmware/room-node (`thoth` Python package)
- **Plugin host**: loads whispy sensor/actuator plugins (dreamhat radar, csi,
  sensehat, mic, camera, face, occupancy features).
- **Edge bus** (`thoth/edge_bus.py`): MQTT publisher, topic
  `thoth/<node_id>/<subject>`, retained LWT `thoth/<node_id>/state`,
  bounded 10k queue, per-subject rate limits (CSI/radar/BLE/audio/IMU
  ≤ 10 Hz), `thoth/<node_id>/cmd/<action>` handled by
  `thoth/edge_cmd.py` → whispy actuators → `.../ack`.
- **Edge client** (`thoth/edge_client.py`): HTTP RPC to the edge;
  returns `None` when unreachable so callers fall back to local logic
  (rule-based presence-snr@1 keeps running).
- **Commissioning GATT**: `a0630100` service over BlueZ/`dbus_next`.
- **Dashboard / local API**: FastAPI on the node (`/api/v1/*`), files staging,
  1 Hz sensing history.
- **systemd**: `thoth.service`; first boot via `setup/first-boot.sh`,
  hostname via `setup/device-hostname.sh`.

### images/room-node
raspios-lite (trixie, arm64) → loop-mount in WSL/Linux → qemu-aarch64 chroot →
sparse clone of this repo (`firmware/room-node`) + whispy packages from the SDK repo → run
`first-boot.sh` → enable SPI/I2C, `resize` in cmdline → shrink → `xz`.
Output `Thoth-RPi-<ver>.img.xz` uploaded to this repo's releases.

### firmware/esp32
ESP-IDF firmware for ESP32-C6. Roles: CSI receiver (default), transmitter,
Zigbee. Serial console protocol switches roles (`role=send`). Consumed by
`whispy-sensor-csi` on the node.

### firmware/watch
InfiniTime 1.16 fork: `WatchFaceThothcraft` default face (monochrome cell
mark), BLE name `thothWatch`, IMU service `32403790-…`, DFU via MCUboot.

### firmware/earbuds
EriksPineBuds fork with `thoth_wear` profile (`services/ble_profiles/thoth_wear`)
and `app_thoth_wear` server.

### firmware/necklace
omi CV1 (nRF5340, Zephyr/NCS). Record-only build; capture LED states;
MCUboot OTA with the SD-card caveat (`docs/cv1-bootloader.md`).

### whispy SDK (external: Thothcraft/whispy)
Plugin framework (`packages/whispy`) + per-device packages
(`whispy-sensor-*`, `whispy-actuator-*`), contracts in `contracts/`. The room
node pins and pip-installs them; image builds fetch from the SDK repo.

## Interfaces

| Interface | Contract |
|---|---|
| BLE (devices ↔ apps/nodes) | `docs/ble-contract.md` |
| MQTT (nodes → edge) | `docs/mqtt-topics.md` |
| Edge registration | `POST <cloud>/v1/edge/register` → node token (brain repo) |
| Releases | GitHub releases on this repo; website Download page reads `releases/latest` |

## Key decisions

- **Monorepo with history** instead of submodules: one checkout, one CI, one
  release stream; forks synced by subtree merge.
- **Sense/compute split**: Pi 5 cannot sustain torch+whisper; inference moved
  to the edge brain (mini PC, 30+ GB RAM).
- **MQTT** (Mosquitto on edge) for fan-in: retained state, LWT presence,
  trivial on microcontrollers later.
- **No LFS**: GitHub LFS quota made the 9 GB dataset history untenable;
  datasets belong in object storage, not git.
