import json
import urllib.request
from pathlib import Path

import aiohttp
import pytest

from config_factory import create_settings
from conftest import CliEngine, _find_free_port

STORED_API_KEY = "sk-stored-upstream-secret-999"
CLIENT_API_KEY = "sk-client-raw-secret-777"
RAW_SENTINEL = "sentinelsecret"
QUERY_SECRET = "query-secret-xyz"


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


async def send_chat(client: aiohttp.ClientSession, proxy_port: int, content: str, query: str = "") -> None:
    url = f"http://127.0.0.1:{proxy_port}/v1/chat/completions{query}"
    async with client.post(
        url,
        json={"model": "test-model", "messages": [{"role": "user", "content": content}], "stream": False},
        headers={"Authorization": f"Bearer {CLIENT_API_KEY}"},
        timeout=aiohttp.ClientTimeout(total=60),
    ) as response:
        assert response.status == 200, await response.text()
        await response.read()


def make_engine(config_dir: Path, mock_llm, proxy_port: int, logging_enabled: bool = True) -> CliEngine:
    create_settings(
        data_dir=config_dir,
        upstream_url=mock_llm.base_url,
        api_key=STORED_API_KEY,
        proxy_port=proxy_port,
        logging_enabled=logging_enabled,
        keywords=[{"text": RAW_SENTINEL, "case_sensitive": False, "enabled": True}],
        regex_patterns=[],
        enabled_pii_types=[],
    )
    eng = CliEngine(config_dir, proxy_port)
    eng.start()
    return eng


def assert_clean_and_shareable(entries: list[dict]) -> str:
    assert all(entry["sensitivity"] == "shareable" for entry in entries)
    assert all(entry["session"] in {"current", "previous"} for entry in entries)
    assert all(set(entry) == {"id", "timestamp", "session", "summary", "details", "sensitivity"} for entry in entries)
    assert all("profileAlias" not in entry and "body" not in entry for entry in entries)
    assert all(len(entry["summary"]) <= 256 for entry in entries)
    assert all(len(entry["details"]) <= 8000 for entry in entries)
    blob = json.dumps(entries)
    assert RAW_SENTINEL not in blob.lower()
    assert STORED_API_KEY not in blob
    assert CLIENT_API_KEY not in blob
    assert QUERY_SECRET not in blob
    return blob


@pytest.mark.asyncio
async def test_standard_logs_exclude_sensitive_twins_and_survive_restart(
    tmp_path: Path,
    mock_llm,
    client: aiohttp.ClientSession,
):
    config_dir = tmp_path / "diagnostics"
    proxy_port = _find_free_port()
    eng = make_engine(config_dir, mock_llm, proxy_port, logging_enabled=True)
    try:
        sensitive = eng.run_cli("set", "show-sensitive", "true")
        assert sensitive.returncode == 0, sensitive.stdout + sensitive.stderr

        await send_chat(client, proxy_port, f"Please redact {RAW_SENTINEL} safely", query=f"?api_key={QUERY_SECRET}")

        log_text = (config_dir / "agent_redactor.log").read_text(encoding="utf-8", errors="replace")
        assert RAW_SENTINEL in log_text
        assert STORED_API_KEY in log_text
        assert "[standard]" in log_text
        assert "[sensitive]" in log_text

        initial = control_request(eng, "GET", "/support/diagnostics")
        assert initial
        assert len(initial) <= 100
        assert all(entry["session"] == "current" for entry in initial)
        blob = assert_clean_and_shareable(initial)
        assert "<REDACTED>" in blob
        assert "Bearer <REDACTED>" in blob
        assert "api_key=<REDACTED>" in blob
        assert "[Upstream] Request:" in blob
        assert "Proxy request completed:" in blob
        assert any("[HttpServer]" in entry["summary"] for entry in initial)

        assert not (config_dir / "support_diagnostics.json").exists()
        assert not (config_dir / "support_diagnostics.previous.json").exists()

        eng.stop()
        eng.start()
        await send_chat(client, proxy_port, "new session standard probe")
        restarted = control_request(eng, "GET", "/support/diagnostics")
        assert restarted
        assert len(restarted) <= 100
        assert any(entry["session"] == "previous" for entry in restarted)
        assert any(entry["session"] == "current" for entry in restarted)
        assert_clean_and_shareable(restarted)
        assert not (config_dir / "support_diagnostics.previous.json").exists()

        control_request(eng, "DELETE", "/logs")
        assert control_request(eng, "GET", "/support/diagnostics") == []
        assert not (config_dir / "agent_redactor.log").exists()
        sessions_dir = config_dir / "sessions"
        assert not sessions_dir.exists() or not any(sessions_dir.iterdir())
    finally:
        eng.stop()


@pytest.mark.asyncio
async def test_standard_traffic_logs_not_recorded_when_logging_disabled(
    tmp_path: Path,
    mock_llm,
    client: aiohttp.ClientSession,
):
    config_dir = tmp_path / "logging-off"
    proxy_port = _find_free_port()
    eng = make_engine(config_dir, mock_llm, proxy_port, logging_enabled=False)
    try:
        assert control_request(eng, "GET", "/support/diagnostics") == []

        await send_chat(client, proxy_port, "off-only-marker-abc123")
        assert control_request(eng, "GET", "/support/diagnostics") == []
        log_path = config_dir / "agent_redactor.log"
        if log_path.exists():
            assert "off-only-marker-abc123" not in log_path.read_text(encoding="utf-8", errors="replace")

        enabled = eng.run_cli("set", "logging", "true")
        assert enabled.returncode == 0, enabled.stdout + enabled.stderr
        await send_chat(client, proxy_port, "now-on-marker-def456")
        entries = control_request(eng, "GET", "/support/diagnostics")
        assert entries
        blob = assert_clean_and_shareable(entries)
        assert "[Upstream] Request:" in blob
    finally:
        eng.stop()
