import json
import urllib.request
from pathlib import Path

from conftest import CliEngine


def control_request(engine: CliEngine, method: str, path: str):
    control = json.loads((Path(engine.config_dir) / "control.json").read_text(encoding="utf-8"))
    request = urllib.request.Request(
        f"http://127.0.0.1:{control['port']}{path}",
        method=method,
        headers={"Authorization": f"Bearer {control['token']}"},
    )
    with urllib.request.urlopen(request, timeout=10) as response:
        assert response.status == 200
        return json.load(response)


def test_shareable_diagnostics_survive_restart_and_clear(engine: CliEngine):
    initial = control_request(engine, "GET", "/support/diagnostics")
    assert initial
    assert all(entry["sensitivity"] == "shareable" for entry in initial)
    assert all(entry["session"] == "current" for entry in initial)
    assert all(set(entry) == {"id", "timestamp", "session", "summary", "details", "sensitivity"} for entry in initial)
    assert all("profileAlias" not in entry and "body" not in entry for entry in initial)
    assert (Path(engine.config_dir) / "support_diagnostics.json").exists()

    engine.stop()
    engine.start()
    restarted = control_request(engine, "GET", "/support/diagnostics")
    assert any(entry["session"] == "previous" for entry in restarted)
    assert any(entry["session"] == "current" for entry in restarted)
    assert len(restarted) <= 100

    control_request(engine, "DELETE", "/logs")
    assert control_request(engine, "GET", "/support/diagnostics") == []
    assert not (Path(engine.config_dir) / "support_diagnostics.json").exists()
    assert not (Path(engine.config_dir) / "support_diagnostics.previous.json").exists()
