"""Cmd handler — actuate → daemon actuator layer → explicit ack with
frozen status vocabulary (success|failure|error); unknown action →
error ack. Fake bus records the ack publishes."""

from thoth.edge_cmd import CommandHandler


class FakeBus:
    def __init__(self):
        self.node_id = "thoth-room1"
        self.on_command = None
        self.acked = []

    def publish_topic(self, topic, payload, qos=0, retain=False):
        self.acked.append((topic, payload))
        return True


def _handler(execute=None):
    bus = FakeBus()
    h = CommandHandler(bus, execute=execute)
    assert bus.on_command == h.handle
    return h, bus


def _last_data(bus):
    topic, payload = bus.acked[-1]
    return topic, payload["data"]


def test_actuate_calls_actuator_and_acks_success():
    seen = {}

    def execute(actuator_id, command):
        seen["id"] = actuator_id
        seen["command"] = command
        return {"status": "succeeded", "detail": "done",
                "response": {"echo": True}}

    h, bus = _handler(execute)
    h.handle("actuate", {"id": "lamp-1", "op": "toggle",
                         "params": {"on": True}, "request_id": "r1"})
    assert seen == {"id": "lamp-1",
                    "command": {"operation": "toggle",
                                "params": {"on": True},
                                "action_id": "r1"}}
    topic, data = _last_data(bus)
    assert topic == "thoth/thoth-room1/cmd/actuate/ack"
    assert data["ok"] is True and data["status"] == "success"
    assert data["response"] == {"echo": True}
    assert data["request_id"] == "r1"


def test_noop_is_liveness_success_without_hardware():
    h, bus = _handler()          # no actuator layer at all
    h.handle("actuate", {"id": "acceptance-noop", "op": "noop",
                         "request_id": "abc"})
    _, data = _last_data(bus)
    assert data["ok"] is True and data["status"] == "success"
    assert data["request_id"] == "abc"


def test_actuator_failure_acks_failure():
    def execute(actuator_id, command):
        return {"status": "failed", "detail": "boom"}

    h, bus = _handler(execute)
    h.handle("actuate", {"id": "lamp", "op": "toggle"})
    _, data = _last_data(bus)
    assert data["ok"] is False and data["status"] == "failure"
    assert data["detail"] == "boom"


def test_actuator_exception_acks_error_not_raise():
    def execute(actuator_id, command):
        raise RuntimeError("actuator exploded")

    h, bus = _handler(execute)
    h.handle("actuate", {"id": "lamp", "op": "toggle"})
    _, data = _last_data(bus)
    assert data["ok"] is False and data["status"] == "error"
    assert "actuator exploded" in data["detail"]


def test_unknown_action_error_ack():
    h, bus = _handler()
    h.handle("acceptance-unknown-action", {})
    topic, data = _last_data(bus)
    assert topic == "thoth/thoth-room1/cmd/acceptance-unknown-action/ack"
    assert data["ok"] is False and data["status"] == "error"
    assert "unknown action" in data["detail"]


def test_malformed_actuate_payload_error_ack():
    h, bus = _handler()
    h.handle("actuate", {"id": "lamp"})     # no op
    _, data = _last_data(bus)
    assert data["ok"] is False and data["status"] == "error"
