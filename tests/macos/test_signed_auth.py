from __future__ import annotations

import os
import subprocess
import sys
import time
from pathlib import Path

import pytest

MAC_GUI = Path(__file__).parent.parent / "gui" / "macos"
if str(MAC_GUI) not in sys.path:
    sys.path.insert(0, str(MAC_GUI))

from app_process import MacAppProcess
import gui_driver

pytestmark = [
    pytest.mark.macos_gui,
    pytest.mark.skipif(sys.platform != "darwin", reason="macOS signed authentication E2E"),
    pytest.mark.skipif(os.environ.get("AGENTREDACTOR_SIGNED_AUTH_TEST") != "1",
                       reason="opt-in signed release authentication test"),
]


def wait_unlocked(app: MacAppProcess, unlocked: bool) -> None:
    gui_driver.wait_until(
        f"engine unlocked={unlocked}",
        lambda: app.api("GET", "/status"),
        lambda status: status.get("unlocked") is unlocked)


def authenticate(app: MacAppProcess) -> None:
    password = os.environ.get("AGENTREDACTOR_TEST_MAC_PASSWORD")
    if not password:
        raise RuntimeError("AGENTREDACTOR_TEST_MAC_PASSWORD is required")
    try:
        gui_driver.activate(app.pid)
    except Exception:
        pass
    deadline = time.monotonic() + 45.0
    while time.monotonic() < deadline:
        if gui_driver.auth_count() > 0:
            gui_driver.submit_auth(password)
            gui_driver.wait_until("authentication completed", gui_driver.auth_count,
                                  lambda count: count == 0)
            return
        try:
            if gui_driver.exists(app.pid, "settings.master-password.unlock"):
                gui_driver.click(app.pid, "settings.master-password.unlock")
                time.sleep(2.0)
        except Exception:
            pass
        time.sleep(0.5)
    raise AssertionError(
        "Apple authentication did not appear; UI hierarchy:\n"
        + gui_driver.dump(app.pid))


def open_settings(app: MacAppProcess) -> None:
    text = gui_driver.dump(app.pid)
    if "settings.master-password.enable" in text or "settings.master-password.disable" in text:
        return
    gui_driver.click(app.pid, "settings.open")
    gui_driver.wait_until(
        "settings master-password control ready", lambda: gui_driver.dump(app.pid),
        lambda dump: "settings.master-password.enable" in dump or "settings.master-password.disable" in dump)
    time.sleep(0.5)


def dismiss_first_launch_login_prompt(app: MacAppProcess) -> None:
    gui_driver.wait_until(
        "first-launch login sheet", lambda: gui_driver.dump(app.pid),
        lambda text: "No, Don’t Ask Again" in text)
    gui_driver.click_title(app.pid, "No, Don’t Ask Again")
    gui_driver.wait_until(
        "login prompt dismissed", lambda: gui_driver.dump(app.pid),
        lambda text: "AXSheet" not in text)
    time.sleep(0.3)


def dismiss_first_launch_login_prompt_if_present(app: MacAppProcess, timeout: float = 6.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if "No, Don’t Ask Again" in gui_driver.dump(app.pid):
            dismiss_first_launch_login_prompt(app)
            return True
        time.sleep(0.25)
    return False


def test_signed_password_lifecycle(tmp_path: Path) -> None:
    app_path = Path(os.environ.get("AGENTREDACTOR_APP", ""))
    if not app_path.is_dir():
        pytest.fail("AGENTREDACTOR_APP must point to the signed app under test")
    subprocess.run(["bash", str(MAC_GUI / "AccessibilityHelper" / "build.sh")],
                   check=True, capture_output=True, timeout=120)

    config_dir = Path(os.environ.get("AGENTREDACTOR_TEST_CONFIG_DIR",
                                     str(tmp_path / "config")))
    app = MacAppProcess(app_path, config_dir)
    try:
        app.start()
        app.wait_for_engine()
        gui_driver.wait_window(app.pid)
        dismiss_first_launch_login_prompt_if_present(app)
        open_settings(app)
        gui_driver.click(app.pid, "settings.master-password.enable")
        try:
            gui_driver.wait_until(
                "protection enabled",
                lambda: app.api("GET", "/settings"),
                lambda settings: settings.get("masterPasswordEnabled") is True)
        except AssertionError as error:
            raise AssertionError(
                "protection was not enabled; UI hierarchy:\n" + gui_driver.dump(app.pid)) from error
        wait_unlocked(app, True)
        assert gui_driver.auth_count() == 0

        for _ in range(3):
            gui_driver.close_window(app.pid)
            try:
                gui_driver.wait_until("window hidden", lambda: gui_driver.window_count(app.pid),
                                      lambda count: count == 0, timeout=15)
                break
            except AssertionError:
                continue
        else:
            raise AssertionError(
                "timed out waiting for window hidden; UI hierarchy:\n" + gui_driver.dump(app.pid))
        wait_unlocked(app, False)
        assert gui_driver.auth_count() == 0
        app.reopen()
        gui_driver.wait_window(app.pid)
        authenticate(app)
        wait_unlocked(app, True)

        app.stop()
        app = MacAppProcess(app_path, config_dir)
        app.start()
        app.wait_for_engine()
        gui_driver.wait_window(app.pid)
        dismiss_first_launch_login_prompt_if_present(app)
        authenticate(app)
        wait_unlocked(app, True)

        open_settings(app)
        gui_driver.click(app.pid, "settings.master-password.disable")
        authenticate(app)
        gui_driver.wait_until(
            "protection disabled",
            lambda: app.api("GET", "/settings"),
            lambda settings: settings.get("masterPasswordEnabled") is False)
    finally:
        if gui_driver.auth_count() > 0:
            gui_driver.cancel_auth()
        app.stop()
