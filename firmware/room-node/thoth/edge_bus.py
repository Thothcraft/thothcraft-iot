"""Edge bus — MQTT publisher to the edge brain broker (contract §3).

``thoth pair`` writes the broker credentials to ``/etc/thoth/edge.json``
(0600) after ``POST /v1/edge/register``::

    {"node_id": "thoth-room1", "token": "<node token>",
     "mqtt": {"host": "thoth-edge.local", "port": 1883,
              "username": "<node_id>", "password": "<token>"},
     "http": {"url": "http://thoth-edge.local:8080"}}

``THOTH_EDGE_CONFIG`` overrides the path (tests, non-root installs);
``~/.thoth/edge.json`` is the user fallback. ``EDGE_MQTT_HOST`` /
``EDGE_MQTT_PORT`` env vars override the configured broker.

Topics (``docs/mqtt-topics.md``)::

    thoth/<node_id>/state        retained LWT "online"/"offline"
    thoth/<node_id>/<subject>    {"v":1,"ts","node_id","subject","data"}
    thoth/<node_id>/cmd/<action> subscribed; replies on .../ack

The bus is a no-op when the config is absent or paho-mqtt is missing —
local recording/dashboard/history are unaffected. A bounded in-memory
queue (drop-oldest at 10k) decouples producers from the network thread;
per-subject rate limits cap hot emitters (CSI ≤ 10 Hz).
"""

from __future__ import annotations

import json
import logging
import os
import threading
import time
from collections import deque
from pathlib import Path
from typing import Any, Callable, Deque, Dict, Optional, Tuple

logger = logging.getLogger(__name__)

ENVELOPE_V = 1
QUEUE_MAX = 10_000
DEFAULT_CONFIG_PATH = Path("/etc/thoth/edge.json")
DEFAULT_HOST = "thoth-edge.local"
DEFAULT_PORT = 1883
STATE_QOS = 1

# Subject → contract QoS (docs/mqtt-topics.md table; default 0).
DEFAULT_QOS: Dict[str, int] = {
    "state": 1,
    "occupancy.v1": 1,
    "actuator.status.v1": 1,
    "cmd.ack.v1": 1,
}

# Subject → minimum seconds between publishes (downsample hot emitters).
DEFAULT_RATE_LIMITS: Dict[str, float] = {
    "csi.frame.v1": 0.1,          # ≤ 10 Hz
    "radar.features.v1": 0.1,
    "radio.ble.v1": 0.1,
    "audio.level.v1": 0.1,
    "imu.window.v1": 0.1,
}

Enqueued = Tuple[str, bytes, int, bool]


def config_path() -> Path:
    """Edge config path: env override → /etc → ~/.thoth fallback."""
    env = os.environ.get("THOTH_EDGE_CONFIG")
    if env:
        return Path(env)
    if DEFAULT_CONFIG_PATH.exists():
        return DEFAULT_CONFIG_PATH
    from .settings import config_dir
    return config_dir() / "edge.json"


def load_config(path: Optional[Path] = None) -> Optional[Dict[str, Any]]:
    """Parse edge.json; returns None when absent or unusable."""
    path = path or config_path()
    try:
        cfg = json.loads(path.read_text())
    except FileNotFoundError:
        return None
    except Exception as exc:
        logger.warning("edge config %s unreadable: %s", path, exc)
        return None
    node_id = cfg.get("node_id")
    mqtt_cfg = cfg.get("mqtt") or {}
    if not node_id or not isinstance(mqtt_cfg, dict):
        logger.warning("edge config %s missing node_id/mqtt", path)
        return None
    return {
        "node_id": str(node_id),
        "token": str(cfg.get("token") or ""),
        "mqtt_host": str(os.environ.get("EDGE_MQTT_HOST")
                         or mqtt_cfg.get("host") or DEFAULT_HOST),
        "mqtt_port": int(os.environ.get("EDGE_MQTT_PORT")
                         or mqtt_cfg.get("port") or DEFAULT_PORT),
        "mqtt_username": str(mqtt_cfg.get("username") or node_id),
        "mqtt_password": str(mqtt_cfg.get("password") or cfg.get("token") or ""),
        "http_url": str(os.environ.get("EDGE_HTTP_URL")
                        or (cfg.get("http") or {}).get("url")
                        or f"http://{DEFAULT_HOST}:8080"),
    }


def envelope(node_id: str, subject: str, data: Dict[str, Any],
             ts: Optional[float] = None) -> Dict[str, Any]:
    return {"v": ENVELOPE_V, "ts": time.time() if ts is None else ts,
            "node_id": node_id, "subject": subject, "data": data}


class EdgeBus:
    """MQTT publisher + command subscription for one node identity."""

    def __init__(self, config: Dict[str, Any], *,
                 client: Any = None,
                 rate_limits: Optional[Dict[str, float]] = None,
                 queue_max: int = QUEUE_MAX):
        self.config = config
        self.node_id = config["node_id"]
        self.rate_limits = dict(DEFAULT_RATE_LIMITS)
        if rate_limits:
            self.rate_limits.update(rate_limits)
        self._queue_max = queue_max
        self._queue: Deque[Enqueued] = deque()
        self._queue_cv = threading.Condition()
        self._pump_thread: Optional[threading.Thread] = None
        self._stop = threading.Event()
        self._last_sent: Dict[str, float] = {}
        self._client = client
        self._started = False
        self.dropped = 0
        self.sent = 0
        # action → handler(data) → ack dict; set by edge_cmd.CommandHandler
        self.on_command: Optional[Callable[[str, Dict[str, Any]], None]] = None

    # -- lifecycle -----------------------------------------------------------
    @property
    def client(self) -> Any:
        if self._client is None:
            import paho.mqtt.client as mqtt  # noqa: delayed import — optional dep
            self._client = mqtt.Client(
                mqtt.CallbackAPIVersion.VERSION2,
                client_id=self.node_id)
        return self._client

    def _topic(self, subject: str) -> str:
        return f"thoth/{self.node_id}/{subject}"

    def start(self) -> bool:
        """Connect + start the network loop. LWT is armed before connect."""
        if self._started:
            return True
        client = self.client
        cfg = self.config
        state_topic = self._topic("state")
        client.username_pw_set(cfg["mqtt_username"], cfg["mqtt_password"])
        # LWT first — the broker publishes "offline" if we die mid-session.
        client.will_set(state_topic, payload="offline", qos=STATE_QOS,
                        retain=True)
        client.on_connect = self._on_connect
        client.on_message = self._on_message
        try:
            client.connect(cfg["mqtt_host"], cfg["mqtt_port"], keepalive=30)
        except Exception as exc:
            logger.warning("edge broker %s:%s unreachable: %s",
                           cfg["mqtt_host"], cfg["mqtt_port"], exc)
        client.loop_start()
        self._stop.clear()
        self._pump_thread = threading.Thread(
            target=self._pump, name="thoth-edge-bus", daemon=True)
        self._pump_thread.start()
        self._started = True
        logger.info("edge bus up: %s → %s:%s",
                    self.node_id, cfg["mqtt_host"], cfg["mqtt_port"])
        return True

    def _on_connect(self, client, _userdata, _flags, rc, _props=None) -> None:
        # paho 1.x passes int rc; 2.x (CallbackAPIVersion.VERSION2) a
        # ReasonCode — handle both.
        failed = getattr(rc, "is_failure", None)
        if failed is None:
            failed = int(rc) != 0
        if not failed:
            try:
                client.publish(self._topic("state"), "online",
                               qos=STATE_QOS, retain=True)
                client.subscribe(f"thoth/{self.node_id}/cmd/#", qos=1)
            except Exception as exc:
                logger.debug("edge on_connect failed: %s", exc)

    def _on_message(self, _client, _userdata, msg) -> None:
        """thoth/<node>/cmd/<action> → command handler → .../ack."""
        try:
            parts = (msg.topic or "").split("/")
            # thoth/<node>/cmd/<action> — anything deeper is not a command.
            if len(parts) != 4 or parts[2] != "cmd":
                return
            action = parts[3]
            try:
                env = json.loads(msg.payload or b"{}")
            except Exception:
                env = {}
            data = env.get("data") if isinstance(env, dict) else None
            if self.on_command is not None:
                self.on_command(action, data if isinstance(data, dict) else {})
        except Exception:
            logger.exception("edge cmd handler error")

    def stop(self) -> None:
        self._stop.set()
        with self._queue_cv:
            self._queue_cv.notify_all()
        client = self._client
        self._client = None
        self._started = False
        if client is not None:
            try:
                client.publish(self._topic("state"), "offline",
                               qos=STATE_QOS, retain=True)
            except Exception:
                pass
            try:
                client.loop_stop()
                client.disconnect()
            except Exception:
                pass
        if self._pump_thread is not None:
            self._pump_thread.join(timeout=2.0)
            self._pump_thread = None

    # -- publish ---------------------------------------------------------------
    def publish(self, subject: str, data: Dict[str, Any], *,
                qos: Optional[int] = None, retain: bool = False,
                rate_limit_s: Optional[float] = None) -> bool:
        """Enqueue one envelope for the broker.

        ``qos`` defaults to the subject's contract value
        (``DEFAULT_QOS``); ``rate_limit_s`` (or the subject's default)
        suppresses sends that arrive faster than the cap. Returns False
        when suppressed or the bus is not running. The queue drops the
        oldest item at the bound.
        """
        if not self._started or self._stop.is_set():
            return False
        if qos is None:
            qos = DEFAULT_QOS.get(subject, 0)
        limit = self.rate_limits.get(subject) \
            if rate_limit_s is None else rate_limit_s
        now = time.time()
        if limit is not None and now - self._last_sent.get(subject, 0.0) < limit:
            return False
        payload = json.dumps(
            envelope(self.node_id, subject, data, ts=now),
            separators=(",", ":")).encode()
        with self._queue_cv:
            while len(self._queue) >= self._queue_max:
                self._queue.popleft()
                self.dropped += 1
            self._queue.append((self._topic(subject), payload, qos, retain))
            self._queue_cv.notify()
        self._last_sent[subject] = now
        return True

    def publish_topic(self, topic: str, payload: Dict[str, Any], *,
                      qos: int = 0, retain: bool = False) -> bool:
        """Raw-topic publish (cmd acks — not the <node>/<subject> shape)."""
        if not self._started or self._stop.is_set():
            return False
        body = json.dumps(payload, separators=(",", ":")).encode()
        with self._queue_cv:
            while len(self._queue) >= self._queue_max:
                self._queue.popleft()
                self.dropped += 1
            self._queue.append((topic, body, qos, retain))
            self._queue_cv.notify()
        return True

    def _pump(self) -> None:
        while True:
            with self._queue_cv:
                while not self._queue and not self._stop.is_set():
                    self._queue_cv.wait(timeout=0.5)
                if self._stop.is_set() and not self._queue:
                    return
                item = self._queue.popleft() if self._queue else None
            if item is None:
                continue
            topic, payload, qos, retain = item
            try:
                self.client.publish(topic, payload, qos=qos, retain=retain)
                self.sent += 1
            except Exception as exc:
                logger.debug("edge publish %s failed: %s", topic, exc)

    # -- introspection -----------------------------------------------------------
    def status(self) -> Dict[str, Any]:
        return {"enabled": self._started, "node_id": self.node_id,
                "host": self.config["mqtt_host"], "queued": len(self._queue),
                "sent": self.sent, "dropped": self.dropped}


_bus: Optional[EdgeBus] = None


def from_config(path: Optional[Path] = None, **kwargs: Any
                ) -> Optional[EdgeBus]:
    """Build a bus from edge.json, or None when unconfigured/unusable."""
    cfg = load_config(path)
    if cfg is None:
        return None
    if not cfg["mqtt_password"]:
        logger.warning("edge config has no mqtt password — bus disabled")
        return None
    try:
        return EdgeBus(cfg, **kwargs)
    except ImportError:
        logger.warning("paho-mqtt not installed — edge bus disabled")
        return None


def get() -> Optional[EdgeBus]:
    """Process-wide bus (daemon wires it once; emitters share it)."""
    global _bus
    return _bus


def set_bus(bus: Optional[EdgeBus]) -> None:
    global _bus
    _bus = bus


__all__ = ["DEFAULT_CONFIG_PATH", "DEFAULT_RATE_LIMITS", "EdgeBus",
           "config_path", "envelope", "from_config", "get", "load_config",
           "set_bus"]
