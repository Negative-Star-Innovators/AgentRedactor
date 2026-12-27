"""pytest fixtures for the agentredactor.exe CLI tests.

Unlike the GUI tests (which use the real %APPDATA% dirs), the CLI tests run
the engine against an isolated config dir via AGENTREDACTOR_CONFIG_DIR and
drive `agentredactor <subcommand>` as a subprocess, capturing its stdout —
the same way a script or AI agent would.
"""

from __future__ import annotations

import json
import os
import platform
import subprocess
import sys
import time
from collections.abc import Iterator
from pathlib import Path

import pytest

# Allow importing shared test utilities from tests/ and tests/gui/
_tests_root = Path(__file__).resolve().parent.parent
_gui_dir = _tests_root / "gui"
for _p in (str(_tests_root), str(_gui_dir)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

from config_factory import create_settings  # noqa: E402
from gui_process import _find_free_port, _kill_existing_agent_redactor, _wait_for_port  # noqa: E402

PROJECT_ROOT = _tests_root.parent
if sys.platform == "win32":
    _BUILD_PLATFORM = "ARM64" if platform.machine().upper() == "ARM64" else "x64"
    _DEFAULT_ENGINE = (
        PROJECT_ROOT / "windows" / "build" / _BUILD_PLATFORM / "Release" / "agentredactor.exe"
    )
else:
    _DEFAULT_ENGINE = PROJECT_ROOT / "linux" / "build" / "engine" / "agentredactor"
# AGENTREDACTOR_ENGINE_BIN overrides the default build-tree location.
ENGINE_EXE = Path(os.environ.get("AGENTREDACTOR_ENGINE_BIN") or _DEFAULT_ENGINE)

TEST_API_KEY = "sk-cli-test-key"


def _engine_diagnostics(config_dir: Path, process=None) -> str:
    """Failure context for a control.json wait: engine liveness, config dir
    contents, and the engine log tail. The log names the exact startup stage
    (model load, control API, ...) that never finished — without it a CI
    failure here is just a timeout with no clue."""
    lines = []
    if process is not None:
        rc = process.poll()
        lines.append(f"engine alive: {rc is None} (rc={rc})")
    try:
        entries = sorted(p.name for p in config_dir.iterdir())
    except (FileNotFoundError, NotADirectoryError):
        entries = []
    lines.append(f"config dir contents: {entries}")
    log = config_dir / "agent_redactor.log"
    if log.exists():
        try:
            tail = log.read_text(encoding="utf-8", errors="replace").splitlines()[-30:]
            lines.append("engine log tail:\n" + "\n".join(tail))
        except OSError as exc:
            lines.append(f"engine log unreadable: {exc}")
    else:
        lines.append("engine log: absent (initialize logging writes it before everything else)")
    if sys.platform == "darwin" and process and process.poll() is not None:
        reports_dir = Path.home() / "Library" / "Logs" / "DiagnosticReports"
        reports = sorted(
            reports_dir.glob("agentredactor*.ips"),
            key=lambda path: path.stat().st_mtime,
            reverse=True) if reports_dir.is_dir() else []
        for report in reports:
            if time.time() - report.stat().st_mtime > 900:
                continue
            lines.append(f"macOS crash report: {report}")
            lines.append(report.read_text(encoding="utf-8", errors="replace")[-20000:])
            break
    return "\n".join(lines)


def _wait_for_control_json(config_dir: Path, timeout: float = 180.0, process=None) -> None:
    deadline = time.monotonic() + timeout
    path = config_dir / "control.json"
    while time.monotonic() < deadline:
        if path.exists() and path.stat().st_size > 0:
            return
        if process is not None and process.poll() is not None:
            # The engine died early: no point waiting out the timeout. The
            # caller turns this into a precise "exited with rc=N" error.
            raise RuntimeError(
                f"engine exited rc={process.poll()} before writing control.json\n"
                + _engine_diagnostics(config_dir, process)
            )
        time.sleep(0.1)
    raise RuntimeError(
        f"control.json did not appear in {config_dir} within {timeout}s\n"
        + _engine_diagnostics(config_dir, process)
    )


class CliEngine:
    """Manages a standalone agentredactor.exe engine for CLI tests."""

    def __init__(self, config_dir: Path, proxy_port: int) -> None:
        self.config_dir = config_dir
        self.proxy_port = proxy_port
        self.process: subprocess.Popen | None = None

    def _env(self) -> dict[str, str]:
        env = dict(os.environ)
        env["AGENTREDACTOR_CONFIG_DIR"] = str(self.config_dir)
        # Cancel-equivalent test hook: the Windows Hello prompt never shows
        # and can never verify. This keeps gated commands deterministic on any
        # machine (CI included) — it grants nothing, exactly like a user
        # pressing cancel. The invariant is asserted by
        # test_hello_suppress_prompt_flag_never_grants_access.
        env["AGENTREDACTOR_HELLO_SUPPRESS_PROMPT"] = "1"
        # Shorten the Windows Hello prompt watchdog so any non-suppressed
        # consent path also fails fast instead of hanging 60 s per call.
        env["AGENTREDACTOR_HELLO_TIMEOUT_MS"] = "1000"
        return env

    def start(self) -> None:
        _kill_existing_agent_redactor()
        # Drop any stale control.json so the wait below cannot return on a
        # previous engine's file (the token would not match the new engine).
        stale = self.config_dir / "control.json"
        if stale.exists():
            stale.unlink()
        creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
        self.process = subprocess.Popen(
            [str(ENGINE_EXE)],
            env=self._env(),
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            creationflags=creationflags,
        )
        _wait_for_control_json(self.config_dir, timeout=180.0, process=self.process)
        if not _wait_for_port(self.proxy_port, timeout=90.0):
            self.stop()
            raise RuntimeError(
                f"engine did not start listening on port {self.proxy_port}\n"
                + _engine_diagnostics(self.config_dir, self.process)
            )

    def run_cli(self, *args: str, input: str | None = None) -> subprocess.CompletedProcess:
        # stdin=DEVNULL by default: no interactive console, so a locked engine
        # must reject commands instead of prompting (and hanging the test).
        # Pass input= to pipe a typed master password (Linux password mode).
        kwargs: dict = {}
        if input is None:
            kwargs["stdin"] = subprocess.DEVNULL
        else:
            kwargs["input"] = input
        return subprocess.run(
            [str(ENGINE_EXE), *args],
            env=self._env(),
            capture_output=True,
            text=True,
            timeout=30,
            **kwargs,
        )

    def stop(self) -> None:
        try:
            if self.process and self.process.poll() is None:
                self.process.terminate()
                try:
                    self.process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    self.process.kill()
                    try:
                        self.process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        pass
        finally:
            self.process = None
            _kill_existing_agent_redactor()

    def strip_protection(self) -> None:
        """Turn Windows-Hello protection off for the test without passing the
        consent: `password disable` now demands a real Windows Hello
        verification (the engine enforces it), which the harness cannot
        provide, so tests remove the master_password block from settings.json
        and restart the engine."""
        self.stop()
        settings_path = self.config_dir / "settings.json"
        data = json.loads(settings_path.read_text(encoding="utf-8"))
        data.pop("master_password", None)
        data.pop("custom_packages", None)
        data.pop("builtin_customizations", None)
        for pr in data.get("profiles", []):
            if isinstance(pr, dict):
                for k in ("allowlist", "keywords", "regex_patterns"):
                    if isinstance(pr.get(k), dict) and "_enc" in pr[k]:
                        pr.pop(k, None)
        settings_path.write_text(json.dumps(data, indent=2), encoding="utf-8")
        self.start()


@pytest.fixture(scope="module")
def engine(tmp_path_factory: pytest.TempPathFactory) -> Iterator[CliEngine]:
    """A running engine with one seeded profile, shared by the module's tests."""
    if not ENGINE_EXE.exists():
        pytest.skip(f"engine exe not built: {ENGINE_EXE}")
    config_dir = tmp_path_factory.mktemp("cli-config")
    proxy_port = _find_free_port()
    create_settings(
        data_dir=config_dir,
        upstream_url="http://127.0.0.1:9",  # unreachable on purpose; no traffic sent
        api_key=TEST_API_KEY,
        proxy_port=proxy_port,
        logging_enabled=True,
        keywords=[],
        regex_patterns=[],
    )
    eng = CliEngine(config_dir, proxy_port)
    eng.start()
    yield eng
    eng.stop()
