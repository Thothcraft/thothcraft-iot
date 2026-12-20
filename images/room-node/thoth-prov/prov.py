#!/usr/bin/env python3
"""thoth BLE WiFi provisioning shim — runs before the full thoth install.

Implements the a0630100 commissioning GATT service the phone app writes
{ssid,psk} to (contract: thoth/docs/bluetooth-architecture.md), plus
LE advertising as thoth-setup-<id6>. On a successful nmcli join it writes
/etc/thoth-wifi-done and reports state=online over 0102.
"""
import asyncio
import json
import os
import subprocess
import sys
import threading
import time

SHIM_VERSION = "v9"

sys.path.insert(0, "/opt/thoth-prov")
from dbus_next.aio import MessageBus
from dbus_next import BusType, Variant
from dbus_next.service import ServiceInterface, PropertyAccess, dbus_property, method, signal

BLUEZ = "org.bluez"
ADAPTER = "/org/bluez/hci0"
SVC_UUID = "a0630100-01c4-4d1e-9b2f-0011778899aa"
CHAR_CONFIGURE = "a0630101-01c4-4d1e-9b2f-0011778899aa"
CHAR_STATUS = "a0630102-01c4-4d1e-9b2f-0011778899aa"
CHAR_SCAN = "a0630103-01c4-4d1e-9b2f-0011778899aa"
CHAR_DEVICE_ID = "a0630104-01c4-4d1e-9b2f-0011778899aa"
CHAR_NODE_INFO = "a0630105-01c4-4d1e-9b2f-0011778899aa"

state = {"state": "idle", "wifi": {"connected": False}, "last_error": "", "error": ""}
status_chars = []


def nmcli(*args):
    try:
        return subprocess.run(["nmcli", *args], capture_output=True, text=True, timeout=30)
    except Exception as e:
        class R: pass
        r = R(); r.returncode = 1; r.stdout = ""; r.stderr = str(e)
        return r


def device_id():
    try:
        return open("/etc/machine-id").read().strip()[:6]
    except Exception:
        return "000000"


def shared_token():
    """local_token when the node opts into LAN token share — lets the
    phone finish BLE onboarding without the Brain-session link swap."""
    import glob
    for cfg_path in glob.glob("/home/*/.thoth/config.json") + ["/root/.thoth/config.json"]:
        try:
            cfg = json.load(open(cfg_path))
        except Exception:
            continue
        if cfg.get("lan.token_share"):
            return str(cfg.get("local_token") or "")
    return ""


def ip_addr():
    r = nmcli("-t", "-f", "IP4.ADDRESS", "device", "show", "wlan0")
    for line in r.stdout.splitlines():
        if line.startswith("IP4.ADDRESS"):
            return line.split(":")[1].split("/")[0]
    return ""


def join_wifi(ssid, psk, hidden=False):
    if os.environ.get("PROV_DRYRUN"):
        print(f"join_wifi {ssid!r}: DRY-RUN success", flush=True)
        time.sleep(2)
        return True, ""
    # rfkill default_state=0 leaves the PHY soft-blocked on this image —
    # clear it directly (the shim runs root) before asking NM to join.
    subprocess.run(["rfkill", "unblock", "all"], capture_output=True)
    nmcli("radio", "wifi", "on")
    nmcli("dev", "wifi", "rescan")
    nmcli("con", "delete", "thoth-wifi")
    last_err = ""
    # nmcli dev wifi connect can't set key-mgmt; build the profile
    # explicitly. wpa-psk covers WPA2/mixed; sae covers WPA3-only.
    for key_mgmt in (["wpa-psk", "sae"] if psk else [None]):
        args = ["con", "add", "type", "wifi", "con-name", "thoth-wifi",
                "ssid", ssid]
        if hidden:
            args += ["wifi.hidden", "yes"]
        if psk:
            args += ["wifi-sec.key-mgmt", key_mgmt, "wifi-sec.psk", psk]
        nmcli(*args)
        r = nmcli("con", "up", "thoth-wifi")
        if r.returncode == 0:
            print(f"join_wifi {ssid!r}: ok ({key_mgmt})", flush=True)
            return True, ""
        last_err = (r.stderr or r.stdout).strip()
        print(f"join_wifi {ssid!r} {key_mgmt}: rc={r.returncode} {last_err[:200]}", flush=True)
        nmcli("con", "delete", "thoth-wifi")
    return False, last_err


class ThothChar(ServiceInterface):
    def __init__(self, iface_path, uuid, flags, read_fn=None, write_fn=None):
        super().__init__("org.bluez.GattCharacteristic1")
        self.path = iface_path
        self.uuid = uuid
        self.flags = flags
        self.read_fn = read_fn
        self.write_fn = write_fn
        self.notifying = False
        self._last_value = None

    @dbus_property(access=PropertyAccess.READ)
    def UUID(self) -> "s":
        return self.uuid

    @dbus_property(access=PropertyAccess.READ)
    def Service(self) -> "o":
        return "/org/bluez/thoth/service0"

    @dbus_property(access=PropertyAccess.READ)
    def Flags(self) -> "as":
        return self.flags

    @method()
    def ReadValue(self, options: "a{sv}") -> "ay":
        print(f"ReadValue {self.uuid}", flush=True)
        if not self.read_fn:
            return b""
        # Long values are fetched with Read Blob requests carrying an
        # 'offset' option. Continuations must come from the SAME snapshot
        # — re-running read_fn (e.g. a fresh nmcli scan) would splice a
        # different payload in mid-stream and corrupt the client's JSON.
        try:
            off = int(options.get("offset", 0).value)
        except (AttributeError, TypeError, ValueError):
            off = 0
        if off > 0 and self._last_value is not None:
            return self._last_value[off:]
        data = bytes(self.read_fn())
        self._last_value = data
        return data[off:]

    @method()
    def WriteValue(self, value: "ay", options: "a{sv}"):
        try:
            print(f"WriteValue {self.uuid} {len(value)}B", flush=True)
            if self.write_fn:
                self.write_fn(bytes(value))
        except Exception:
            import traceback
            traceback.print_exc()
            raise

    @method()
    def StartNotify(self):
        self.notifying = True
        if self.uuid == CHAR_STATUS:
            status_chars.append(self)

    @method()
    def StopNotify(self):
        self.notifying = False
        if self in status_chars:
            status_chars.remove(self)

    @signal()
    def PropertiesChanged(self, iface, changed, invalidated) -> "sa{sv}as":
        return [iface, changed, invalidated]

    def notify_state(self):
        if self.notifying:
            self.PropertiesChanged(
                "org.bluez.GattCharacteristic1",
                {"Value": Variant("ay", json.dumps(state).encode())}, [])


def push_state(new_state):
    state["state"] = new_state
    for c in status_chars:
        c.notify_state()


def _join_and_report(ssid, psk, hidden):
    push_state("provisioning")
    ok, err = join_wifi(ssid, psk, hidden)
    if ok:
        state["wifi"] = {"connected": True, "ssid": ssid, "ip": ip_addr()}
        state["error"] = state["last_error"] = ""
        push_state("online")
        try:
            open("/etc/thoth-wifi-done", "w").write(ssid)
        except OSError:
            pass
    else:
        state["wifi"] = {"connected": False}
        state["error"] = state["last_error"] = (err or "join failed")[:200]
        push_state("failed")


def on_configure(data):
    try:
        cred = json.loads(data.decode(errors="replace"))
        if cred.get("forget"):
            print("on_configure: forget wifi", flush=True)
            nmcli("con", "delete", "thoth-wifi")
            try:
                os.remove("/etc/thoth-wifi-done")
            except OSError:
                pass
            state["wifi"] = {"connected": False}
            state["error"] = state["last_error"] = ""
            push_state("idle")
            return
        ssid = cred.get("ssid", "")
        print(f"on_configure: ssid={ssid!r} hidden={bool(cred.get('hidden'))}", flush=True)
        if not ssid:
            return
        threading.Thread(
            target=_join_and_report,
            args=(ssid, cred.get("psk") or "", bool(cred.get("hidden"))),
            daemon=True,
        ).start()
    except Exception as e:
        state["wifi"] = {"connected": False}
        state["error"] = state["last_error"] = str(e)[:200]
        push_state("failed")


def _wifi_list():
    r = nmcli("-t", "-f", "SSID,SIGNAL,SECURITY", "dev", "wifi", "list")
    nets = []
    for line in r.stdout.splitlines():
        f = line.split(":")
        if f and f[0]:
            nets.append({"ssid": f[0], "signal": int(f[1] or 0) if len(f) > 1 else 0,
                         "security": f[2] if len(f) > 2 else ""})
    return nets


_scan_cache = []


def scan_networks():
    nmcli("radio", "wifi", "on")
    nmcli("dev", "wifi", "rescan")
    nets = _wifi_list()
    if not nets:
        time.sleep(2)
        nmcli("dev", "wifi", "rescan")
        nets = _wifi_list()
    return nets[:24]


async def _scan_refresher():
    # nmcli calls are blocking subprocesses — during a join they can stall
    # for tens of seconds and would freeze the whole asyncio loop (and thus
    # every GATT read/notify). Run them off-loop and serve reads from cache.
    global _scan_cache
    loop = asyncio.get_running_loop()
    while True:
        try:
            _scan_cache = await loop.run_in_executor(None, scan_networks)
            ip = await loop.run_in_executor(None, ip_addr)
            if state.get("wifi", {}).get("connected"):
                state["wifi"]["ip"] = ip
        except Exception:
            pass
        await asyncio.sleep(10)


def read_json(obj):
    return json.dumps(obj).encode()


class GattService(ServiceInterface):
    def __init__(self, path):
        super().__init__("org.bluez.GattService1")
        self.path = path

    @dbus_property(access=PropertyAccess.READ)
    def UUID(self) -> "s":
        return SVC_UUID

    @dbus_property(access=PropertyAccess.READ)
    def Primary(self) -> "b":
        return True

    @dbus_property(access=PropertyAccess.READ)
    def Includes(self) -> "ao":
        return []


class Advertisement(ServiceInterface):
    def __init__(self, name):
        super().__init__("org.bluez.LEAdvertisement1")
        self.local_name = name

    @dbus_property(access=PropertyAccess.READ)
    def Type(self) -> "s":
        return "peripheral"

    @dbus_property(access=PropertyAccess.READ)
    def LocalName(self) -> "s":
        return self.local_name

    @dbus_property(access=PropertyAccess.READ)
    def ServiceUUIDs(self) -> "as":
        return [SVC_UUID]

    @dbus_property(access=PropertyAccess.READ)
    def Includes(self) -> "as":
        return ["tx-power"]

    @dbus_property(access=PropertyAccess.READWRITE)
    def TxPower(self) -> "n":
        return 0

    @TxPower.setter
    def TxPower(self, _value):
        pass

    @dbus_property(access=PropertyAccess.READ)
    def ManufacturerData(self) -> "a{qv}":
        return {}

    @method()
    def Release(self):
        pass


async def main():
    bus = await MessageBus(bus_type=BusType.SYSTEM).connect()

    chars = [
        ThothChar("/org/bluez/thoth/service0/char0", CHAR_CONFIGURE, ["write"],
                  write_fn=on_configure),
        ThothChar("/org/bluez/thoth/service0/char1", CHAR_STATUS, ["read", "notify"],
                  read_fn=lambda: read_json(state)),
        ThothChar("/org/bluez/thoth/service0/char2", CHAR_SCAN, ["read"],
                  read_fn=lambda: read_json(_scan_cache)),
        ThothChar("/org/bluez/thoth/service0/char3", CHAR_DEVICE_ID, ["read"],
                  read_fn=lambda: device_id().encode()),
        ThothChar("/org/bluez/thoth/service0/char4", CHAR_NODE_INFO, ["read"],
                  read_fn=lambda: read_json({"device_id": device_id(), "ip": state.get("wifi", {}).get("ip") or "", "port": 5000, "token": shared_token()})),
    ]
    svc = GattService("/org/bluez/thoth/service0")
    bus.export("/org/bluez/thoth/service0", svc)
    for c in chars:
        bus.export(c.path, c)

    intro = await bus.introspect(BLUEZ, ADAPTER)
    proxy = bus.get_proxy_object(BLUEZ, ADAPTER, intro)
    gatt_mgr = proxy.get_interface("org.bluez.GattManager1")
    adv_mgr = proxy.get_interface("org.bluez.LEAdvertisingManager1")

    adv = Advertisement(f"thothcraft-room1-{device_id()}")
    bus.export("/org/bluez/thoth/advertisement0", adv)

    await gatt_mgr.call_register_application("/org/bluez/thoth", {})
    await adv_mgr.call_register_advertisement("/org/bluez/thoth/advertisement0", {})
    print(f"shim {SHIM_VERSION} advertising thothcraft-room1-{device_id()}", flush=True)

    asyncio.create_task(_scan_refresher())
    await asyncio.Future()


if __name__ == "__main__":
    asyncio.run(main())
