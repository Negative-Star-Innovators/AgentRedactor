from __future__ import annotations

from collections.abc import AsyncIterator
import asyncio
import json
import os
import platform
import shutil
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import re
import subprocess
import time

import aiohttp
import pytest
import pytest_asyncio
from aiohttp import web

from config_factory import create_settings
from gui_process import GuiAppProcess
from mock_llm import MockLLM
from windows.gui_driver import (
    click,
    dismiss_content_dialog,
    get_content_dialog_text,
    get_debug_log_text,
    get_is_checked,
    get_is_enabled,
    quit_app,
    set_text,
    wait_until,
)


EXPECTED_CHANNEL = os.environ.get("AGENTREDACTOR_TEST_CHANNEL") or "development"
EXPECTED_PACKAGE = os.environ.get("AGENTREDACTOR_TEST_PACKAGE") or "development"
EXPECTED_ARCH = os.environ.get("AGENTREDACTOR_TEST_ARCH") or (
    "arm64" if platform.machine().upper() in ("ARM64", "AARCH64") else "x64"
)


class MockSupportServer:
    """Local stand-in for the support endpoint.

    Deliberately stdlib ThreadingHTTPServer on a dedicated thread, NOT an
    aiohttp app on the pytest event loop: the ARM64 GUI runner is a
    3-core x64-emulated box also running the engine's PII model, and a
    starved asyncio loop intermittently fails accept() ('Accept failed on
    a socket'), after which the client gets 'could not be reached' and the
    whole leg burns a 300s blind wait. A threaded server accepts
    independently of the test's scheduling.
    """

    def __init__(self) -> None:
        self.reports: list[dict] = []
        self.responses = 0
        self.url = ""
        self.delay = 0.0
        self.fail_next = False
        self._httpd: ThreadingHTTPServer | None = None
        self._thread: threading.Thread | None = None

    async def start(self) -> None:
        server = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, *args):  # keep CI output clean
                pass

            def do_GET(self):
                # The app's WarmUp() probes /health on dialog open.
                payload = b"{}"
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                self.wfile.write(payload)

            def do_POST(self):
                length = int(self.headers.get("Content-Length", 0))
                body = self.rfile.read(length)
                try:
                    server.reports.append(json.loads(body))
                except Exception:
                    pass
                if server.delay:
                    time.sleep(server.delay)
                if server.fail_next:
                    server.fail_next = False
                    payload = b'{"error": "test failure"}'
                    status = 503
                else:
                    payload = b'{"reference": "AR-0123456789ABCDEF"}'
                    status = 201
                server.responses += 1
                self.send_response(status)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                self.wfile.write(payload)

        self._httpd = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self._httpd.daemon_threads = True
        self.url = f"http://127.0.0.1:{self._httpd.server_address[1]}/support/report"
        self._thread = threading.Thread(
            target=self._httpd.serve_forever, kwargs={"poll_interval": 0.1}, daemon=True
        )
        self._thread.start()

    async def stop(self) -> None:
        if self._httpd:
            self._httpd.shutdown()
            self._httpd.server_close()
            self._httpd = None


@pytest_asyncio.fixture
async def support_server() -> AsyncIterator[MockSupportServer]:
    server = MockSupportServer()
    await server.start()
    yield server
    await server.stop()


@pytest_asyncio.fixture
async def support_gui_app(
    user_data_backup,
    proxy_port: int,
    mock_llm: MockLLM,
    support_server: MockSupportServer,
) -> AsyncIterator[GuiAppProcess]:
    config_dir = Path(os.environ.get("AGENTREDACTOR_CONFIG_DIR", str(user_data_backup)))
    create_settings(
        data_dir=config_dir,
        upstream_url=mock_llm.base_url,
        api_key="test-api-key",
        proxy_port=proxy_port,
        logging_enabled=True,
        keywords=[],
        regex_patterns=[],
    )
    if language := os.environ.get("AGENTREDACTOR_TEST_LANGUAGE"):
        settings_path = config_dir / "settings.json"
        settings = json.loads(settings_path.read_text(encoding="utf-8"))
        settings["app_language"] = language
        settings_path.write_text(json.dumps(settings, indent=2), encoding="utf-8")

    if os.environ.get("AGENTREDACTOR_TEST_CHANNEL") == "self-release":
        local_data = Path(os.environ["LOCALAPPDATA"]) / "AgentRedactor"
        backed_up_weights = local_data.with_name("AgentRedactor.gui_test_backup") / "models" / "onnx" / "model_quantized.onnx_data"
        project_weights = Path(__file__).resolve().parents[2] / "windows" / "models" / "onnx" / "model_quantized.onnx_data"
        source = backed_up_weights if backed_up_weights.is_file() else project_weights
        if not source.is_file():
            pytest.skip("Self-release GUI test requires existing local model weights")
        destination = local_data / "models" / "onnx" / source.name
        destination.parent.mkdir(parents=True, exist_ok=True)
        if not destination.exists():
            try:
                os.link(source, destination)
            except OSError:
                shutil.copyfile(source, destination)

    app = GuiAppProcess(proxy_port=proxy_port, support_url=support_server.url)
    app.start()
    try:
        yield app
    finally:
        app.stop()
        try:
            quit_app()
        except Exception:
            pass


# The report tests submit through the GUI's synchronous support POST. On the
# free ARM64 Windows runner (several times slower than x64, 20+ minutes into
# the suite) a healthy submission still takes minutes: the full-bundle test
# waited ~85-90 s even when it passed, and crossed the 90 s ceiling on two
# independent runners after CI speedups shifted suite timing. Generous
# ceiling; real hangs still fail, just later.
async def wait_for_report(server: MockSupportServer, timeout: float = 300.0, count: int = 1) -> None:
    deadline = time.monotonic() + timeout
    last_dialog_poll = 0.0
    while server.responses < count:
        if time.monotonic() >= deadline:
            # Diagnostics for a genuine stall: what the dialog still shows,
            # and the app's [SupportReport] stage timings (Submit logs each
            # WinHTTP stage with elapsed ms).
            log_tail = "\n".join(
                line for line in get_debug_log_text().splitlines() if "[SupportReport]" in line
            )[-3000:]
            raise AssertionError(
                "timed out waiting for support response; "
                f"dialog now shows: {dialog_text()!r}; "
                f"support log tail:\n{log_tail}"
            )
        # Fail fast when the dialog already surfaced a submission error
        # ("Report not sent: ..."): the product handled the failure
        # correctly, and waiting out the timeout would hide the real
        # message behind a meaningless 300s wait. This was the actual
        # failure mode behind the "ARM64 hang": the aiohttp mock server's
        # accept loop hiccuped under CPU starvation, the POST failed fast
        # with "could not be reached", and the blind wait burned the leg.
        if time.monotonic() - last_dialog_poll > 5.0:
            last_dialog_poll = time.monotonic()
            text = dialog_text()
            if "Report not sent" in text:
                raise AssertionError(
                    f"submission failed before the mock server responded; dialog shows: {text!r}"
                )
        await asyncio.sleep(0.25)


async def wait_for_dialog_state(predicate, description: str, timeout: float = 10.0) -> None:
    deadline = time.monotonic() + timeout
    while not predicate(dialog_text()):
        if time.monotonic() >= deadline:
            raise AssertionError(f"timed out waiting for {description}: {dialog_text()!r}")
        await asyncio.sleep(0.1)


def dialog_text() -> str:
    return "\n".join(get_content_dialog_text())


def read_clipboard() -> str:
    return subprocess.check_output(
        ["powershell.exe", "-NoProfile", "-Command", "Get-Clipboard"],
        text=True,
    ).strip()


async def send_proxy_traffic(client: aiohttp.ClientSession, proxy_port: int, count: int) -> None:
    for _ in range(count):
        async with client.post(
            f"http://127.0.0.1:{proxy_port}/v1/chat/completions",
            json={"model": "test-model", "messages": [{"role": "user", "content": "report log probe"}]},
            headers={"Authorization": "Bearer client-test-key"},
            timeout=aiohttp.ClientTimeout(total=60),
        ) as response:
            assert response.status == 200
            await response.read()


@pytest.mark.asyncio
async def test_support_report_requires_description_and_sends_reviewed_logs(
    support_gui_app: GuiAppProcess,
    support_server: MockSupportServer,
    client: aiohttp.ClientSession,
    proxy_port: int,
) -> None:
    await send_proxy_traffic(client, proxy_port, count=2)
    click("ReportProblemButton")
    wait_until(
        "support report dialog with default logs",
        dialog_text,
        lambda text: "Information that will be sent" in text and "log entries shown below" in text,
    )
    assert "Include logs" in dialog_text()
    assert "What went wrong? (required)" in dialog_text()
    assert "Review the logs below. If anything looks sensitive, deselect Include logs." in dialog_text()
    assert "Uncheck an entry" not in dialog_text()
    assert "[Upstream] Request:" in dialog_text()
    assert get_is_checked("SupportReportIncludeLogs") is True
    assert get_is_enabled("PrimaryButton") is False

    set_text("SupportReportDescription", "Invalid email must not submit anything")
    assert get_is_enabled("PrimaryButton") is True
    set_text("SupportReportEmail", "not-an-email")
    click("PrimaryButton")
    wait_until("email validation", dialog_text, lambda text: "Enter a valid email address" in text)
    assert support_server.reports == []
    set_text("SupportReportEmail", "")
    set_text("SupportReportDescription", "Cancel must not submit anything")
    dismiss_content_dialog()
    wait_until(
        "support report closed",
        dialog_text,
        lambda text: "Information that will be sent" not in text,
    )
    assert support_server.reports == []

    click("ReportProblemButton")
    wait_until("logs loaded by default", dialog_text, lambda text: "log entries shown below" in text)
    assert get_is_checked("SupportReportIncludeLogs") is True
    assert get_is_enabled("PrimaryButton") is False
    match = re.search(r"(\d+) log entries shown below", dialog_text())
    assert match is not None
    total_diagnostics = int(match.group(1))
    assert total_diagnostics >= 2
    assert (
        dialog_text().count("] [current] ") + dialog_text().count("] [previous] ")
        == total_diagnostics
    )

    set_text("SupportReportEmail", "person@example.com")
    set_text("SupportReportDescription", "The proxy listener failed during this test.")
    support_server.delay = 1.0
    click("PrimaryButton")
    await wait_for_dialog_state(
        lambda text: (
            # Sending view (form hidden) when the submission is slow
            # enough to observe...
            ("Sending your report" in text and "Information that will be sent" not in text)
            # ...or a terminal state: with the threaded mock server the
            # whole POST can complete before the first (emulated, slow)
            # FlaUI poll observes the intermediate view.
            or "Reference:" in text
            or "Report not sent" in text
        ),
        "sending or terminal view",
    )
    await wait_for_report(support_server)
    wait_until("reference confirmation", dialog_text, lambda text: "Reference: AR-0123456789ABCDEF" in text)
    assert not dialog_text().startswith("Report a problem")
    assert "Information that will be sent" not in dialog_text()
    assert get_is_enabled("SupportReportCopyReference") is True
    assert get_is_enabled("CloseButton") is True
    click("SupportReportCopyReference")
    assert read_clipboard() == "AR-0123456789ABCDEF"

    report = support_server.reports[0]
    assert report["schemaVersion"] == 1
    assert report["description"] == "The proxy listener failed during this test."
    assert report["email"] == "person@example.com"
    assert report["build"]["os"] == "windows"
    assert report["build"]["arch"] == EXPECTED_ARCH
    assert report["build"]["channel"] == EXPECTED_CHANNEL
    assert report["build"]["package"] == EXPECTED_PACKAGE
    assert len(report["logs"]) == total_diagnostics
    assert all(entry["sensitivity"] == "shareable" for entry in report["logs"])
    assert all(set(entry) == {"id", "timestamp", "session", "summary", "details", "sensitivity"} for entry in report["logs"])
    assert all("profileAlias" not in entry and "body" not in entry for entry in report["logs"])
    assert "Bearer <REDACTED>" in json.dumps(report["logs"])
    assert "test-api-key" not in json.dumps(report["logs"])
    click("CloseButton")
    wait_until("done closes confirmation", dialog_text, lambda text: "Information that will be sent" not in text)
    click("ReportProblemButton")
    wait_until("new report form", dialog_text, lambda text: "Information that will be sent" in text)
    assert dialog_text().startswith("Report a problem")
    assert "AR-0123456789ABCDEF" not in dialog_text()
    dismiss_content_dialog()


@pytest.mark.asyncio
async def test_support_report_deselect_logs_sends_description_only(
    support_gui_app: GuiAppProcess,
    support_server: MockSupportServer,
    client: aiohttp.ClientSession,
    proxy_port: int,
) -> None:
    await send_proxy_traffic(client, proxy_port, count=1)
    click("ReportProblemButton")
    wait_until(
        "support report dialog with default logs",
        dialog_text,
        lambda text: "Information that will be sent" in text and "log entries shown below" in text,
    )
    assert get_is_checked("SupportReportIncludeLogs") is True
    assert get_is_enabled("PrimaryButton") is False
    click("SupportReportIncludeLogs")
    assert get_is_checked("SupportReportIncludeLogs") is False
    assert get_is_enabled("PrimaryButton") is False

    set_text("SupportReportDescription", "Send without any logs please")
    assert get_is_enabled("PrimaryButton") is True
    support_server.fail_next = True
    click("PrimaryButton")
    await wait_for_report(support_server)
    wait_until("submission failure", dialog_text, lambda text: "Report not sent: test failure" in text)
    assert dialog_text().startswith("Report a problem")
    assert "Information that will be sent" in dialog_text()
    assert get_is_enabled("PrimaryButton") is True
    click("PrimaryButton")
    await wait_for_report(support_server, count=2)
    wait_until(
        "support contact confirmation",
        dialog_text,
        lambda text: "support@negativestarinnovators.com" in text and "Reference: AR-0123456789ABCDEF" in text,
    )

    assert not dialog_text().startswith("Report a problem")
    assert "Information that will be sent" not in dialog_text()
    assert get_is_enabled("SupportReportCopyReference") is True
    assert get_is_enabled("CloseButton") is True
    click("SupportReportCopyReference")
    assert read_clipboard() == "AR-0123456789ABCDEF"
    report = support_server.reports[-1]
    assert report["description"] == "Send without any logs please"
    assert "email" not in report
    assert report["logs"] == []
    dismiss_content_dialog()
