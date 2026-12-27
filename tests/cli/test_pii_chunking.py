"""Chunked PII-model inference: window bound + detection-accuracy regression.

The engine decodes long documents in windows ("prepend" chunking): each model
Run sees at most PII_CHUNK_WINDOW = 8,192 tokens — 7,168 owned tokens plus 512
tokens of left context and 512 of right margin, whose labels are discarded.
Context margins fix the seam-accuracy loss of plain slicing (every emitted
token has its full receptive field, ≈ ±1,024 tokens for this model), and the
fixed window bounds the model's memory footprint regardless of request size.

These tests drive the REAL engine through the REAL proxy with a 32,768-token
PII-dense request whose injected entities are known (ground truth in
fixtures/pii_dense_corpus.json) and assert:

1. **Window bound** — every model Run stays within the window (read from the
   engine's `>>RUN seqlen=` log lines). Deterministic guard against the
   chunk-size regression that caused unbounded memory growth (the arena
   ratcheted to the largest Run ever seen).
2. **Detection accuracy vs ground truth** — recall (fraction of injected
   entities redacted) and precision (fraction of redactions that are real
   entities) floors. Tripwire: any change that shifts detection accuracy
   fails here and gets reviewed. The recall floor doubles as the leakage
   guard: an uncaught injected entity is by definition a raw leak.
"""

from __future__ import annotations

import asyncio
import json
import re
import threading
import time
import urllib.request
from pathlib import Path

import pytest

from conftest import CliEngine, ENGINE_EXE, _engine_diagnostics
from config_factory import create_settings
from gui_process import _find_free_port, _wait_for_port
from mock_llm import MockLLM

FIXTURE = Path(__file__).parent / "fixtures" / "pii_dense_corpus.json"
WINDOW = 8192
RECALL_FLOOR = 85.0
PRECISION_FLOOR = 86.0
MAX_RAW_LEAKS = 5
CHUNK_COUNT_BAND = (4, 6)  # expected 5 for the 32,768-token slice


@pytest.fixture(scope="module")
def pii_fixture() -> dict:
    with FIXTURE.open(encoding="utf-8") as f:
        return json.load(f)


class _MockLLMRunner:
    """Runs MockLLM on a background event loop so sync tests can use it."""

    def __init__(self) -> None:
        self.llm: MockLLM | None = None
        self._started = threading.Event()
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)

    def _run(self) -> None:
        async def serve() -> None:
            async with MockLLM() as llm:
                self.llm = llm
                self._started.set()
                while not self._stop.is_set():
                    await asyncio.sleep(0.1)

        asyncio.run(serve())

    def start(self) -> None:
        self._thread.start()
        assert self._started.wait(10), "mock LLM did not start"

    def stop(self) -> None:
        self._stop.set()
        self._thread.join(5)


@pytest.fixture(scope="module")
def mock_upstream() -> MockLLM:
    runner = _MockLLMRunner()
    runner.start()
    yield runner.llm
    runner.stop()


@pytest.fixture(scope="module")
def chunk_engine(tmp_path_factory: pytest.TempPathFactory, mock_upstream: MockLLM) -> CliEngine:
    if not ENGINE_EXE.exists():
        pytest.skip(f"engine exe not built: {ENGINE_EXE}")
    config_dir = tmp_path_factory.mktemp("pii-chunking")
    proxy_port = _find_free_port()
    create_settings(
        data_dir=config_dir,
        upstream_url=mock_upstream.base_url,
        api_key="sk-chunk-test-key",
        proxy_port=proxy_port,
        logging_enabled=True,
        keywords=[],
        regex_patterns=[],
    )
    eng = CliEngine(config_dir, proxy_port)
    eng.start()
    yield eng
    eng.stop()


def _run_cli_without_listener_restart(engine: CliEngine, *args: str) -> None:
    """Rule edits apply without restarting proxy listeners (streams must not drop)."""
    log_path = engine.config_dir / "agent_redactor.log"
    log_offset = log_path.stat().st_size
    result = engine.run_cli(*args)
    assert result.returncode == 0, result.stdout + result.stderr
    time.sleep(0.5)
    with log_path.open("rb") as log_file:
        log_file.seek(log_offset)
        restarted = (
            f"[EngineApp] Started proxy on port {engine.proxy_port}".encode()
            in log_file.read())
    assert not restarted, f"rule edit unexpectedly restarted proxy listener: {' '.join(args)}"
    assert _wait_for_port(engine.proxy_port, timeout=5), (
        "proxy listener stopped after rule edit\n" + _engine_diagnostics(engine.config_dir, engine.process)
    )

def test_chunked_inference_window_and_accuracy(
    chunk_engine: CliEngine, pii_fixture: dict, mock_upstream: MockLLM
) -> None:
    char_end = pii_fixture["slice_char_end"]
    content = pii_fixture["text"][:char_end]
    gt = [g for g in pii_fixture["gt"] if g["end"] <= char_end]

    body = json.dumps({
        "model": "chunk-test",
        "max_tokens": 16,
        "messages": [{"role": "user", "content": content}],
    }).encode("utf-8")
    req = urllib.request.Request(
        f"http://127.0.0.1:{chunk_engine.proxy_port}/v1/chat/completions",
        data=body,
        headers={"Content-Type": "application/json",
                 "Authorization": "Bearer sk-chunk-test-key"},
    )
    with urllib.request.urlopen(req, timeout=300) as resp:
        assert resp.status == 200
        response = resp.read().decode("utf-8", "replace")

    # --- 1. window bound (deterministic chunking regression guard) ---
    log_path = chunk_engine.config_dir / "agent_redactor.log"
    log = log_path.read_text(encoding="utf-8", errors="replace")
    if "Failed to load model" in log:
        pytest.skip("model weights not available on this runner")
    seqlens = [int(m) for m in re.findall(r">>RUN seqlen=(\d+)", log)]
    assert seqlens, "no model Runs logged — the PII model never executed"
    assert max(seqlens) <= WINDOW, (
        f"a model Run exceeded the {WINDOW}-token window: {max(seqlens)}")
    assert CHUNK_COUNT_BAND[0] <= len(seqlens) <= CHUNK_COUNT_BAND[1], (
        f"unexpected chunk count {len(seqlens)}: {seqlens}")

    # --- 2. detection accuracy vs injected ground truth ---
    forwarded = mock_upstream.last_request["messages"][-1]["content"]
    labels = forwarded.count("<<REDACTED_")
    assert labels >= 100, "expected redaction labels in the forwarded body"

    def leaked(g: dict) -> bool:
        original = pii_fixture["text"][g["start"]:g["end"]]
        return original in forwarded

    caught = sum(1 for g in gt if not leaked(g))
    recall = 100.0 * caught / len(gt)
    precision = 100.0 * caught / labels  # every label replaced one span
    assert recall >= RECALL_FLOOR, (
        f"recall {recall:.2f}% below floor ({caught}/{len(gt)} injected entities caught)")
    assert precision >= PRECISION_FLOOR, (
        f"precision {precision:.2f}% below floor ({labels} redactions, {caught} matched GT)")


def test_tokenizer_reference_ids_and_offsets(chunk_engine: CliEngine, mock_upstream: MockLLM):
    sensitive = chunk_engine.run_cli("set", "show-sensitive", "true")
    assert sensitive.returncode == 0, sensitive.stdout + sensitive.stderr
    probe = "é A😀B JohnSmith1234 a+++++b"
    log_path = chunk_engine.config_dir / "agent_redactor.log"
    log_offset = log_path.stat().st_size
    body = json.dumps({
        "model": "tokenizer-reference",
        "max_tokens": 16,
        "messages": [{"role": "user", "content": probe}],
    }).encode("utf-8")
    req = urllib.request.Request(
        f"http://127.0.0.1:{chunk_engine.proxy_port}/v1/chat/completions",
        data=body,
        headers={"Content-Type": "application/json",
                 "Authorization": "Bearer sk-chunk-test-key"},
    )
    with urllib.request.urlopen(req, timeout=60) as resp:
        assert resp.status == 200
        resp.read()
    with log_path.open("rb") as log_file:
        log_file.seek(log_offset)
        log = log_file.read().decode("utf-8", "replace")
    actual = [
        (int(match.group(1)), int(match.group(2)), int(match.group(3)))
        for match in re.finditer(r"id=(\d+) byteStart=(\d+) byteEnd=(\d+)", log)
    ]
    expected = [
        (377, 0, 2), (355, 2, 4), (84083, 4, 8), (33, 8, 9),
        (5928, 9, 14), (79244, 14, 19), (7633, 19, 22), (19, 22, 23),
        (261, 23, 25), (20438, 25, 29), (10, 29, 30), (65, 30, 31),
    ]
    assert actual == expected


def test_anthropic_opaque_fields_preserved_and_siblings_redacted(
    chunk_engine: CliEngine, mock_upstream: MockLLM
) -> None:
    _run_cli_without_listener_restart(chunk_engine, "rules", "add", "Custom rules", "regex", r"sk-[a-z0-9-]+")
    _run_cli_without_listener_restart(chunk_engine, "rules", "add", "Custom rules", "keyword", "Pear")

    signature = "sig-Pear-sk-opaque123-" + "A" * 10000
    redacted_data = "data-Pear-sk-opaque456-" + "B" * 10000
    blocks = [
        {"type": "thinking", "thinking": "Pear sk-plaintext123", "signature": signature},
        {"type": "redacted_thinking", "data": redacted_data,
         "content": "Pear sk-sibling123"},
        {"type": "text", "signature": "Pear sk-wrongparent123",
         "data": "Pear sk-wrongparent456"},
        {"type": "thinking", "data": "Pear sk-wrongkey123"},
        {"type": "redacted_thinking", "signature": "Pear sk-wrongkey456"},
        {"type": "thinking", "signature": {"value": "Pear sk-nested123"}},
    ]

    for path, stream in (
        ("/v1/messages", False),
        ("/v1/messages", True),
        ("/v1/chat/completions", True),
    ):
        body = json.dumps({
            "model": "opaque-field-test",
            "max_tokens": 16,
            "stream": stream,
            "messages": [{"role": "assistant", "content": blocks}],
        }).encode("utf-8")
        req = urllib.request.Request(
            f"http://127.0.0.1:{chunk_engine.proxy_port}{path}",
            data=body,
            headers={"Content-Type": "application/json",
                     "Authorization": "Bearer sk-chunk-test-key"},
        )
        try:
            with urllib.request.urlopen(req, timeout=120) as resp:
                assert resp.status == 200
                resp.read()
        except Exception as error:
            process = chunk_engine.process
            return_code = process.poll() if process else None
            pid = process.pid if process else None
            raise AssertionError(
                f"opaque-field proxy request failed: path={path} stream={stream} "
                f"port={chunk_engine.proxy_port} pid={pid} returncode={return_code}\n"
                + _engine_diagnostics(chunk_engine.config_dir, process)
            ) from error

        forwarded = mock_upstream.last_request["messages"][-1]["content"]
        assert forwarded[0]["signature"] == signature
        assert forwarded[1]["data"] == redacted_data
        assert "Pear" not in forwarded[0]["thinking"]
        assert "sk-plaintext123" not in forwarded[0]["thinking"]
        assert "Pear" not in forwarded[1]["content"]
        assert "sk-sibling123" not in forwarded[1]["content"]

        for block in forwarded[2:]:
            assert "Pear" not in json.dumps(block)
        assert "sk-wrongparent123" not in forwarded[2]["signature"]
        assert "sk-wrongparent456" not in forwarded[2]["data"]
        assert "sk-wrongkey123" not in forwarded[3]["data"]
        assert "sk-wrongkey456" not in forwarded[4]["signature"]
        assert "sk-nested123" not in forwarded[5]["signature"]["value"]
