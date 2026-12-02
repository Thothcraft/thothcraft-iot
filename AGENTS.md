# thothcraft-iot — agent guide

Monorepo for all thothcraft hardware: sense-node daemon, firmware and the
golden RPi image. Sensor/actuator drivers come from the **whispy SDK**
([Thothcraft/whispy](https://github.com/Thothcraft/whispy)). Every component was imported with full
history (`git log -- firmware/watch` works). Requirements/design:
[docs/requirements.md](docs/requirements.md), [docs/design.md](docs/design.md).

## Layout

| Path | Component | Formerly |
|---|---|---|
| `firmware/room-node` | RPi sense-node daemon (`thoth` pkg: whispy host, BLE commissioning, dashboard, MQTT publisher) | Thothcraft/thothNode |
| `firmware/esp32` | ESP32-C6 CSI firmware (rx / tx / zb roles) | Thothcraft/thothESP |
| `firmware/watch` | PineTime watch — InfiniTime fork | Thothcraft/thothWatch (`thoth-1.16`) |
| `firmware/earbuds` | PineBuds — EriksPineBuds fork, `thoth_wear` BLE service | Thothcraft/thothBuds |
| `firmware/necklace` | omi CV1 pendant — **record-only** | omi `omi/firmware` |
| `images/room-node` | golden RPi image pipeline | `_rpi` scripts |
| `docs/` | requirements, design, BLE + MQTT contracts | — |

## Rules

- **Upstream syncs for forks** (watch/earbuds/necklace) use subtree merges:
  `git fetch https://github.com/InfiniTimeOrg/InfiniTime main && git merge -X subtree=firmware/watch/ FETCH_HEAD`.
  Never squash upstream history.
- Watch third-party libs (lvgl, littlefs, arduinoFFT) are the only submodules
  (root `.gitmodules`): `git submodule update --init firmware/watch/src/libs/*`.
- `docs/ble-contract.md` is binding for firmware **and** `thothcraft-apps`.
- Necklace is record-only; IMU comes from the watch.
- No LFS and no large binaries: images/datasets publish as GitHub release
  assets on this repo (`Thothcraft/thothcraft-iot/releases`). Historical LFS
  datasets were dropped during import (placeholders remain in old commits).
- whispy packages install from the SDK repo: `pip install "git+https://github.com/Thothcraft/whispy#subdirectory=packages/<pkg>"`. Driver changes go there, not here.
- Component-level CI under `firmware/*/.github` is inert (GitHub only runs
  root workflows); root workflows live in `.github/workflows/` with path filters.
