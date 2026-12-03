#!/usr/bin/env python3
"""thoth BLE WiFi provisioning shim — runs before the full thoth install.

Implements the a0630100 commissioning GATT service the phone app writes
{ssid,psk} to (contract: thoth/docs/bluetooth-architecture.md), plus
LE advertising as thoth-setup-<id6>. On a successful nmcli join it writes
/etc/thoth-wifi-done and reports state=online over 0102.
"""
import asyncio
import json
import subprocess
import sys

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

state = {"state": "idle"}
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


def ip_addr():
    r = nmcli("-t", "-f", "IP4.ADDRESS", "device", "show", "wlan0")
    for line in r.stdout.splitlines():
        if line.startswith("IP4.ADDRESS"):
            return line.split(":")[1].split("/")[0]
    return ""


def join_wifi(ssid, psk, hidden=False):
    args = ["dev", "wifi", "connect", ssid]
    if psk:
        args += ["password", psk]
    if hidden:
        args += ["hidden", "yes"]
    r = nmcli(*args)
    return r.returncode == 0, (r.stderr or r.stdout).strip()


class ThothChar(ServiceInterface):
    def __init__(self, iface_path, uuid, flags, read_fn=None, write_fn=None):
        super().__init__("org.bluez.GattCharacteristic1")
        self.path = iface_path
        self.uuid = uuid
        self.flags = flags
        self.read_fn = read_fn
        self.write_fn = write_fn
        self.notifying = False

    @method()
    def ReadValue(self, options: "a{sv}") -> "ay":
        if self.read_fn:
            return self.read_fn()
        return []

    @method()
    def WriteValue(self, value: "ay", options: "a{sv}"):
        if self.write_fn:
            self.write_fn(bytes(value))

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


def on_configure(data):
    try:
        cred = json.loads(data.decode(errors="replace"))
        ssid = cred.get("ssid", "")
        if not ssid:
            return
        push_state("provisioning")
        ok, err = join_wifi(ssid, cred.get("psk") or "", bool(cred.get("hidden")))
        if ok:
            open("/etc/thoth-wifi-done", "w").write(ssid)
            push_state("online")
        else:
            push_state("failed")
            state["error"] = err[:200]
    except Exception as e:
        push_state("failed")
        state["error"] = str(e)[:200]


def scan_networks():
    nmcli("dev", "wifi", "rescan")
    r = nmcli("-t", "-f", "SSID,SIGNAL,SECURITY", "dev", "wifi", "list")
    nets = []
    for line in r.stdout.splitlines():
        f = line.split(":")
        if f and f[0]:
            nets.append({"ssid": f[0], "signal": int(f[1] or 0) if len(f) > 1 else 0,
                         "security": f[2] if len(f) > 2 else ""})
    return nets[:24]


def read_json(obj):
    return list(json.dumps(obj).encode())


class GattService(ServiceInterface):
    def __init__(self, path):
        super().__init__("org.bluez.GattService1")
        self.path = path


class ObjectManager(ServiceInterface):
    def __init__(self, objects):
        super().__init__("org.freedesktop.DBus.ObjectManager")
        self.objects = objects

    @method()
    def GetManagedObjects(self) -> "a{oa{sa{sv}}}":
        out = {}
        svc_props = {
            "UUID": Variant("s", SVC_UUID),
            "Primary": Variant("b", True),
        }
        out["/org/bluez/thoth/service0"] = {"org.bluez.GattService1": svc_props}
        for i, c in enumerate(self.objects):
            props = {
                "UUID": Variant("s", c.uuid),
                "Service": Variant("o", "/org/bluez/thoth/service0"),
                "Flags": Variant("as", c.flags),
            }
            out[c.path] = {"org.bluez.GattCharacteristic1": props}
        return out


class Advertisement(ServiceInterface):
    def __init__(self, name):
        super().__init__("org.bluez.LEAdvertisement1")
        self.name = name

    @dbus_property(access=PropertyAccess.READ)
    def Type(self) -> "s":
        return "peripheral"

    @dbus_property(access=PropertyAccess.READ)
    def LocalName(self) -> "s":
        return self.name

    @dbus_property(access=PropertyAccess.READ)
    def ServiceUUIDs(self) -> "as":
        return [SVC_UUID]

    @dbus_property(access=PropertyAccess.READ)
    def Includes(self) -> "as":
        return ["tx-power"]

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
                  read_fn=lambda: read_json(scan_networks())),
        ThothChar("/org/bluez/thoth/service0/char3", CHAR_DEVICE_ID, ["read"],
                  read_fn=lambda: list(device_id().encode())),
        ThothChar("/org/bluez/thoth/service0/char4", CHAR_NODE_INFO, ["read"],
                  read_fn=lambda: read_json({"device_id": device_id(), "ip": ip_addr(), "port": 5000})),
    ]
    om = ObjectManager(chars)
    svc = GattService("/org/bluez/thoth/service0")
    bus.export("/org/bluez/thoth", om)
    bus.export("/org/bluez/thoth/service0", svc)
    for c in chars:
        bus.export(c.path, c)

    intro = await bus.introspect(BLUEZ, ADAPTER)
    proxy = bus.get_proxy_object(BLUEZ, ADAPTER, intro)
    gatt_mgr = proxy.get_interface("org.bluez.GattManager1")
    adv_mgr = proxy.get_interface("org.bluez.LEAdvertisingManager1")

    adv = Advertisement(f"thoth-setup-{device_id()}")
    bus.export("/org/bluez/thoth/advertisement0", adv)

    await gatt_mgr.call_register_application("/org/bluez/thoth", {})
    await adv_mgr.call_register_advertisement("/org/bluez/thoth/advertisement0", {})
    print(f"advertising thoth-setup-{device_id()}", flush=True)

    await asyncio.Future()


if __name__ == "__main__":
    asyncio.run(main())
