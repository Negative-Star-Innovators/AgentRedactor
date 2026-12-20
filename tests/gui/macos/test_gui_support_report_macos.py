from __future__ import annotations

import os
import sys

import pytest

from app_process import MacAppProcess
import gui_driver

pytestmark = [
    pytest.mark.macos_gui,
    pytest.mark.skipif(sys.platform != "darwin", reason="macOS Accessibility GUI test"),
    pytest.mark.skipif(os.environ.get("AGENTREDACTOR_GUI_TEST") != "1",
                       reason="opt-in: set AGENTREDACTOR_GUI_TEST=1"),
]


def test_support_report_preview_and_cancel(app: MacAppProcess) -> None:
    gui_driver.click(app.pid, "support.report")
    gui_driver.wait_until(
        "support report description",
        lambda: gui_driver.exists(app.pid, "supportReport.description"),
        lambda exists: exists,
    )
    assert gui_driver.exists(app.pid, "supportReport.includeLogs")
    from conftest import SOURCE_APP
    is_selfrelease = (SOURCE_APP / "Contents" / "Frameworks" / "velopack_libc_osx.dylib").is_file()
    channel = os.environ.get("AGENTREDACTOR_TEST_CHANNEL", "self-release" if is_selfrelease else "development")
    package = os.environ.get("AGENTREDACTOR_TEST_PACKAGE", "dmg" if is_selfrelease else "development")
    gui_driver.wait_until(
        "report form preview",
        lambda: gui_driver.dump(app.pid),
        lambda text: (
            "Review the logs below" in text
            and f"Channel: {channel}" in text
            and f"Package: {package}" in text
        ),
    )
    gui_driver.click(app.pid, "supportReport.cancel")
    gui_driver.wait_until(
        "support report closed",
        lambda: gui_driver.exists(app.pid, "supportReport.description"),
        lambda exists: not exists,
    )
