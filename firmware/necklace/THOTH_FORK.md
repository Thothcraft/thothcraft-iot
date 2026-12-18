# thoth-fork delta — CV1 necklace

Upstream: `BasedHardware/omi` `omi/firmware/omi` (nRF Connect SDK v2.9.0
workspace, see `omi/BUILD.md`). This fork is intentionally minimal: Thothcraft
needs the onboard IMU streaming to the phone for activity/posture detection;
everything else stays upstream.

## Changes vs upstream

| File | Change | Why |
|---|---|---|
| `omi/omi.conf` | `CONFIG_I2C=n` → `CONFIG_I2C=y` | The LSM6DSL sits on `i2c2` (deferred-init in `app.overlay`); upstream disables I2C entirely, which is why `CONFIG_OMI_ENABLE_ACCELEROMETER` had to stay `n`. |
| `omi/omi.conf` | `CONFIG_OMI_ENABLE_ACCELEROMETER=n` → `y` | Registers the accel BLE service (`32403790-…`, notify char `32403791-…`) carrying `struct sensors` (accel+gyro). |
| `omi/src/lib/core/accel.c` | `ACCEL_REFRESH_INTERVAL` 1000 → 50 ms; loop scheduled on subscription only | 20 Hz is the floor for gait/posture features on the phone/Room1 side; upstream's 1 Hz is a presence tickle only. The work item starts on CCC subscribe and parks when no peer is subscribed — the fork's 20 Hz stream never actually ran before, and now it doesn't pay for itself while nobody listens. |
| `omi/src/main.c` | Connected LED: blue → green when capturing | Blue stays for connected-but-muted; green now means capture is live (`capture_mute_should_capture()`). Upstream's "connected" blue told the user nothing — the app mutes by default and only unmutes while a recording is on. |

## Not changed (relied on as-is)

- **Double-tap recording** — `src/lib/core/button.c` already emits SINGLE_TAP /
  DOUBLE_TAP on the button service (`23BA7925-…`). Mapping double-tap →
  "start/stop a synchronized all-sensor recording" is an app-side decision;
  no firmware change needed.
- **Audio path, offline storage, AAD, button, haptic** — upstream behaviour.

## Build

Same as upstream: copy `omi.conf` → `prj.conf`, then the NCS v2.9.0 `west`
build in `omi/BUILD.md`. Battery impact of 20 Hz IMU notify is real but
bounded (BLE notify ~52 B/50 ms); revisit if field battery life regresses.
