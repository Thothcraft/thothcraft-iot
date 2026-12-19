"""Room1 is a client of the owner's Brain; its local memory is offline-only."""
from __future__ import annotations

import base64
import json
import os
import time
import urllib.parse
import urllib.request
import uuid


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


class Gateway:
    def __init__(self):
        self.url = os.getenv("THOTH_GATEWAY_URL", "").rstrip("/")
        self.token = os.getenv("THOTH_GATEWAY_TOKEN", "")
        self.source = "room:" + os.getenv("THOTH_DEVICE_ID", "room1")[:80]
        self.opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())

    @property
    def configured(self):
        return bool(self.url or self.token)

    def request(self, route, body=None, raw=None, timeout=25):
        url = urllib.parse.urlsplit(self.url)
        if (url.scheme not in ("https", "http") or not url.hostname or url.username
                or url.query or url.fragment or not self.token):
            raise ValueError("Configure the Brain gateway URL and scoped token")
        if url.scheme == "http" and os.getenv("THOTH_GATEWAY_ALLOW_HTTP") != "1":
            raise ValueError("HTTPS required (opt into trusted-LAN HTTP explicitly)")
        headers = {"Accept": "application/json"}
        if self.token.startswith(("tc_", "wk_")):
            headers["X-Api-Key"] = self.token
        else:
            headers["Authorization"] = "Bearer " + self.token
        data = None
        if body is not None:
            headers["Content-Type"] = "application/json"
            data = json.dumps(body).encode()
        if raw is not None:
            headers["Content-Type"] = "audio/wav"
            data = raw
        req = urllib.request.Request(self.url + "/v1/thoth/" + route, data=data, headers=headers)
        with self.opener.open(req, timeout=timeout) as response:
            if raw is None and route == "voice/synthesize":
                return {"status": "ok", "audio_b64": base64.b64encode(response.read(8000000)).decode(),
                        "format": "wav"}
            return json.loads(response.read(4000000))

    def transcribe(self, audio):
        return {"status": "ok", **self.request("voice/transcribe", raw=audio, timeout=90)}

    def speak(self, text):
        return self.request("voice/synthesize", {"text": text[:2000]}, timeout=90)

    def chat(self, text, turn_id=None):
        key = turn_id or uuid.uuid4().hex
        self.request("turns", {"turn_id": key, "source": self.source,
                               "thread_id": "main", "text": text})
        cursor, deadline = 0, time.monotonic() + 180
        while time.monotonic() < deadline:
            query = urllib.parse.urlencode({"poll": "true", "turn_id": key, "after": cursor})
            for event in self.request("events?" + query)["events"]:
                cursor = event["seq"]
                if event["type"] == "turn.done":
                    return {"status": "ok", "text": event["data"]["text"], "turn_id": key,
                            "model": "edge-brain", "offline": False}
                if event["type"] in ("turn.error", "turn.interrupted"):
                    return {"status": "failed", "error": event["type"], "turn_id": key}
            time.sleep(0.4)
        return {"status": "unavailable", "error": "Brain response timed out", "turn_id": key}

    @staticmethod
    def offline_allowed():
        return os.getenv("THOTH_ALLOW_OFFLINE_ASSISTANT") == "1"
