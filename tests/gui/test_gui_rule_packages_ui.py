"""End-to-end GUI tests for the persistent top-tab shell, rule packages, and allowlist."""

from __future__ import annotations

import time

from gui_process import GuiAppProcess
from windows.gui_driver import (
    click,
    click_rules_subtab,
    click_top_tab,
    dismiss_content_dialog,
    get_content_dialog_text,
    get_is_checked,
    get_is_enabled,
    get_text,
    select_package,
    set_text,
)


CLOUD_PKG = "com.agentredactor.packs.cloud-secrets"


def test_gui_top_tabs_shell_and_settings(gui_app: GuiAppProcess) -> None:
    click_top_tab("Rules")
    assert get_is_enabled("NewRuleValueBox") is True

    click_top_tab("AIDetection")
    assert get_is_enabled("UseOpenAISwitch") is True

    click_top_tab("Test")
    assert get_is_enabled("TestRunBtn") is True

    click_top_tab("Activity")
    assert get_is_enabled("ClearStatisticsBtn") is True

    click("SettingsButton")
    assert get_is_enabled("EnableLoggingCheck") is True

    click_top_tab("Proxy")
    assert get_is_enabled("UrlBox") is True


def _ensure_cloud_enabled() -> None:
    select_package(CLOUD_PKG)
    if not get_is_checked(f"PkgEnable_{CLOUD_PKG}"):
        click(f"PkgEnable_{CLOUD_PKG}")
        assert get_is_checked(f"PkgEnable_{CLOUD_PKG}") is True


def test_gui_builtin_package_toggle_and_dry_run(gui_app: GuiAppProcess) -> None:
    _ensure_cloud_enabled()

    click_top_tab("Test")
    sample = "prefix AKIA1234567890ABCDEF suffix"
    set_text("TestInputBox", sample)
    click("TestRunBtn")
    deadline = time.monotonic() + 10
    out = ""
    while time.monotonic() < deadline:
        out = get_text("TestOutputBox")
        if "AKIA" not in out and "<<REDACTED_" in out:
            break
        time.sleep(0.5)
    assert "AKIA1234567890ABCDEF" not in out
    assert "<<REDACTED_" in out

    click_rules_subtab("Packages")
    click(f"PkgEnable_{CLOUD_PKG}")
    assert get_is_checked(f"PkgEnable_{CLOUD_PKG}") is False

    click_top_tab("Test")
    click("TestRunBtn")
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        out = get_text("TestOutputBox")
        if "AKIA1234567890ABCDEF" in out:
            break
        time.sleep(0.5)
    assert "AKIA1234567890ABCDEF" in out

    # Switching mode clears previous results but keeps the typed sample input.
    click("TestMode_Model")
    assert get_text("TestOutputBox") == ""
    assert get_text("TestSummaryText") == ""
    assert get_text("TestInputBox") == sample
    click("TestMode_Rules")

    # Explicit Clear wipes input, output and summary.
    click("TestClearBtn")
    assert get_text("TestInputBox") == ""
    assert get_text("TestOutputBox") == ""


def test_gui_allowlist_add_and_dry_run(gui_app: GuiAppProcess) -> None:
    _ensure_cloud_enabled()

    click_rules_subtab("Allowlist")
    if not get_is_checked("AllowlistMasterToggle"):
        click("AllowlistMasterToggle")
        assert get_is_checked("AllowlistMasterToggle") is True

    keep_value = "AKIA1111222233334444"
    redact_value = "AKIA5555666677778888"
    set_text("AllowlistNewValueBox", keep_value)
    click("AllowlistAddBtn")
    time.sleep(1.5)

    click_top_tab("Test")
    set_text("TestInputBox", f"{keep_value} and {redact_value}")
    click("TestRunBtn")
    deadline = time.monotonic() + 10
    out = ""
    summary = ""
    while time.monotonic() < deadline:
        out = get_text("TestOutputBox")
        summary = get_text("TestSummaryText")
        if keep_value in out and redact_value not in out:
            break
        time.sleep(0.5)
    assert keep_value in out
    assert redact_value not in out
    assert "<<REDACTED_" in out
    assert "(1)" in summary


def test_gui_official_add_builtin_dialog(gui_app: GuiAppProcess) -> None:
    click_top_tab("Rules")
    click_rules_subtab("Packages")
    assert get_is_enabled("AddBuiltinPackagesBtn") is True

    click("AddBuiltinPackagesBtn")
    time.sleep(1.5)
    texts = get_content_dialog_text()
    assert any("Add built-in packages" in t or "Available to add" in t for t in texts), texts

    # "All" filter lists every bundled package; already-installed ones have disabled checkboxes.
    click("BuiltinAddFilterAll")
    time.sleep(0.8)
    for pkg_id in (
        "com.agentredactor.packs.cloud-secrets",
        "com.agentredactor.packs.private-keys-credentials",
        "com.agentredactor.packs.financial-cards-iban",
        "com.agentredactor.packs.government-ids",
    ):
        cb_id = f"BuiltinAddCheck_{pkg_id}"
        assert get_is_enabled(cb_id) is False, cb_id

    dismiss_content_dialog()
    time.sleep(0.5)
    assert get_is_enabled("AddBuiltinPackagesBtn") is True
