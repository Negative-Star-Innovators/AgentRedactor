from __future__ import annotations

import os
import time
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


def test_profile_lifecycle_and_close_reopen(app: MacAppProcess) -> None:
    gui_driver.click(app.pid, "profiles.add")
    gui_driver.wait_until("profile added", lambda: app.api("GET", "/profiles"),
                          lambda profiles: len(profiles) == 2)
    time.sleep(1.0)
    deadline = time.monotonic() + 30
    last_error = None
    attempt = 0
    confirmed = False
    click_error = None
    while time.monotonic() < deadline:
        try:
            if attempt % 2 == 0:
                gui_driver.click(app.pid, "profiles.remove")
            else:
                gui_driver.click_mouse(app.pid, "profiles.remove")
            click_error = None
        except RuntimeError as exc:
            click_error = exc
        attempt += 1
        try:
            gui_driver.click_title(app.pid, "Remove Profile", retry_window=1.0)
            confirmed = True
            break
        except RuntimeError as exc:
            last_error = exc
    if not confirmed:
        raise AssertionError(
            f"Remove Profile confirmation never appeared after {attempt} attempts: "
            f"lastClickError={click_error} lastTitleError={last_error}\n"
            + gui_driver.dump(app.pid))
    gui_driver.wait_until("profile removed", lambda: app.api("GET", "/profiles"),
                          lambda profiles: len(profiles) == 1)

    gui_driver.close_window(app.pid)
    gui_driver.wait_until("window hidden", lambda: gui_driver.window_count(app.pid),
                          lambda count: count == 0)
    assert gui_driver.auth_count() == 0
    app.reopen()
    gui_driver.wait_window(app.pid)
    assert gui_driver.window_count(app.pid) > 0
