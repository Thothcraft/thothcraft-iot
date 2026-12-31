"""Authenticated Room1 facade for a dedicated, explicitly configured USB coordinator."""
import json
import os
from pathlib import Path
from threading import Lock

_guard = Lock()
_radio = None


def _alias_file():
    root = Path(os.getenv("THOTH_STATE_DIR") or Path.home() / ".thoth")
    return root / "appliances.json"


def dispatch(body, *, inventory=False):
    global _radio
    port = os.getenv("THOTH_ZIGBEE_PORT")
    if not port:
        return 503, {"error": "Room1 has no configured Zigbee coordinator"}
    try:
        from whispy_sensor_zigbee.coordinator import Coordinator, CoordinatorError, valid_target
    except ImportError:
        return 503, {"error": "Install the Whispy Zigbee coordinator driver"}
    if not isinstance(body, dict):
        return 400, {"error": "Object required"}
    action = "list" if inventory else body.get("action")
    if action not in ("list", "open", "close", "power", "read", "level", "remove", "rename"):
        return 400, {"error": "Unknown appliance operation"}
    target = body.get("id")
    with _guard:
        if _radio is None:
            _radio = Coordinator(port)
        try:
            path = _alias_file()
            labels = json.loads(path.read_text()) if path.exists() else {}
            if action == "rename":
                name = body.get("name")
                if (not valid_target(target) or not isinstance(name, str) or
                        not name.isprintable() or not 1 <= len(name.strip()) <= 48):
                    raise ValueError("Invalid appliance or name")
                if target not in _radio.request()["devices"]:
                    return 404, {"error": "Unknown appliance"}
                labels[target] = name.strip()
                result = {"ok": True, "id": target}
            else:
                result = _radio.request(action, target, body.get("value"))
            if action == "list":
                result["devices"] = [{"id": addr, "name": labels.get(addr, "Zigbee " + addr[10:])}
                                     for addr in result["devices"]]
            if action in ("rename", "remove"):
                if action == "remove":
                    labels.pop(target, None)
                path.parent.mkdir(parents=True, exist_ok=True)
                temp = path.with_suffix(".tmp")
                temp.write_text(json.dumps(labels))
                temp.replace(path)
            return 200, result
        except ValueError:
            return 400, {"error": "Invalid coordinator parameters"}
        except (CoordinatorError, OSError):
            return 503, {"error": "Coordinator unavailable or device did not confirm"}
