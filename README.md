# thothcraft-iot

All thothcraft hardware firmware + the RPi golden-image pipeline.

```bash
git clone --recurse-submodules https://github.com/Thothcraft/thothcraft-iot.git
```

| Component | Path | Upstream |
|---|---|---|
| Room node (RPi daemon) | `firmware/room-node` | Thothcraft/thothNode |
| ESP32 CSI | `firmware/esp32` | Thothcraft/thothESP |
| Watch | `firmware/watch` | Thothcraft/thothWatch (`thoth-1.16`) |
| Earbuds | `firmware/earbuds` | Thothcraft/thothBuds |
| Necklace (record-only) | `firmware/necklace` | Thothcraft/thothNecklace |
| Golden RPi image | `images/room-node` | builds `Thoth-RPi-*.img.xz` → thothNode releases |

Fleet contract: [docs/ble-contract.md](docs/ble-contract.md).
Agent rules: [AGENTS.md](AGENTS.md).
