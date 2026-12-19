from thoth.gateway import Gateway


def test_room_uses_shared_turn_and_cursor(monkeypatch):
    gateway = Gateway()
    seen = []
    def request(route, body=None):
        seen.append((route, body))
        if route == "turns":
            return {"status":"queued"}
        return {"events":[{"seq":1,"type":"turn.done","data":{"text":"Shared reply"}}]}
    monkeypatch.setattr(gateway, "request", request)
    reply = gateway.chat("Room question", "same-id")
    assert reply["text"] == "Shared reply"
    assert reply["turn_id"] == "same-id"
    assert seen[0][1]["thread_id"] == "main"
    assert seen[0][1]["source"].startswith("room:")
    assert "turn_id=same-id" in seen[1][0]


def test_offline_assistant_requires_opt_in(monkeypatch):
    monkeypatch.delenv("THOTH_ALLOW_OFFLINE_ASSISTANT", raising=False)
    assert not Gateway.offline_allowed()
    monkeypatch.setenv("THOTH_ALLOW_OFFLINE_ASSISTANT", "1")
    assert Gateway.offline_allowed()
