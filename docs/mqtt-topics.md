# MQTT topic contract (nodes → edge brain)

Broker: Mosquitto on the edge brain, `thoth-edge.local:1883` (TLS 8883 when
enabled). Auth: username = `node_id`, password = node token from
`POST /v1/edge/register`.

Topic: `thoth/<node_id>/<subject>` — envelope (JSON):

```json
{"v": 1, "ts": 1733150000.123, "node_id": "thoth-room1", "subject": "occupancy.v1", "data": {}}
```

| Subject | QoS | Retained | data |
|---|---|---|---|
| `state` | 1 | yes (LWT) | `"online"` / `"offline"` (plain string payload) |
| `occupancy.v1` | 1 | no | `{"present": bool, "count": int, "confidence": float, "sources": [str]}` |
| `radar.features.v1` | 0 | no | `{"snr": [float], "range_bins": [float]}` |
| `csi.frame.v1` | 0 | no | `{"rssi": int, "amp": [float], "mac": str}` |
| `radio.ble.v1` | 0 | no | `{"mac": str, "rssi": int, "name": str?}` |
| `audio.level.v1` | 0 | no | `{"dbfs": float}` |
| `imu.window.v1` | 0 | no | `{"source": "watch", "hz": int, "ax": [], "ay": [], "az": []}` |
| `actuator.status.v1` | 1 | yes | `{"id": str, "state": object}` |

Commands (edge → node): `thoth/<node_id>/cmd/<action>` with the same envelope
(subject `cmd/<action>`); node replies on
`thoth/<node_id>/cmd/<action>/ack` — an envelope with subject `cmd.ack.v1`
and data `{"action": str, "ok": bool, "status": "success"|"failure"|"error",
"detail": str?, "response": object?, "request_id": str?}`. Defined actions:
`actuate` — data `{"id": actuator_id, "op": operation, "params": object?,
"request_id": str?}` runs through the daemon actuator layer; `op: "noop"`
is the liveness probe (always success); unknown actions still get an
explicit `ok: false` ack.
