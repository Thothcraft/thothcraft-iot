"""Task-model predictions: edge-triggered events + a 60 s observation heartbeat."""
from types import SimpleNamespace

from thoth.daemon import service
from thoth.daemon.service import ThothDaemon


def _daemon(labels):
    sent, events = [], []
    hub = SimpleNamespace(active={"presence": "presence-snr@1"},
                          step=lambda window, long_window=None: [
                              {"task": "presence", "label": labels.pop(0), "confidence": 0.8,
                               "model": "presence-snr@1"}])
    d = SimpleNamespace(task_models=hub, predictions=[], _last_pred_labels={}, _last_pred_emit={},
                        _PRED_HEARTBEAT_S=ThothDaemon._PRED_HEARTBEAT_S,
                        _TASK_OBS_SCHEMAS=ThothDaemon._TASK_OBS_SCHEMAS,
                        events=SimpleNamespace(publish=lambda kind, p: events.append(p["label"])),
                        emit_observation=lambda obs: sent.append(obs.value["label"]),
                        emit_event=lambda kind, data: None)
    return d, sent, events


def test_steady_label_reemits_observation_once_a_minute(monkeypatch):
    now = [0.0]
    monkeypatch.setattr(service.time, "time", lambda: now[0])
    d, sent, events = _daemon(["occupied", "occupied", "occupied", "empty"])
    for t in (1000.0, 1010.0, 1061.0, 1062.0):
        now[0] = t
        ThothDaemon._run_task_models(d, window=None)
    assert sent == ["occupied", "occupied", "empty"]
    assert events == ["occupied", "empty"]
