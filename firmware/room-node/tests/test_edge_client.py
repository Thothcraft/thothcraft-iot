"""Edge RPC client — success, timeout → None, 401 → None."""
import json
import socket
import urllib.error

import pytest

from thoth.edge_client import edge_rpc


@pytest.fixture
def edge_cfg(tmp_path):
    p = tmp_path / "edge.json"
    p.write_text(json.dumps({
        "node_id": "thoth-room1", "token": "tok",
        "mqtt": {"host": "edge.local", "port": 1883},
        "http": {"url": "http://edge.local:8080"}}))
    return p


class FakeResp:
    def __init__(self, status, body):
        self.status = status
        self._body = body

    def read(self):
        return self._body

    def __enter__(self):
        return self

    def __exit__(self, *a):
        return False


def test_success_returns_dict(edge_cfg):
    def opener(req, timeout):
        assert req.get_header("Authorization") == "Bearer tok"
        assert req.full_url == "http://edge.local:8080/v1/context"
        return FakeResp(200, b'{"ok": true, "profile": "edge"}')
    out = edge_rpc("/v1/context", {}, config_path=edge_cfg, opener=opener)
    assert out == {"ok": True, "profile": "edge"}


def test_timeout_returns_none(edge_cfg):
    def opener(req, timeout):
        raise urllib.error.URLError(socket.timeout("timed out"))
    assert edge_rpc("/v1/context", {}, config_path=edge_cfg,
                    opener=opener) is None


def test_401_returns_none(edge_cfg):
    def opener(req, timeout):
        raise urllib.error.HTTPError(req.full_url, 401, "unauthorized",
                                     {}, None)
    assert edge_rpc("/v1/context", {}, config_path=edge_cfg,
                    opener=opener) is None


def test_no_config_returns_none(tmp_path):
    assert edge_rpc("/v1/context", {},
                    config_path=tmp_path / "missing.json") is None


def test_non_dict_json_returns_none(edge_cfg):
    def opener(req, timeout):
        return FakeResp(200, b'[1, 2, 3]')
    assert edge_rpc("/v1/context", {}, config_path=edge_cfg,
                    opener=opener) is None
