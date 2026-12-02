# thothcraft-iot — agent guide

Umbrella repo for every thothcraft hardware firmware and the golden-image
pipeline. Component sources live in submodules — **edit inside the submodule,
commit + push there, then bump the pointer here** (submodule flow, below).

## Layout

| Path | Repo | Component |
|---|---|---|
| `firmware/room-node` | Thothcraft/thothNode | RPi sense node daemon (whispy plugins, BLE commissioning, dashboard) |
| `firmware/esp32` | Thothcraft/thothESP | ESP32 CSI firmware (rx / tx / zb variants) |
| `firmware/watch` | Thothcraft/thothWatch | PineTime watch (InfiniTime fork, branch `thoth-1.16`) |
| `firmware/earbuds` | Thothcraft/thothBuds | PineBuds (EriksPineBuds fork) |
| `firmware/necklace` | Thothcraft/thothNecklace | omi CV1 pendant — record-only (extracted from the apps monorepo, full history kept) |
| `images/room-node` | — | golden RPi image pipeline (build-img.sh, wsl-build.sh, chroot-setup.sh, firstrun.sh, thoth-prov, flash.cmd) |
| `docs/ble-contract.md` | — | fleet names + service UUIDs — update on any GATT change |

## Rules

- Each submodule keeps its own upstream fork remote (`origin` = Thothcraft
  repo, `upstream` = upstream project). Rebase onto upstream inside the
  submodule, never squash-merge the forks.
- `git clone --recurse-submodules` to get everything; `git submodule update
  --remote` to pull latest inside a component.
- The BLE/GATT contract is `docs/ble-contract.md` — it is binding for both
  firmware and the apps repo (`thothcraft-apps` consumes it).
- Necklace is record-only; IMU comes from the watch. Do not re-add IMU
  plumbing on the pendant.
- Big binary artifacts (`.img`, `.img.xz`, build outputs) never enter this
  repo — images publish to the thothNode GitHub release.
