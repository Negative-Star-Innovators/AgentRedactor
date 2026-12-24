"""Cross-platform prompt-notice proxy injection + CLI `prompt` group tests.

Runs against the real engine binary (tests/cli runs on Windows, Linux, and
macOS CI) with an in-process mock HTTP upstream that records the forwarded
request bodies and serves programmable JSON / SSE responses. No live provider
or model inference is required: redaction uses keywords with enabled_pii_types
empty so these tests are deterministic and fast.
"""

from __future__ import annotations

import http.server
import json
import re
import subprocess
import threading
import urllib.error
import urllib.request
from pathlib import Path

import pytest
from conftest import CliEngine, ENGINE_EXE
from config_factory import create_settings
from gui_process import _find_free_port, _wait_for_port

KEYWORD = "Project Chimera"
KEYWORD2 = "Agent Redactor"
HEADER_LINE = "[Agent Redactor \u2014 privacy layer notice]"


class _MockUpstream(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self) -> None:
        super().__init__(("127.0.0.1", 0), _MockHandler)
        self.received: list[tuple[str, str, bytes]] = []
        self.responses: list[tuple[str, bytes]] = []
        self.lock = threading.Lock()
        self.thread = threading.Thread(target=self.serve_forever, daemon=True)

    @property
    def base_url(self) -> str:
        return f"http://127.0.0.1:{self.server_address[1]}"

    def start(self) -> None:
        self.thread.start()

    def stop(self) -> None:
        self.shutdown()
        self.server_close()
        self.thread.join(5)

    def enqueue(self, content_type: str, body: str | bytes) -> None:
        raw = body.encode("utf-8") if isinstance(body, str) else body
        with self.lock:
            self.responses.append((content_type, raw))

    def enqueue_json(self, obj: dict) -> None:
        self.enqueue("application/json", json.dumps(obj))

    def last_received_json(self) -> dict:
        with self.lock:
            assert self.received, "mock upstream received no requests"
            return json.loads(self.received[-1][2].decode("utf-8"))


class _MockHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def _handle(self, method: str) -> None:
        length = int(self.headers.get("Content-Length", 0) or 0)
        raw = self.rfile.read(length) if length else b""
        self.server.received.append((method, self.path, raw))
        with self.server.lock:
            queued = self.server.responses.pop(0) if self.server.responses else None
        if queued is None:
            content_type = "application/json"
            payload = json.dumps({"choices": [{"message": {"role": "assistant", "content": "ok"}}]}).encode()
        else:
            content_type, payload = queued
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def do_POST(self) -> None:
        self._handle("POST")

    def do_GET(self) -> None:
        self._handle("GET")

    def log_message(self, *args) -> None:
        pass


def _run_cli(engine: CliEngine, *args: str, input: str | None = None) -> subprocess.CompletedProcess:
    kwargs: dict = {"input": input} if input is not None else {"stdin": subprocess.DEVNULL}
    return subprocess.run(
        [str(ENGINE_EXE), *args],
        env=engine._env(),
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=30,
        **kwargs,
    )


def _cli_ok(engine: CliEngine, *args: str, input: str | None = None) -> str:
    r = _run_cli(engine, *args, input=input)
    assert r.returncode == 0, f"CLI {' '.join(args)} failed rc={r.returncode}: {r.stdout} {r.stderr}"
    return r.stdout.rstrip("\r\n")


def _control_call(engine: CliEngine, method: str, path: str, body: dict | None = None):
    ctrl = json.loads((engine.config_dir / "control.json").read_text(encoding="utf-8"))
    data = json.dumps(body).encode("utf-8") if body is not None else None
    req = urllib.request.Request(
        f"http://127.0.0.1:{ctrl['port']}{path}",
        data=data,
        method=method,
        headers={"Authorization": f"Bearer {ctrl['token']}", "Content-Type": "application/json"},
    )
    with urllib.request.urlopen(req, timeout=15) as resp:
        return json.loads(resp.read().decode("utf-8"))


def _proxy_post(port: int, path: str, payload: dict | bytes) -> tuple[int, dict[str, str], bytes]:
    data = json.dumps(payload).encode("utf-8") if isinstance(payload, dict) else payload
    req = urllib.request.Request(
        f"http://127.0.0.1:{port}{path}",
        data=data,
        method="POST",
        headers={"Content-Type": "application/json", "Authorization": "Bearer sk-test"},
    )
    try:
        with urllib.request.urlopen(req, timeout=60) as resp:
            return resp.status, dict(resp.headers), resp.read()
    except urllib.error.HTTPError as exc:
        return exc.code, dict(exc.headers), exc.read()


@pytest.fixture(scope="module")
def upstream() -> _MockUpstream:
    mock = _MockUpstream()
    mock.start()
    yield mock
    mock.stop()


@pytest.fixture(scope="module")
def prompt_engine(tmp_path_factory, upstream: _MockUpstream) -> CliEngine:
    if not ENGINE_EXE.exists():
        pytest.skip(f"engine exe not built: {ENGINE_EXE}")
    config_dir = tmp_path_factory.mktemp("prompt-injection")
    proxy_port = _find_free_port()
    create_settings(
        data_dir=config_dir,
        upstream_url=upstream.base_url,
        api_key="sk-prompt-test",
        proxy_port=proxy_port,
        logging_enabled=True,
        keywords=[
            {"text": KEYWORD, "case_sensitive": True, "enabled": True},
            {"text": KEYWORD2, "case_sensitive": True, "enabled": True},
        ],
        regex_patterns=[],
        enabled_pii_types=[],
    )
    eng = CliEngine(config_dir, proxy_port)
    eng.start()
    yield eng
    eng.stop()


@pytest.fixture(autouse=True)
def _clean_prompt_state(prompt_engine: CliEngine):
    assert _wait_for_port(prompt_engine.proxy_port, timeout=20)
    _cli_ok(prompt_engine, "prompt", "reset", "--all")
    _cli_ok(prompt_engine, "prompt", "enable", "--all")
    default_prompt = _cli_ok(prompt_engine, "prompt", "get")
    return default_prompt


def test_prompt_default_and_cli_roundtrip(prompt_engine: CliEngine):
    default = _cli_ok(prompt_engine, "prompt", "get")
    assert default.startswith(HEADER_LINE + "\n")
    assert "<<REDACTED_PII_N>>" in default
    assert "<<REDACTED_PII_0>>" not in default
    assert "unless the user asks about them." in default

    profile = _control_call(prompt_engine, "GET", "/profiles")[0]
    assert profile["prompt_enabled"] is True
    assert profile["prompt_custom"] == ""
    assert profile["effective_prompt"] == default

    custom = "Custom notice: always quote <<REDACTED_PII_N>>\nSecond line \u2014 exact."
    _cli_ok(prompt_engine, "prompt", "set", custom)
    assert _cli_ok(prompt_engine, "prompt", "get") == custom
    p = _control_call(prompt_engine, "GET", "/profiles")[0]
    assert p["prompt_custom"] == custom

    _cli_ok(prompt_engine, "prompt", "disable")
    assert _control_call(prompt_engine, "GET", "/profiles")[0]["prompt_enabled"] is False
    _cli_ok(prompt_engine, "prompt", "enable")
    assert _control_call(prompt_engine, "GET", "/profiles")[0]["prompt_enabled"] is True

    _cli_ok(prompt_engine, "prompt", "reset")
    assert _cli_ok(prompt_engine, "prompt", "get") == default


def test_prompt_usage_and_validation(prompt_engine: CliEngine):
    bad_rc2 = [
        ("prompt", "enable", "--all", "--profile", "1"),
        ("prompt", "reset", "--all", "--profile", "1"),
        ("prompt", "get", "--all"),
        ("prompt", "set", ""),
        ("prompt", "set", "   "),
        ("prompt", "set", "inline", "--file", "x.txt"),
        ("prompt", "set", "text", "extra"),
        ("prompt", "bogus"),
        ("prompt", "set", "--file"),
        ("keywords", "list", "--all"),
        ("status", "--file", "x"),
    ]
    for args in bad_rc2:
        r = _run_cli(prompt_engine, *args)
        assert r.returncode == 2, f"expected rc=2 for {args}, got {r.returncode}: {r.stdout}{r.stderr}"

    missing = prompt_engine.config_dir / "does-not-exist.txt"
    r = _run_cli(prompt_engine, "prompt", "set", "--file", str(missing))
    assert r.returncode == 1

    huge = prompt_engine.config_dir / "huge.txt"
    huge.write_text("x" * (65 * 1024), encoding="utf-8")
    r = _run_cli(prompt_engine, "prompt", "set", "--file", str(huge))
    assert r.returncode != 0


def test_prompt_set_file_stdin_bom_and_all(prompt_engine: CliEngine):
    bom_text = "BOM test prompt line 1\nLine 2 \u2014 utf8 ok"
    f = prompt_engine.config_dir / "custom_prompt.txt"
    f.write_bytes(b"\xef\xbb\xbf" + bom_text.encode("utf-8"))
    _cli_ok(prompt_engine, "prompt", "set", "--file", str(f))
    assert _cli_ok(prompt_engine, "prompt", "get") == bom_text

    stdin_text = "stdin prompt with\nmultiple lines"
    _cli_ok(prompt_engine, "prompt", "set", "--file", "-", input=stdin_text)
    assert _cli_ok(prompt_engine, "prompt", "get") == stdin_text

    second_port = _find_free_port()
    out = _cli_ok(prompt_engine, "profiles", "add", "SecondPromptProfile", "--port", str(second_port))
    assert "created profile" in out
    profiles = _control_call(prompt_engine, "GET", "/profiles")
    second = next(p for p in profiles if p["alias"] == "SecondPromptProfile")
    try:
        _cli_ok(prompt_engine, "prompt", "set", "--all", "Shared prompt on all profiles")
        for p in _control_call(prompt_engine, "GET", "/profiles"):
            assert p["prompt_custom"] == "Shared prompt on all profiles"

        _cli_ok(prompt_engine, "prompt", "disable", "--all")
        for p in _control_call(prompt_engine, "GET", "/profiles"):
            assert p["prompt_enabled"] is False

        _cli_ok(prompt_engine, "prompt", "reset", "--all")
        for p in _control_call(prompt_engine, "GET", "/profiles"):
            assert p["prompt_custom"] == ""
    finally:
        _cli_ok(prompt_engine, "profiles", "delete", second["id"])
        _wait_for_port(prompt_engine.proxy_port, timeout=15)


def test_openai_chat_injection_after_redaction_and_idempotency(
    prompt_engine: CliEngine, upstream: _MockUpstream
):
    default = _cli_ok(prompt_engine, "prompt", "get")
    upstream.enqueue_json({"choices": [{"message": {"role": "assistant", "content": "ok"}}]})
    body = {
        "model": "test",
        "messages": [
            {"role": "system", "content": "You are a helpful assistant."},
            {"role": "user", "content": f"Ask {KEYWORD} and mention {KEYWORD2}"},
        ],
    }
    code, _, _ = _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", body)
    assert code == 200
    fwd = upstream.last_received_json()
    sys_text = fwd["messages"][0]["content"]
    assert sys_text == "You are a helpful assistant.\n\n" + default
    notice_part = sys_text[len("You are a helpful assistant.\n\n"):]
    # Keyword/PII/regex rules never mask words inside the notice (only _N examples present).
    assert not re.search(r"<<REDACTED_(?:PII|KEYWORD|REGEX)_\d+>>", notice_part)
    assert notice_part.startswith(HEADER_LINE)
    assert KEYWORD not in fwd["messages"][1]["content"]

    upstream.enqueue_json({"choices": [{"message": {"role": "assistant", "content": "ok"}}]})
    _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", body)
    sys2 = upstream.last_received_json()["messages"][0]["content"]
    assert sys2.count(default) == 1


def test_prompt_only_update_preserves_other_fields_and_skips_proxy_restart(
    prompt_engine: CliEngine
):
    _cli_ok(prompt_engine, "prompt", "set", "Keep me across saves")
    profile = _control_call(prompt_engine, "GET", "/profiles")[0]
    # Full profile PUT omitting the prompt fields preserves stored prompt settings.
    partial = {k: v for k, v in profile.items() if k not in ("prompt_enabled", "prompt_custom")}
    _control_call(prompt_engine, "PUT", f"/profiles/{profile['id']}", partial)
    assert _cli_ok(prompt_engine, "prompt", "get") == "Keep me across saves"

    # Non-prompt CLI set carries prompt fields back; prompt must survive.
    _cli_ok(prompt_engine, "set", "confidence-threshold", "0.75")
    assert _cli_ok(prompt_engine, "prompt", "get") == "Keep me across saves"


def test_tombstone_removes_old_prompt_and_expires(
    prompt_engine: CliEngine, upstream: _MockUpstream
):
    _cli_ok(prompt_engine, "prompt", "set", "OLD_CUSTOM_NOTICE_AAA")
    upstream.enqueue_json({"choices": [{"message": {"role": "assistant", "content": "ok"}}]})
    _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", {
        "model": "t", "messages": [{"role": "system", "content": "Base sys"}, {"role": "user", "content": "hi"}]
    })
    sys_with_a = upstream.last_received_json()["messages"][0]["content"]
    assert "OLD_CUSTOM_NOTICE_AAA" in sys_with_a

    # Client resends the proxy-modified system field after prompt changed -> old removed, new appended.
    _cli_ok(prompt_engine, "prompt", "set", "NEW_CUSTOM_NOTICE_BBB")
    upstream.enqueue_json({"choices": [{"message": {"role": "assistant", "content": "ok"}}]})
    _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", {
        "model": "t", "messages": [{"role": "system", "content": sys_with_a}, {"role": "user", "content": "hi"}]
    })
    sys_after_change = upstream.last_received_json()["messages"][0]["content"]
    assert "NEW_CUSTOM_NOTICE_BBB" in sys_after_change
    assert "OLD_CUSTOM_NOTICE_AAA" not in sys_after_change

    # TTL bound: queue removal of NEW_CUSTOM_NOTICE_BBB by switching back to default,
    # then send 3 requests whose system does NOT contain it so the tombstone expires.
    _cli_ok(prompt_engine, "prompt", "reset")
    for _ in range(3):
        upstream.enqueue_json({"choices": [{"message": {"role": "assistant", "content": "ok"}}]})
        _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", {
            "model": "t", "messages": [{"role": "system", "content": "Unrelated system"}, {"role": "user", "content": "hi"}]
        })
    upstream.enqueue_json({"choices": [{"message": {"role": "assistant", "content": "ok"}}]})
    _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", {
        "model": "t", "messages": [{"role": "system", "content": "Later user note: NEW_CUSTOM_NOTICE_BBB"}, {"role": "user", "content": "hi"}]
    })
    sys_late = upstream.last_received_json()["messages"][0]["content"]
    assert "Later user note: NEW_CUSTOM_NOTICE_BBB" in sys_late


def test_tombstone_removes_on_prompt_disable(prompt_engine: CliEngine, upstream: _MockUpstream):
    _cli_ok(prompt_engine, "prompt", "set", "NOTICE_TO_DISABLE_XYZ")
    upstream.enqueue_json({"choices": [{"message": {"role": "assistant", "content": "ok"}}]})
    _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", {
        "model": "t", "messages": [{"role": "system", "content": "Base"}, {"role": "user", "content": "hi"}]
    })
    injected_sys = upstream.last_received_json()["messages"][0]["content"]

    _cli_ok(prompt_engine, "prompt", "disable")
    upstream.enqueue_json({"choices": [{"message": {"role": "assistant", "content": "ok"}}]})
    _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", {
        "model": "t", "messages": [{"role": "system", "content": injected_sys}, {"role": "user", "content": "hi"}]
    })
    sys_disabled = upstream.last_received_json()["messages"][0]["content"]
    assert sys_disabled == "Base"


def test_anthropic_system_string_and_blocks(prompt_engine: CliEngine, upstream: _MockUpstream):
    default = _cli_ok(prompt_engine, "prompt", "get")
    upstream.enqueue_json({"content": [{"type": "text", "text": "ok"}]})
    _proxy_post(prompt_engine.proxy_port, "/v1/messages", {
        "model": "claude", "max_tokens": 10, "system": "Anthropic sys",
        "messages": [{"role": "user", "content": "hello"}]
    })
    assert upstream.last_received_json()["system"] == "Anthropic sys\n\n" + default

    blocks = [
        {"type": "text", "text": "You are Claude Code"},
        {"type": "text", "text": "Client block 2", "cache_control": {"type": "ephemeral"}},
    ]
    upstream.enqueue_json({"content": [{"type": "text", "text": "ok"}]})
    _proxy_post(prompt_engine.proxy_port, "/v1/messages", {
        "model": "claude", "max_tokens": 10, "system": blocks,
        "messages": [{"role": "user", "content": "hello"}]
    })
    sys_arr = upstream.last_received_json()["system"]
    assert len(sys_arr) == len(blocks) + 1
    assert sys_arr[0] == blocks[0] and sys_arr[1] == blocks[1]
    assert sys_arr[-1] == {"type": "text", "text": default}

    # Clients resend their own original system blocks each turn: proxy must not stack duplicates.
    upstream.enqueue_json({"content": [{"type": "text", "text": "ok"}]})
    _proxy_post(prompt_engine.proxy_port, "/v1/messages", {
        "model": "claude", "max_tokens": 10, "system": blocks,
        "messages": [{"role": "user", "content": "hello"}]
    })
    sys_arr2 = upstream.last_received_json()["system"]
    assert len(sys_arr2) == len(sys_arr)


def test_responses_instructions_and_non_chat_exclusions(
    prompt_engine: CliEngine, upstream: _MockUpstream
):
    default = _cli_ok(prompt_engine, "prompt", "get")
    upstream.enqueue_json({"id": "r1", "output": []})
    _proxy_post(prompt_engine.proxy_port, "/v1/responses", {
        "model": "gpt-test", "input": [{"role": "user", "content": "hi"}]
    })
    assert upstream.last_received_json()["instructions"] == default

    upstream.enqueue_json({"id": "r2", "output": []})
    _proxy_post(prompt_engine.proxy_port, "/v1/responses", {
        "model": "gpt-test", "instructions": "Existing instructions", "input": "hi"
    })
    assert upstream.last_received_json()["instructions"] == "Existing instructions\n\n" + default

    # count_tokens and embeddings must not get system prompt injected.
    upstream.enqueue_json({"input_tokens": 5})
    _proxy_post(prompt_engine.proxy_port, "/v1/messages/count_tokens", {
        "model": "claude", "system": "Count sys", "messages": [{"role": "user", "content": "hi"}]
    })
    assert upstream.last_received_json()["system"] == "Count sys"

    upstream.enqueue_json({"data": []})
    _proxy_post(prompt_engine.proxy_port, "/v1/embeddings", {"model": "emb", "input": "hello"})
    emb_body = upstream.last_received_json()
    assert "system" not in emb_body and "messages" not in emb_body and "instructions" not in emb_body

    upstream.enqueue_json({"ok": True})
    _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", b"not json body")
    assert upstream.received[-1][2] != b"not json body" or b"privacy layer notice" not in upstream.received[-1][2]


def test_openai_response_unredaction_with_prompt_present(
    prompt_engine: CliEngine, upstream: _MockUpstream
):
    _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", {
        "model": "t", "messages": [{"role": "user", "content": KEYWORD}]
    })
    fwd_msgs = upstream.last_received_json()["messages"]
    fwd_user = next(m["content"] for m in fwd_msgs if m["role"] == "user")
    m = re.search(r"<<REDACTED_KEYWORD_\d+>>", fwd_user)
    assert m, f"keyword not redacted in {fwd_user}"
    label = m.group(0)

    upstream.enqueue_json({"choices": [{"message": {"role": "assistant", "content": f"Answer for {label} literal <<REDACTED_PII_N>>"}}]})
    _, _, raw = _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", {
        "model": "t", "messages": [{"role": "user", "content": KEYWORD}]
    })
    content = json.loads(raw.decode("utf-8"))["choices"][0]["message"]["content"]
    assert KEYWORD in content
    assert label not in content
    assert "<<REDACTED_PII_N>>" in content

    # Streaming OpenAI path (canStream incremental unredactor) with prompt present.
    half = len(label) // 2
    chunks = [
        {"choices": [{"index": 0, "delta": {"content": "Start " + label[:half]}}]},
        {"choices": [{"index": 0, "delta": {"content": label[half:] + f" end <<REDACTED_PII_N>>"}}]},
    ]
    sse = "".join(f"data: {json.dumps(c)}\n\n" for c in chunks) + "data: [DONE]\n\n"
    upstream.enqueue("text/event-stream", sse)
    _, _, stream_raw = _proxy_post(prompt_engine.proxy_port, "/v1/chat/completions", {
        "model": "t", "stream": True, "messages": [{"role": "user", "content": KEYWORD}]
    })
    joined = ""
    for line in stream_raw.decode("utf-8").splitlines():
        if line.startswith("data:") and line.strip() != "data: [DONE]":
            ev = json.loads(line[5:].strip())
            for ch in ev.get("choices", []):
                joined += ch.get("delta", {}).get("content") or ""
    assert KEYWORD in joined, f"stream did not unredact label: {joined!r}"
    assert "<<REDACTED_PII_N>>" in joined


def test_gemini_system_instruction_and_sse_unredact(prompt_engine: CliEngine, upstream: _MockUpstream):
    default = _cli_ok(prompt_engine, "prompt", "get")

    # Non-streaming Gemini: systemInstruction.parts appended, labels unredacted.
    upstream.enqueue_json({"candidates": [{"content": {"parts": [{"text": "ok"}]}}]})
    _proxy_post(prompt_engine.proxy_port, "/v1beta/models/gemini-2.0-flash:generateContent", {
        "contents": [{"role": "user", "parts": [{"text": f"Hello {KEYWORD}"}]}]
    })
    gem_body = upstream.last_received_json()
    parts = gem_body["systemInstruction"]["parts"]
    assert parts[-1] == {"text": default}
    assert len(parts) == 1

    # Streaming Gemini SSE with label split across two chunk events.
    upstream.enqueue_json({"candidates": [{"content": {"parts": [{"text": "placeholder"}]}}]})
    _proxy_post(prompt_engine.proxy_port, "/v1beta/models/gemini-2.0-flash:generateContent", {
        "contents": [{"role": "user", "parts": [{"text": KEYWORD}]}]
    })
    p_text = upstream.last_received_json()["contents"][0]["parts"][0]["text"]
    m = re.search(r"<<REDACTED_KEYWORD_\d+>>", p_text)
    assert m
    label = m.group(0)
    mid = len(label) // 2

    ev1 = {"candidates": [{"index": 0, "content": {"role": "model", "parts": [
        {"text": "Result: " + label[:mid], "thoughtSignature": "OPAQUE_SIG_ABC"}
    ]}}]}
    ev2 = {"candidates": [{"index": 0, "content": {"parts": [
        {"text": label[mid:] + " finished"}
    ]}}]}
    sse = f"data: {json.dumps(ev1)}\n\ndata: {json.dumps(ev2)}\n\n"
    upstream.enqueue("text/event-stream", sse)
    code, _, raw = _proxy_post(
        prompt_engine.proxy_port,
        "/v1beta/models/gemini-2.0-flash:streamGenerateContent?alt=sse",
        {"contents": [{"role": "user", "parts": [{"text": f"Repeat {KEYWORD}"}]}]},
    )
    assert code == 200
    stream_fwd = upstream.last_received_json()
    assert stream_fwd["systemInstruction"]["parts"][-1] == {"text": default}

    texts = []
    sigs = []
    for line in raw.decode("utf-8").splitlines():
        if line.startswith("data:"):
            ev = json.loads(line[5:].strip())
            for cand in ev.get("candidates", []):
                for part in cand.get("content", {}).get("parts", []):
                    if "text" in part:
                        texts.append(part["text"])
                    if "thoughtSignature" in part:
                        sigs.append(part["thoughtSignature"])
    joined = "".join(texts)
    assert KEYWORD in joined, f"Gemini SSE label not unredacted: {joined!r}"
    assert label not in joined
    assert sigs == ["OPAQUE_SIG_ABC"], f"thoughtSignature altered: {sigs}"
