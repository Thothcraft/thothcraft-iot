"""Edge bus — envelope shape, LWT-before-connect, queue bounds,
disabled-without-config (mocked paho client; no broker needed)."""
import json
import time
from pathlib import Path

import pytest

from thoth import edge_bus
from thoth.edge_bus import EdgeBus, envelope, load_config


CFG = {"node_id": "thoth-room1", "token": "tok",
       "mqtt_host": "edge.local", "mqtt_port": 1883,
       "mqtt_username": "thoth-room1", "mqtt_password": "tok",
       "http_url": "http://edge.local:8080"}


class FakeClient:
    """Records paho-style calls; no network."""

    def __init__(self):
        self.calls = []
        self.published = []
        self.subscribed = []

    def __getattr__(self, name):
        def rec(*a, **k):
            self.calls.append((name, a, k))
            return None
        return rec

    def publish(self, topic, payload=None, qos=0, retain=False):
        self.published.append((topic, payload, qos, retain))
        self.calls.append(("publish", (topic, payload), {"qos": qos,
                                                         "retain": retain}))

    def subscribe(self, topic, qos=0):
        self.subscribed.append((topic, qos))

    def will_set(self, topic, payload=None, qos=0, retain=False):
        self.calls.append(("will_set", (topic, payload),
                           {"qos": qos, "retain": retain}))

    def connect(self, host, port, keepalive=60):
        self.calls.append(("connect", (host, port, keepalive), {}))


def _bus(client=None, **kw):
    return EdgeBus(dict(CFG), client=client or FakeClient(), **kw)


def test_envelope_shape():
    env = envelope("thoth-room1", "occupancy.v1",
                   {"present": True, "count": 1, "confidence": 0.9,
                    "sources": ["radar"]}, ts=1733150000.123)
    assert env == {"v": 1, "ts": 1733150000.123, "node_id": "thoth-room1",
                   "subject": "occupancy.v1",
                   "data": {"present": True, "count": 1, "confidence": 0.9,
                            "sources": ["radar"]}}


def test_lwt_set_before_connect():
    client = FakeClient()
    bus = _bus(client)
    bus.start()
    names = [c[0] for c in client.calls]
    assert names.index("will_set") < names.index("connect")
    # LWT contract: retained "offline" on thoth/<node>/state
    will = next(c for c in client.calls if c[0] == "will_set")
    assert will[1][0] == "thoth/thoth-room1/state"
    assert will[1][1] == "offline"
    assert will[2] == {"qos": 1, "retain": True}
    bus.stop()


def test_publish_enqueues_envelope_under_subject_topic():
    client = FakeClient()
    bus = _bus(client)
    bus._started = True          # skip pump for a deterministic queue
    assert bus.publish("occupancy.v1", {"present": True, "count": 1,
                                        "confidence": 0.5, "sources": []})
    topic, payload, qos, retain = bus._queue.popleft()
    assert topic == "thoth/thoth-room1/occupancy.v1"
    env = json.loads(payload)
    assert env["v"] == 1 and env["node_id"] == "thoth-room1"
    assert env["subject"] == "occupancy.v1"
    assert env["data"]["present"] is True


def test_queue_drops_oldest_at_bound():
    bus = _bus(queue_max=3)
    bus._started = True
    for i in range(5):
        bus.publish("occupancy.v1", {"present": i % 2, "count": i,
                                     "confidence": 0.5, "sources": []},
                    rate_limit_s=0)
    assert bus.dropped == 2
    payloads = [json.loads(item[1])["data"]["count"] for item in bus._queue]
    assert payloads == [2, 3, 4]      # oldest two dropped


def test_rate_limit_suppresses_hot_subjects():
    bus = _bus()
    bus._started = True
    assert bus.publish("csi.frame.v1", {"rssi": -50, "amp": [], "mac": "m"})
    # second frame inside the 0.1 s window is suppressed
    assert not bus.publish("csi.frame.v1",
                           {"rssi": -49, "amp": [], "mac": "m"})
    assert bus.publish("csi.frame.v1", {"rssi": -48, "amp": [], "mac": "m"},
                       rate_limit_s=0)


def test_disabled_without_config(tmp_path):
    assert load_config(tmp_path / "missing.json") is None
    assert edge_bus.from_config(tmp_path / "missing.json") is None


def test_load_config_valid(tmp_path):
    p = tmp_path / "edge.json"
    p.write_text(json.dumps({
        "node_id": "thoth-room1", "token": "tok",
        "mqtt": {"host": "10.0.0.5", "port": 1883,
                 "username": "thoth-room1", "password": "tok"}}))
    cfg = load_config(p)
    assert cfg["node_id"] == "thoth-room1"
    assert cfg["mqtt_host"] == "10.0.0.5"
    assert cfg["mqtt_username"] == "thoth-room1"


def test_on_connect_publishes_online_and_subscribes():
    client = FakeClient()
    bus = _bus(client)
    bus.start()
    bus._on_connect(client, None, None, 0)
    assert ("thoth/thoth-room1/state", "online", 1, True) in client.published
    assert ("thoth/thoth-room1/cmd/#", 1) in client.subscribed
    bus.stop()
