# thothcraft-iot — requirements

Scope: every device that senses or acts in the physical world. Compute-heavy
inference lives in `thothcraft-brain` (edge profile); this repo produces
**evidence** and executes **actuation**.

## Functional requirements

| ID | Requirement | Component |
|---|---|---|
| IOT-F1 | Room nodes publish occupancy evidence (radar, CSI, BLE presence, audio level) as MQTT events to the edge brain within 2 s of capture | room-node |
| IOT-F2 | Room nodes keep recording locally when the edge brain is unreachable and backfill on reconnect | room-node |
| IOT-F3 | Unprovisioned room nodes advertise `thoth-setup-*` and accept Wi-Fi credentials over BLE (`a0630100/a0630101`) | room-node |
| IOT-F4 | A flashed golden image boots to a working node with zero manual steps beyond BLE provisioning; hostname `thoth-<name>` | images/room-node |
| IOT-F5 | ESP32 boards provide CSI frames over USB serial to a room node; role (rx/tx/zb) switchable at runtime without reflash | esp32 |
| IOT-F6 | The watch streams IMU windows and heart rate over BLE; it is the fleet's IMU source | watch |
| IOT-F7 | The necklace records audio only (no IMU), with an honest capture LED (green recording / blue muted) | necklace |
| IOT-F8 | Earbuds expose the `thoth_wear` BLE service (wear state, controls) | earbuds |
| IOT-F9 | All devices advertise `thoth*` names and are discoverable by service UUID (see `ble-contract.md`) | all |
| IOT-F10 | Sensor/actuator drivers are whispy plugins from the SDK repo (Thothcraft/whispy), installed via pip | room-node |
| IOT-F11 | Room nodes execute actuation commands received from the edge brain (smart-home relays, Sense HAT) and report status | room-node |

## Non-functional requirements

| ID | Requirement |
|---|---|
| IOT-N1 | Room node runs on a Raspberry Pi 5 / 4 GB without torch or LLM workloads (sense-only footprint < 1.5 GB RAM) |
| IOT-N2 | Golden image ≤ 2 GiB compressed (GitHub release asset limit) |
| IOT-N3 | Event envelopes are versioned (`<subject>.v<N>`); breaking changes add a new version, never mutate one |
| IOT-N4 | Firmware OTA must never brick a device; necklace OTA requires SD ejected (stock MCUboot SPI3 sharing) |
| IOT-N5 | No secrets in firmware images; Wi-Fi creds only via BLE provisioning, node tokens via edge registration |
| IOT-N6 | Forks (watch/earbuds/necklace) stay rebaseable onto upstream via subtree merges |
| IOT-N7 | All code open source; prefer open hardware (PineTime, PineBuds, RPi, ESP32) |

## Out of scope

Model training and fusion inference (brain), user-facing UI (apps), account
management (brain cloud profile).
