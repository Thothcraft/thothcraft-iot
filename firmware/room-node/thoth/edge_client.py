"""Edge RPC client — ``POST <EDGE_HTTP_URL>/v1/...`` with the node token.

Stdlib only, ≤ 3 s default timeout; returns the decoded JSON dict or
``None`` on any failure (unreachable edge, timeout, HTTP error, bad
JSON). Callers treat ``None`` as "edge offline" and fall back to local
rule-based behaviour — an unreachable edge must never break the node.
"""

from __future__ import annotations

import json
import logging
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any, Callable, Dict, Optional

from .edge_bus import load_config

logger = logging.getLogger(__name__)

DEFAULT_TIMEOUT = 3.0


def edge_rpc(path: str, payload: Optional[Dict[str, Any]] = None, *,
             timeout: float = DEFAULT_TIMEOUT,
             config_path: Optional[Path] = None,
             opener: Optional[Callable[..., Any]] = None,
             method: str = "POST") -> Optional[Dict[str, Any]]:
    """One JSON RPC against the edge brain.

    ``path`` is the route suffix (``/v1/...`` or ``v1/...``). ``opener``
    injects a transport for tests — signature ``opener(request,
    timeout)`` → response with ``status`` + ``read()``.
    """
    cfg = load_config(config_path)
    if cfg is None or not cfg["token"]:
        return None
    url = cfg["http_url"].rstrip("/") + "/" + path.lstrip("/")
    body = json.dumps(payload).encode() if payload is not None else None
    req = urllib.request.Request(url, data=body, method=method)
    req.add_header("Content-Type", "application/json")
    req.add_header("Authorization", f"Bearer {cfg['token']}")
    open_fn = opener or urllib.request.urlopen
    try:
        with open_fn(req, timeout=timeout) as resp:
            status = getattr(resp, "status", 200)
            if not (200 <= int(status) < 300):
                return None
            out = json.loads(resp.read() or b"null")
            return out if isinstance(out, dict) else None
    except (urllib.error.URLError, OSError, ValueError) as exc:
        logger.debug("edge rpc %s failed: %s", path, exc)
        return None
    except Exception as exc:
        logger.debug("edge rpc %s failed: %s", path, exc)
        return None


__all__ = ["DEFAULT_TIMEOUT", "edge_rpc"]
