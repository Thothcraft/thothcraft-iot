"""Regression tests for bogus measurements and lost spool/stream metadata."""
import tempfile
import time
import unittest
from pathlib import Path

from thoth.bluetooth.pinetime import ImuWindowBuffer, PinetimeLink
from thoth.estimators import EstimatorHub, _State
from thoth.observations import Observation, ObservationSpool
from thoth.task_models import TaskModelHub, imu_features


class SensorIntegrityTests(unittest.TestCase):
    def test_zero_invalid_real_gravity_valid(self):
        axes = {k: [0.0] * 16 for k in "xyz"}
        value = {"axes": axes, "samples": 16, "rate_hz": 10}
        self.assertIsNone(imu_features(value))
        axes["z"] = [1.0] * 16
        self.assertIsNotNone(imu_features(value))
        axes["x"][0] = float("nan")
        self.assertIsNone(imu_features(value))

    def test_decimation_retains_endpoint_and_consistent_count(self):
        buf = ImuWindowBuffer()
        for i in range(40):
            buf.add(i, i, 1, 100 + i / 10)
        value = buf.flush()
        self.assertEqual(value["samples"], 32)
        self.assertEqual(value["raw_samples"], 40)
        self.assertEqual(value["axes"]["x"][0], 0)
        self.assertEqual(value["axes"]["x"][-1], 39)
        self.assertEqual(len(value["axes"]["x"]), value["samples"])
        self.assertAlmostEqual(value["rate_hz"], 31 / 3.9, places=1)

    def test_watch_reconnect_clears_stamped_state_and_buffer(self):
        class Ble:
            def central_write(self, *args):
                return True

        link = PinetimeLink(Ble(), "a", "device:w", lambda _: None, "ble:test")
        link._on_motion_stamped(b"\x00\x00" * 3 + b"\x00" * 5)
        self.assertFalse(link._stamped_seen)
        link._on_motion_stamped(b"\x00\x00\x00\x00\x00\x04" + b"\x00" * 5)
        self.assertTrue(link._stamped_seen)
        link._on_state("a", False)
        self.assertFalse(link._stamped_seen)
        self.assertIsNone(link._last_stamped_seq)
        self.assertFalse(link._buf.xs)

    def test_zero_motion_and_stale_radar_abstain(self):
        with tempfile.TemporaryDirectory() as d:
            hub = EstimatorHub("room", fingerprints_path=Path(d) / "fp.json")
            stamp = time.time()
            value = {"axes": {k: [0.0] * 16 for k in "xyz"}, "samples": 16}
            hub.consume({"schema": "imu.window.v1", "subject": "device:w",
                         "timestamp": stamp, "value": value})
            self.assertIsNone(hub.state_for("activity.motion.v1"))
            value["axes"]["z"] = [1.0] * 16
            hub.consume({"schema": "imu.window.v1", "subject": "device:w",
                         "timestamp": stamp + 1, "value": value})
            self.assertEqual(hub.state_for("activity.motion.v1")["value"]["motion"], "stationary")
            hub.tick(stamp + 20)
            self.assertEqual(hub.state_for("activity.motion.v1")["value"]["motion"], "unknown")
            model = TaskModelHub(Path(d) / "models", device_id="room")
            snapshot = model.sensing_snapshot()
            self.assertIsNone(snapshot["sectors"]["M"]["snr_db"])
            self.assertIsNone(snapshot["zones"]["M_NEAR"]["occupied"])
            self.assertIsNone(snapshot["presence"])

    def test_same_value_refreshes_confidence_without_new_version(self):
        state = _State("k", "e", "estimator")
        state.apply("same", 0.8, ["a"], 1)
        state.apply("same", 0.0, ["b"], 2)
        self.assertEqual(state.confidence, 0.0)
        self.assertEqual(state.version, 1)
        self.assertEqual(state.evidence_ids, ["b"])

    def test_spool_marker_retries_with_same_id_and_survives_restart(self):
        with tempfile.TemporaryDirectory() as d:
            spool = ObservationSpool(Path(d), mem_max=1)
            for i in range(2):
                spool.append(Observation(schema="test.probe.v1", source_id="node:test", value=i))
            marker = spool.pending()[0]
            self.assertEqual(spool.pending()[0], marker)
            spool = ObservationSpool(Path(d), mem_max=1)
            self.assertEqual(spool.pending()[0], marker)
            self.assertEqual(spool.ack([marker["observation_id"]]), 1)
            self.assertEqual(spool.pending()[0]["value"], 1)
