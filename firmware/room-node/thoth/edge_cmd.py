"""Edge command handler — ``thoth/<node>/cmd/<action>`` → actuators → ack.

The edge brain publishes the standard MQTT envelope (subject
``cmd/<action>``); ``data`` is the command payload:

    actuate   {"id": "<actuator id>", "op": "<operation>",
               "params": {...}?, "request_id": str?}
              → daemon ``execute_actuator(id, {operation, params,
              action_id: request_id})`` → ActionResult dict → ack.

``op: "noop"`` is the contract liveness probe — it succeeds without
touching hardware so the edge can verify the cmd path end-to-end.

Unknown actions and malformed payloads still get an explicit ack — the
edge never waits on a silent node. Acks are envelopes with subject
``cmd.ack.v1`` on ``thoth/<node>/cmd/<action>/ack``::

    {"action": str, "ok": bool, "status": "success"|"failure"|"error",
     "detail": str?, "response": object?, "request_id": str?}
"""

from __future__ import annotations

import logging
from typing import Any, Callable, Dict, Optional

logger = logging.getLogger(__name__)

ACK_SUBJECT = "cmd.ack.v1"
ACK_QOS = 1

# ActionResult.status → ack status vocabulary (frozen acceptance suite).
_RESULT_TO_ACK = {
    "succeeded": "success",
    "queued": "failure",
    "executing": "failure",
    "failed": "failure",
    "unsupported": "failure",
    "expired": "failure",
}


class CommandHandler:
    """Wire ``bus.on_command`` to the daemon's actuator layer."""

    def __init__(self, bus: Any,
                 execute: Optional[Callable[[str, Dict[str, Any]], Dict[str, Any]]] = None):
        self.bus = bus
        # execute(actuator_id, command) → ActionResult dict; the daemon's
        # execute_actuator is the default at wiring time.
        self._execute = execute
        self.handled = 0
        bus.on_command = self.handle

    def handle(self, action_name: str, data: Dict[str, Any]) -> None:
        """Dispatch one cmd message; always acks (success or failure)."""
        self.handled += 1
        request_id = data.get("request_id") if isinstance(data, dict) else None
        try:
            ack = self._dispatch(action_name,
                                 data if isinstance(data, dict) else {})
        except Exception as exc:
            logger.exception("cmd %s handler failed", action_name)
            ack = {"ok": False, "status": "error", "detail": str(exc)[:200]}
        ack["action"] = action_name
        if request_id:
            ack["request_id"] = request_id
        self._ack(action_name, ack)

    def _dispatch(self, action_name: str, data: Dict[str, Any]) -> Dict[str, Any]:
        if action_name == "actuate":
            return self._actuate(data)
        return {"ok": False, "status": "error",
                "detail": f"unknown action {action_name!r}"}

    def _actuate(self, data: Dict[str, Any]) -> Dict[str, Any]:
        op = str(data.get("op") or data.get("operation") or "")
        actuator_id = str(data.get("id") or data.get("actuator") or "")
        if not op:
            return {"ok": False, "status": "error",
                    "detail": "actuate needs {id, op, params?}"}
        if op == "noop":
            # Contract liveness probe — proves the cmd path, never a
            # fake hardware claim.
            return {"ok": True, "status": "success",
                    "response": {"id": actuator_id, "op": "noop"}}
        if self._execute is None:
            return {"ok": False, "status": "failure",
                    "detail": "no actuator layer on this node"}
        command: Dict[str, Any] = {"operation": op,
                                   "params": dict(data.get("params") or {})}
        if data.get("request_id"):
            command["action_id"] = str(data["request_id"])
        result = self._execute(actuator_id, command)
        status = str((result or {}).get("status") or "failed")
        ack_status = _RESULT_TO_ACK.get(status, "failure")
        return {"ok": ack_status == "success", "status": ack_status,
                "detail": str((result or {}).get("detail") or "")[:200],
                "response": (result or {}).get("response")}

    def _ack(self, action_name: str, ack: Dict[str, Any]) -> None:
        topic = f"thoth/{self.bus.node_id}/cmd/{action_name}/ack"
        self.bus.publish_topic(topic, {
            "v": 1, "subject": ACK_SUBJECT, "node_id": self.bus.node_id,
            "data": ack}, qos=ACK_QOS)


__all__ = ["ACK_SUBJECT", "CommandHandler"]
