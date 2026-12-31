import json
import urllib.error
import urllib.request

import pytest

from thoth import appliances
from thoth.local_api.server import LocalAPIServer


def test_authenticated_inventory_and_control(monkeypatch, tmp_path):
    pytest.importorskip("whispy_sensor_zigbee.coordinator")
    address = "0011223344556677:1"
    calls = []

    class FakeRadio:
        def request(self, action="list", target=None, value=None):
            calls.append((action, target, value))
            if action == "list":
                return {"ok": True, "devices": [address], "joining": 0}
            return {"ok": True, "id": target, "power": value}

    monkeypatch.setattr(appliances, "_radio", FakeRadio())
    monkeypatch.setenv("THOTH_STATE_DIR", str(tmp_path))
    monkeypatch.setenv("THOTH_ZIGBEE_PORT", "/dev/test")
    server = LocalAPIServer(object(), port=0, token="secret").start()
    url = "http://127.0.0.1:%d/api/v1/appliances" % server._httpd.server_address[1]

    def call(body=None, token="secret"):
        req = urllib.request.Request(url, data=json.dumps(body).encode() if body else None,
                                     headers={"Authorization": "Bearer " + token, "Content-Type": "application/json"})
        with urllib.request.urlopen(req, timeout=3) as response:
            return json.load(response)

    try:
        for payload in (None, {"action": "open"}):
            with pytest.raises(urllib.error.HTTPError) as err:
                call(payload, token="bad")
            assert err.value.code in (401, 403)
        assert not calls
        assert call()["devices"][0]["id"] == address
        call({"action": "rename", "id": address, "name": "Desk light"})
        assert call()["devices"][0]["name"] == "Desk light"
        assert call({"action": "power", "id": address, "value": False})["power"] is False
        assert calls[-1] == ("power", address, False)
        call({"action": "remove", "id": address})
        assert json.loads((tmp_path / "appliances.json").read_text()) == {}
    finally:
        server.stop()


def test_no_coordinator(monkeypatch):
    monkeypatch.delenv("THOTH_ZIGBEE_PORT", raising=False)
    assert appliances.dispatch({"action": "open"})[0] == 503


def test_provisioning_skips_coordinator(monkeypatch, tmp_path):
    import glob
    from thoth.provisioning.manager import esp32_serial_ports
    link = tmp_path / "coordinator"
    link.symlink_to("/dev/ttyACM0")
    monkeypatch.setenv("THOTH_ZIGBEE_PORT", str(link))
    monkeypatch.setattr(glob, "glob", lambda pattern: ["/dev/ttyACM0", "/dev/ttyACM1"] if "ACM" in pattern else [])
    assert esp32_serial_ports() == ["/dev/ttyACM1"]
