# Agent plan — thothcraft-iot (sense-node demotion + MQTT) and whispy SDK

You are one of three agents working **in parallel** on the thothcraft
architecture migration. You own `Thothcraft/thothcraft-iot` and any required
changes in the SDK repo `Thothcraft/whispy`. The Brain agent owns
`thothcraft-brain`, the Apps agent owns `thothcraft-apps`. A fourth agent
updates the website afterwards. Integrate only through the contracts below.

Read first: `AGENTS.md`, `docs/requirements.md`, `docs/design.md`,
`docs/ble-contract.md`, `docs/mqtt-topics.md`, and
https://docs.thothcraft.com/#/project/design.

## Context (current state)

- Monorepo (full history imported): `firmware/room-node` (Python package
  `thoth`, the RPi daemon), `firmware/esp32`, `firmware/watch`,
  `firmware/earbuds`, `firmware/necklace`, `images/room-node` (golden image).
- Sensor/actuator drivers are pip packages from `Thothcraft/whispy`
  (`packages/whispy-*`), installed by `firmware/room-node/setup/first-boot.sh`.
- Today the room node also runs heavy inference (torch, whisper-stt,
  occupancy models) — the Pi 5 is at its limit. Target: the node becomes a
  **sense node**; inference moves to the edge brain (mini PC).
- Room-node tests: `cd firmware/room-node && pip install -e . pytest && pytest -q tests`.
- Component `.github/workflows` inside `firmware/*` are inert; only root
  `.github/workflows/ci.yml` runs.
- Latest release `v1.3.15` on this repo (RPi image, ESP32 bin, watch zip,
  node debs/whl). The old release workflow lives at
  `firmware/room-node/.github/workflows/release.yml` and still references the
  retired repos (thothNode/thothApp/thothESP/thothWatch).

## Shared integration contract (binding)

| Item | Contract |
|---|---|
| Broker | Mosquitto on edge, `EDGE_MQTT_HOST` (default `thoth-edge.local`), port 1883; username = `node_id`, password = node token |
| Registration | `POST https://api.thothcraft.com/v1/edge/register` with a user JWT, body `{"kind":"node","name":..,"hostname":..}` → `{"node_id","token","mqtt":{"username","password"}}`. Store in `/etc/thoth/edge.json` (0600). Pairing flow obtains the user JWT (existing `thoth pair`). |
| Topics | `thoth/<node_id>/<subject>`; envelope `{"v":1,"ts":float,"node_id":str,"subject":str,"data":{}}`; LWT retained `thoth/<node_id>/state` = `online`/`offline`. Subjects per `docs/mqtt-topics.md` |
| Commands | edge → node `thoth/<node_id>/cmd/<action>`, reply `.../cmd/<action>/ack` |
| Edge RPC | `POST <EDGE_HTTP_URL>/v1/...` with node token as Bearer; brain exposes inference endpoints; client returns `None` on failure (≤ 3 s timeout) |
| Edge discovery | mDNS `_thoth-edge._tcp` / `thoth-edge.local`; env overrides `EDGE_MQTT_HOST`, `EDGE_HTTP_URL` |
| BLE | unchanged — `docs/ble-contract.md` is binding for apps too |

## Tasks

1. **Edge bus** — `firmware/room-node/thoth/edge_bus.py`: MQTT publisher
   (paho-mqtt ≥ 2), LWT, auto-reconnect, bounded in-memory queue (drop
   oldest at 10k), `publish(subject, data)`; disabled cleanly when no
   `/etc/thoth/edge.json`.
2. **Edge client** — `thoth/edge_client.py`: `edge_rpc(path, json, timeout=3)`
   → dict | None.
3. **Wire emitters** — publish occupancy, radar features, CSI frames
   (downsampled to ≤ 10 Hz), BLE presence, audio level, actuator status from
   the existing sensing loop. Local recording/dashboard/history must keep
   working unchanged.
4. **Command handler** — subscribe `thoth/<node_id>/cmd/#`; map `actuate`
   to the existing actuator layer; always ack with explicit success/failure.
5. **Registration** — extend `thoth pair` (CLI) to call
   `/v1/edge/register` and write `/etc/thoth/edge.json`.
6. **Sense-only install** — `setup/first-boot.sh`: profile flag
   `THOTH_PROFILE=sense` (default) skips torch, whisper-stt, occupancy model
   seeding; `THOTH_PROFILE=full` keeps today's behaviour. Node falls back to
   rule-based occupancy when the edge is unreachable.
7. **Golden image** — `images/room-node/*`: build the sense profile; target
   ≤ 1 GiB compressed; publish as `Thoth-RPi-<ver>.img.xz`.
8. **Release workflow** — root `.github/workflows/release.yml` (tag `v*`):
   build ESP32 bin (`firmware/esp32`), watch DFU zip (`firmware/watch`),
   node wheel/sdist/debs (`firmware/room-node/packaging`), `SHA256SUMS`,
   upload to **this repo's** release. Keep asset names compatible with the
   website regexes: `Thoth-?RPi.*\.img\.(gz|xz)`, `thoth_.*_(amd64|arm64)\.deb`,
   `thoth_csi.*\.bin`, `thothiot.*\.zip`, `Thoth.*\.pkg`, `SHA256SUMS`.
   Remove references to retired repos. Delete the inert
   `firmware/room-node/.github/workflows/release.yml` afterwards.
9. **whispy SDK** (in `Thothcraft/whispy`, separate PR): add
   `contracts/schemas/mqtt-envelope.schema.json` + fixtures for each subject;
   bump core version; nothing else unless required.
10. **Docs** — update `docs/design.md` (mark edge bus/client as implemented),
    `docs/mqtt-topics.md` if subjects change (additive only),
    `firmware/room-node/README.md` (sense profile, pairing).

## Tests

- `firmware/room-node/tests/test_edge_bus.py` — mocked paho client: envelope
  schema, LWT set before connect, queue bounds, disabled without config.
- `tests/test_edge_client.py` — `httpx.MockTransport`/`responses`: success,
  timeout → None, 401 → None.
- `tests/test_mqtt_contract.py` — every subject the node publishes validates
  against `docs/mqtt-topics.md` / whispy `mqtt-envelope.schema.json`.
- `tests/test_cmd_handler.py` — actuate command → actuator called → ack with
  explicit result; unknown action → error ack.
- Root CI (`.github/workflows/ci.yml`) runs the room-node suite; add a job that
  runs `bash -n` on `images/room-node/*.sh`.

## Integration checks

1. Local Mosquitto (`docker run -p 1883:1883 eclipse-mosquitto:2` with
   anonymous allowed for the test) + `mosquitto_sub -t 'thoth/#' -v`: run the
   daemon with a fake `/etc/thoth/edge.json` → see `state online` + sensing
   subjects; kill daemon → retained `offline`.
2. Once the Brain agent's edge profile exists: `docker compose -f
   thothcraft-brain/deploy/edge/compose.yaml up mosquitto brain` and confirm
   ingest rows appear (coordinate via the PR description, don't edit brain).
3. `images/room-node`: dry-run `bash -n` on all scripts; full build only if
   a Linux/WSL host with loop devices is available.

## Rules

- Branch `agent/iot-sense-node`; PR to `main` with merge commit.
- Fork firmware (watch/earbuds/necklace) is out of scope except the release
  workflow build steps; upstream syncs use subtree merges (`AGENTS.md`).
- Necklace stays record-only; IMU comes from the watch.
- No secrets, no large binaries in git.
