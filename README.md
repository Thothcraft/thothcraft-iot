# thothcraft-iot

All thothcraft hardware in one repo — room sense nodes, ESP32 CSI, watch,
earbuds, necklace, the whispy sensing framework and the RPi golden image.

| Component | Path |
|---|---|
| Room sense node (RPi daemon) | `firmware/room-node` |
| ESP32 CSI | `firmware/esp32` |
| Watch (PineTime) | `firmware/watch` |
| Earbuds (PineBuds) | `firmware/earbuds` |
| Necklace (omi CV1, record-only) | `firmware/necklace` |
| whispy sensing plugins | `sensing/whispy` |
| Golden RPi image | `images/room-node` |

Releases (RPi image, ESP32 bin, watch DFU zip): https://github.com/Thothcraft/thothcraft-iot/releases

Docs: [requirements](docs/requirements.md) · [design](docs/design.md) ·
[BLE contract](docs/ble-contract.md) · [MQTT topics](docs/mqtt-topics.md) ·
https://docs.thothcraft.com
