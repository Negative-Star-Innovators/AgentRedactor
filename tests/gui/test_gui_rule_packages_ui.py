"""End-to-end GUI tests for the persistent top-tab shell, rule packages, and allowlist."""

from __future__ import annotations

import platform
import subprocess
import time
from pathlib import Path

from gui_process import GuiAppProcess
from windows.gui_driver import (
    click,
    click_rules_subtab,
    click_top_tab,
    dismiss_content_dialog,
    get_bounds,
    get_content_dialog_text,
    get_is_checked,
    get_is_enabled,
    get_text,
    select_package,
    set_text,
    wait_until,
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

_PROJECT_ROOT = Path(__file__).resolve().parent.parent.parent
_ENGINE_EXE = _PROJECT_ROOT / "windows" / "build" / (
    "ARM64" if platform.machine().upper() == "ARM64" else "x64"
) / "Release" / "agentredactor.exe"


def _run_cli(*args: str) -> subprocess.CompletedProcess:
    return subprocess.run([str(_ENGINE_EXE), *args], capture_output=True, text=True, timeout=30)


def _rules_page_is_mirrored() -> bool:
    try:
        pkgs_l = get_bounds("RulesSubTab_Packages")[0]
        allow_l = get_bounds("RulesSubTab_Allowlist")[0]
        scope_l = get_bounds("ScopeText")[0]
        list_l = get_bounds("PkgListCardBorder")[0]
        detail_l = get_bounds("RulesSectionTitle")[0]
        return pkgs_l > allow_l and scope_l < pkgs_l and list_l > detail_l
    except Exception:
        return False


def _rules_page_is_ltr() -> bool:
    try:
        pkgs_l = get_bounds("RulesSubTab_Packages")[0]
        allow_l = get_bounds("RulesSubTab_Allowlist")[0]
        scope_l = get_bounds("ScopeText")[0]
        list_l = get_bounds("PkgListCardBorder")[0]
        detail_l = get_bounds("RulesSectionTitle")[0]
        return pkgs_l < allow_l and scope_l > pkgs_l and list_l < detail_l
    except Exception:
        return False


def test_gui_rtl_language_switch_in_session(gui_app: GuiAppProcess) -> None:
    assert _run_cli("set", "app-language", "en").returncode == 0
    click_top_tab("Rules")
    click_rules_subtab("Packages")
    wait_until("English LTR Rules layout", _rules_page_is_ltr, lambda v: v, timeout=20)
    assert get_bounds("TopTab_Proxy")[0] < get_bounds("SettingsButton")[0]
    assert get_text("TestTabText") == "Test"

    try:
        r = _run_cli("set", "app-language", "ar")
        assert r.returncode == 0, r.stdout + r.stderr
        # Embedded RulesPage must mirror in-session without switching tabs.
        wait_until("Arabic RTL Rules layout", _rules_page_is_mirrored, lambda v: v, timeout=25)
        assert get_bounds("TopTab_Proxy")[0] > get_bounds("SettingsButton")[0]
        assert get_bounds("ProfileList")[0] > get_bounds("PackageSearchBox")[0]

        # Footer 2x2 buttons keep spacing (no touching/overlap) in RTL.
        new_b = get_bounds("NewPackageBtn")
        builtin_b = get_bounds("AddBuiltinPackagesBtn")
        assert new_b[0] - (builtin_b[0] + builtin_b[2]) >= 4, (builtin_b, new_b)

        # Allowlist sub-tab columns mirror too.
        click_rules_subtab("Allowlist")
        time.sleep(0.4)
        allow_val = get_bounds("AllowlistNewValueBox")
        allow_name = get_bounds("AllowlistNewNameBox")
        assert allow_val[0] > allow_name[0], (allow_val, allow_name)
        click_rules_subtab("Packages")
        time.sleep(0.4)

        # Localized Test tab and mode strings (sourced from existing translations).
        assert get_text("TestTabText") == "اختبار"
        click_top_tab("Test")
        assert get_text("TestMode_Rules") == "القواعد فقط"
        assert get_text("TestMode_Model") == "النموذج فقط"
        assert get_text("TestMode_All") == "القواعد + النموذج"
        click_top_tab("Rules")
        click_rules_subtab("Packages")

        # ContentDialogs open and close cleanly in RTL.
        select_package("user.custom.default")
        click("NewPackageBtn")

        def _dialog_open() -> bool:
            try:
                return get_bounds("PackageNameDialogBox")[2] > 50
            except Exception:
                return False

        wait_until("New package dialog shown in Arabic", _dialog_open, lambda v: v, timeout=10)
        dismiss_content_dialog()
        time.sleep(0.5)

        r = _run_cli("set", "app-language", "en")
        assert r.returncode == 0, r.stdout + r.stderr
        wait_until("Rules back to LTR after Arabic without tab switch", _rules_page_is_ltr, lambda v: v, timeout=25)
        assert get_bounds("TopTab_Proxy")[0] < get_bounds("SettingsButton")[0]
        assert get_text("TestTabText") == "Test"
    finally:
        _run_cli("set", "app-language", "en")
