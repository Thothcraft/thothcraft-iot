"""MQTT contract — every subject the node publishes validates against
contracts/schemas/mqtt-envelope.schema.json + the per-subject data keys
of docs/mqtt-topics.md.

Dependency-free structural validation (mirrors the schema and the
brain-side ingest check); the vendored whispy fixtures are validated
through the same path so both ends assert one contract.
"""
import json
import re
import time
from pathlib import Path

import pytest

from thoth.edge_bus import envelope
from thoth.daemon.service import ThothDaemon
from thoth.settings import ConfigStore

REPO_ROOT = Path(__file__).resolve().parents[3]
SCHEMA_PATH = REPO_ROOT / "contracts" / "schemas" / "mqtt-envelope.schema.json"
FIXTURE_DIR = REPO_ROOT / "contracts" / "fixtures" / "mqtt"

SUBJECT_RE = re.compile(r"^[a-z0-9_.]+\.v[0-9]+$")
NODE_RE = re.compile(r"^[a-zA-Z0-9_-]+$")

# docs/mqtt-topics.md per-subject required data keys
SUBJECT_KEYS = {
    "occupancy.v1": {"present", "count", "confidence", "sources"},
    "radar.features.v1": {"snr", "range_bins"},
    "csi.frame.v1": {"rssi", "amp", "mac"},
    "radio.ble.v1": {"mac", "rssi"},
    "audio.level.v1": {"dbfs"},
    "imu.window.v1": {"source", "hz", "ax", "ay", "az"},
    "actuator.status.v1": {"id", "state"},
    "cmd.ack.v1": {"action", "ok", "status"},
}


def valid_envelope(env):
    return (isinstance(env, dict)
            and env.get("v") == 1
            and isinstance(env.get("ts"), (int, float))
            and isinstance(env.get("node_id"), str)
            and bool(NODE_RE.match(env["node_id"]))
            and isinstance(env.get("subject"), str)
            and bool(SUBJECT_RE.match(env["subject"]))
            and isinstance(env.get("data"), dict))


def test_schema_is_vendored_and_matches_check():
    schema = json.loads(SCHEMA_PATH.read_text())
    assert schema["required"] == ["v", "ts", "node_id", "subject", "data"]
    assert schema["$id"] == "thothcraft/contracts/mqtt-envelope/v1"


def test_emitted_envelopes_validate():
    for subject in SUBJECT_KEYS:
        env = envelope("thoth-room1", subject,
                       {k: None for k in SUBJECT_KEYS[subject]})
        assert valid_envelope(env), subject


def test_vendored_fixtures_validate():
    fixtures = sorted(FIXTURE_DIR.glob("*.json"))
    assert fixtures, "whispy mqtt fixtures must be vendored"
    for fx in fixtures:
        env = json.loads(fx.read_text())
        assert valid_envelope(env), fx.name
        missing = SUBJECT_KEYS.get(env["subject"], set()) - set(env["data"])
        assert not missing, f"{fx.name} missing keys {missing}"


# -- daemon emitter mappings -------------------------------------------------

class FakeBus:
    def __init__(self):
        self.published = []

    def publish(self, subject, data, **kw):
        self.published.append((subject, data))
        return True


@pytest.fixture
def daemon(tmp_path, monkeypatch):
    pytest.importorskip("whispy")
    monkeypatch.setenv("THOTH_HOME", str(tmp_path))
    d = ThothDaemon(config=ConfigStore(), window_seconds=0.5, tick_hz=4.0)
    d._edge_bus = FakeBus()
    return d


def test_presence_observation_maps_to_occupancy(daemon):
    daemon._edge_publish_observation({
        "schema": "zone.presence.v1",
        "value": {"task": "presence", "model": "presence-snr@1",
                  "label": "occupied", "confidence": 0.87,
                  "scores": {}, "meta": {}, "ts": 1.0}})
    subject, data = daemon._edge_bus.published[-1]
    assert subject == "occupancy.v1"
    assert data["present"] is True and data["count"] == 1
    assert data["confidence"] == 0.87
    assert data["sources"] == ["radar"]     # evidence kinds, not model ids
    assert not (SUBJECT_KEYS["occupancy.v1"] - set(data))


def test_ble_observation_maps_to_radio_ble(daemon):
    daemon._edge_publish_observation({
        "schema": "radio.ble.v1",
        "value": {"mac": "aa:bb:cc:dd:ee:ff", "rssi_dbm": -61,
                  "name": "watch"}})
    subject, data = daemon._edge_bus.published[-1]
    assert subject == "radio.ble.v1"
    assert data == {"mac": "aa:bb:cc:dd:ee:ff", "rssi": -61,
                    "name": "watch"}


def test_imu_observation_maps_to_imu_window(daemon):
    daemon._edge_publish_observation({
        "schema": "imu.window.v1",
        "value": {"rate_hz": 50.0, "samples": 64,
                  "axes": {"x": [0.1], "y": [0.2], "z": [9.8]}}})
    subject, data = daemon._edge_bus.published[-1]
    assert subject == "imu.window.v1"
    assert data["source"] == "watch" and data["hz"] == 50.0
    assert data["ax"] == [0.1] and data["az"] == [9.8]


def test_window_radar_and_audio_subjects(daemon):
    from whispy.contracts import SensorSample, SensorWindow
    samples = {
        "radar-1": [SensorSample(device_id="d", sensor_id="radar-1",
                                 sensor_type="radar", timestamp=time.time(),
                                 sequence=1, payload_type="radar_frame",
                                 payload={"snr": [1.0, 2.0],
                                          "range_bins": [0.5, 1.0]})],
        "mic-1": [SensorSample(device_id="d", sensor_id="mic-1",
                               sensor_type="microphone",
                               timestamp=time.time(), sequence=1,
                               payload_type="audio",
                               payload={"level_dbfs": -32.5})],
    }
    window = SensorWindow(start_timestamp=1.0, end_timestamp=2.0,
                          samples=samples)
    daemon._edge_publish_window(window)
    subjects = {s for s, _ in daemon._edge_bus.published}
    assert "radar.features.v1" in subjects
    assert "audio.level.v1" in subjects
    by_subject = dict(daemon._edge_bus.published)
    assert by_subject["audio.level.v1"]["dbfs"] == -32.5


def test_disabled_bus_publishes_nothing(daemon):
    daemon._edge_bus = None
    daemon._edge_publish_observation({
        "schema": "zone.presence.v1", "value": {"label": "occupied"}})
    daemon._edge_publish_window(None)
