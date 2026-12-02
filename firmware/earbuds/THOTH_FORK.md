# thothBuds — Thothcraft fork of OpenPineBuds

Upstream: `EriksPineBuds/OpenPineBuds` (BES2300YP, PineBuds Pro).
This fork adds the `thoth.wear/v1` BLE service, gateway gesture actions, and
hardened permissions for the existing OpenPineBuds config service. Upstream
attribution (BES shared-source SDK license) is preserved.

Service spec (wire contract, UUIDs, payload layouts):
`thothcraft/architecture/wearables-integration.md` §3.
Node-side codec: `thoth/thoth/bluetooth/pinebuds.py`.
Phone-side codec: `thothApp/lib/features/earbuds/domain/earbuds_gatt.dart`.

## New files

| Path | Role |
| --- | --- |
| `services/ble_profiles/thoth_wear/thoth_wear_common.h` | Wire layout shared with gateways (INFO/STATUS/EVENT/CONTROL payloads, flags, opcodes). |
| `services/ble_profiles/thoth_wear/thoth_wearps/api/thoth_wearps_task.h` | Profile↔app message ids (`SEND_STATUS_CMD`, `SEND_EVENT_CMD`, `CONTROL_IND`, `NTF_CFG_IND`). |
| `services/ble_profiles/thoth_wear/thoth_wearps/src/thoth_wearps.h` | Env + attribute indices. |
| `services/ble_profiles/thoth_wear/thoth_wearps/src/thoth_wearps.c` | GATT database: UUIDs `a06302xx-…-0011778899aa`, all value attributes require an encrypted link (`UNAUTH` — the ceiling for Just Works). |
| `services/ble_profiles/thoth_wear/thoth_wearps/src/thoth_wearps_task.c` | ATT read/write/CCC handling, notifications, `CONTROL` frame dispatch to the app layer. |
| `services/ble_app/app_thoth_wear/app_thoth_wear_server.{h,c}` | Service lifecycle, status sampling (battery/TWS/ANC/A2DP/SCO/session), gesture→EVENT routing, control opcodes (session state, event mask, epoch ref). |
| `THOTH_FORK.md` | This file. |
| `.gitattributes` | `*.sh eol=lf` — Linux toolchain rejects CRLF shebangs. |

## Modified files

| Path | Change |
| --- | --- |
| `services/ble_stack/ble_ip/rwip_task.h` | `TASK_ID_THOTH_WEARPS = 80`. |
| `services/ble_stack/ble_ip/rwprf_config.h` | `CFG_PRF_THOTH_WEAR` / `CFG_APP_THOTH_WEAR`, `BLE_THOTH_WEAR_SERVER`, added to `BLE_CLIENT_PRF` aggregate (mirrors the OPB services). |
| `services/ble_stack/ble_ip/rwapp_config.h` | `CFG_APP_THOTH_WEAR`/`CFG_PRF_THOTH_WEAR` defines + `BLE_APP_THOTH_WEAR` flag. |
| `services/ble_profiles/prf/prf.c` | `thoth_wearps_prf_itf_get` extern + dispatch case. |
| `services/ble_app/app_main/app.c` | Include, `APPM_SVC_THOTH_WEAR` enum, `app_thoth_wear_add_server` in the svc list, `app_thoth_wear_server_init()`. |
| `services/ble_app/app_main/app_task.c` | `TASK_ID_THOTH_WEARPS` → `app_thoth_wear_table_handler` dispatch. |
| `services/ble_app/Makefile` | `app_thoth_wear/*.c` sources + include paths (`thoth_wear` profile, `app_thoth_wear`, `apps/anc/inc`). |
| `services/ble_profiles/Makefile` | `thoth_wear/thoth_wearps/src/*.c` + include paths. |
| `apps/Makefile` | `-I thoth_wear` + `-I app_thoth_wear` for app-side sources. |
| `apps/main/key_handler.cpp` | `execute_button_action_for(action, gesture, is_left)` — gestures mapped to `OPB_ACTION_THOTH_*` emit `thoth.wear` EVENT notifications (or forward over TWS) instead of acting locally; stock actions may still be mirrored to the gateway when it asks for all gestures (CONTROL op `0x02`). |
| `apps/main/apps.cpp` | 5 s `Auto_Shutdowm_Timerfun` tick calls `app_thoth_wear_status_poll()` (notifies only on change; session/ANC changes push from their own hooks). |
| `services/app_ibrt/inc/app_ibrt_customif_cmd.h` | `APP_IBRT_CUSTOM_CMD_THOTH_EVENT` (prefix `0x06`). |
| `services/app_ibrt/src/app_ibrt_customif_cmd.cpp` | TWS gesture forward: non-master bud → `tws_ctrl_send_cmd`; master re-emits the EVENT on its gateway link (`app_thoth_wear_emit_forwarded_event`). |
| `services/ble_profiles/opb_config/opb_config_common.h` | `OPB_ACTION_THOTH_VOICE_TOGGLE` … `OPB_ACTION_THOTH_AUTOMATION_3` (0x0010–0x0015) + `OPB_ACTION_IS_THOTH`. |
| `services/ble_profiles/opb_config/opb_configps/src/opb_configps.c` | Config/name characteristics now require an encrypted link (`UNAUTH`) instead of open `ENABLE`. |
| `services/ble_app/app_opb_config/app_opb_config_server.c` | Service security `PERM(SVC_AUTH, UNAUTH)` (was `DISABLE`). |
| `config/open_source/target.mk` | `BLE_SECURITY_ENABLED ?= 1` → compiles `app_sec`/SMP so `UNAUTH` access performs Just Works bonding. |

## Behavior notes

- **Security ceiling.** A bud has no IO capability → pairing is always
  Just Works (`GAP_IO_CAP_NO_INPUT_NO_OUTPUT`), which yields *unauthenticated*
  encryption. `UNAUTH` permissions are therefore the strongest enforceable
  right; MITM-protected pairing is physically impossible on this hardware.
- **One gateway link.** In TWS mode only the bud holding the mobile link
  owns the GATT connection the gateway sees; peer-bud gestures are forwarded
  over the TWS control channel (`APP_IBRT_CUSTOM_CMD_THOTH_EVENT`,
  fire-and-forget — a dropped tap is less harmful than a duplicated one).
- **Role switch.** On TWS role swap the new master still serves the same
  GATT table; the gateway simply stays subscribed. `peer_battery` follows
  `p_ibrt_ctrl->peer_battery_volt`.
- **STATUS cadence.** Sampled on the 5 s app timer and pushed only when the
  snapshot (minus seq/tick) changes — well under the documented ≤1 Hz budget.
  Session-state writes from the gateway call the poll immediately.
- **Gesture mapping** remains user-configurable via the existing OPB config
  service; `0x0010+` actions are what make a gesture "a Thoth action".
- **Audio path untouched** — no changes to A2DP/HFP/decode/ANC DSP code.
- **VAD/wake-word:** not included; the mics feed the DSP/HFP path and there
  is no DSP-accessible tap in this codebase without vendor libs. Voice
  sessions are gateway-initiated (`CONTROL` op `0x01`) and audio flows over
  the normal HFP SCO link to the gateway.

## Build

Verified (Windows + Docker Desktop, image per `docker-compose.yml`):

```powershell
docker run --rm -v "${PWD}:/usr/src" -w /usr/src ghcr.io/pine64/openpinebuds:latest-sdk -c 'make -j8 T=open_source'
```

Produces `out/open_source/open_source.bin` (flash via `bestool write-image`,
see `BUILD.md`). Notes:

- The image entrypoint is already `/bin/bash` — pass `-c '...'` as the command.
- `.gitattributes` pins `*.sh eol=lf`; a CRLF checkout breaks `convert.sh`
  (`/usr/bin/env: 'sh\r'`). Re-checkout or strip CRs if `core.autocrlf` wins.
- `app_ibrt_if.h` is not C-safe (literal `extern "C"`, bare enum params).
  `app_thoth_wear_server.c` declares `app_ibrt_if_get_ibrt_role` locally
  instead of including it.
- Build warnings seen in `opb_configps_task.c` (unused `conidx`) and
  `besmain.cpp` (snprintf truncation) are pre-existing upstream noise.
