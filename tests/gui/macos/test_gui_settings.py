from __future__ import annotations

import os
import sys
import time

import pytest

from app_process import MacAppProcess
import gui_driver

pytestmark = [
    pytest.mark.macos_gui,
    pytest.mark.skipif(sys.platform != "darwin", reason="macOS Accessibility GUI test"),
    pytest.mark.skipif(os.environ.get("AGENTREDACTOR_GUI_TEST") != "1",
                       reason="opt-in: set AGENTREDACTOR_GUI_TEST=1"),
]

CUSTOM_PKG = "user.custom.default"


def selected_profile(app: MacAppProcess) -> dict:
    return app.api("GET", "/profiles")[0]


def package_rules(app: MacAppProcess, pkg: str = CUSTOM_PKG) -> list[dict]:
    pid = selected_profile(app)["id"]
    return app.api("GET", f"/packages/{pkg}?profile={pid}").get("rules", [])


def test_keyword_and_regex_rules(app: MacAppProcess) -> None:
    gui_driver.click(app.pid, "tab.rules")
    gui_driver.click(app.pid, f"packages.row.{CUSTOM_PKG}")
    if not gui_driver.exists(app.pid, "rules.new.value"):
        gui_driver.click(app.pid, "rules.new.toggle")

    gui_driver.click(app.pid, "rules.new.type.keyword")
    gui_driver.set_checked(app.pid, "rules.new.case-sensitive", False)
    gui_driver.set_text(app.pid, "rules.new.value", "Project Chimera")
    gui_driver.click(app.pid, "rules.add")
    gui_driver.wait_until(
        "keyword saved to package",
        lambda: package_rules(app),
        lambda rules: any(
            r.get("value") == "Project Chimera" and r.get("case_sensitive") is False
            and r.get("type") == "keyword" for r in rules))

    def form_cleared() -> bool:
        try:
            return gui_driver.get_text(app.pid, "rules.new.value") == ""
        except Exception:
            return False

    pattern = r"\bPN-\d{5}\b"
    try:
        # Server save is visible before GUI post-save reloads/form clear finish.
        gui_driver.wait_until(
            "add-rule form settled after keyword save",
            form_cleared, lambda ok: ok, timeout=10)
        gui_driver.click(app.pid, "rules.new.type.regex")
    except Exception:
        exists_map = {k: gui_driver.exists(app.pid, k) for k in (
            "rules.new.toggle", "rules.new.value", "rules.new.type.keyword",
            "rules.new.type.regex", "rules.add", "tab.rules", "packages.rename")}
        prof_id = selected_profile(app)["id"]
        pkg_detail = app.api("GET", f"/packages/{CUSTOM_PKG}?profile={prof_id}")
        print("\n--- REGEX BUTTON DIAGNOSTICS ---\n", {
            "exists": exists_map,
            "package_meta": pkg_detail.get("package"),
            "settings_appLanguage": app.api("GET", "/settings").get("appLanguage"),
        }, "\nAX DUMP:\n", gui_driver.dump(app.pid), file=sys.stderr)
        raise
    gui_driver.set_text(app.pid, "rules.new.value", pattern)
    gui_driver.click(app.pid, "rules.add")
    gui_driver.wait_until(
        "regex saved to package",
        lambda: package_rules(app),
        lambda rules: any(
            r.get("value") == pattern and r.get("type") == "regex" for r in rules))

    # Scoped rule additions must not touch proxy fields (alias/port/upstream_url).
    gui_driver.click(app.pid, "tab.proxy")
    gui_driver.wait_until("proxy card shown", lambda: gui_driver.exists(app.pid, "profile.api-key"),
                          lambda ok: ok)


def test_tab_shell_package_toggle_allowlist_and_dry_run(app: MacAppProcess) -> None:
    cloud = "com.agentredactor.packs.cloud-secrets"
    gui_driver.click(app.pid, "tab.rules")
    gui_driver.click(app.pid, f"packages.row.{cloud}")
    gui_driver.wait_until("cloud package detail shown",
                          lambda: gui_driver.exists(app.pid, "packages.detail.title"),
                          lambda ok: ok)

    # Enable cloud package for profile via the package row checkbox if needed.
    pid = selected_profile(app)["id"]
    enabled_before = selected_profile(app).get("enabled_package_ids", [])
    if cloud not in enabled_before:
        gui_driver.click(app.pid, f"packages.enable.{cloud}")
        gui_driver.wait_until(
            "cloud enabled via UI",
            lambda: app.api("GET", f"/profiles") [0].get("enabled_package_ids", []),
            lambda ids: cloud in ids)

    gui_driver.click(app.pid, "rules.subtab.allowlist")
    allow_value = "AKIA1111222233334444"
    gui_driver.set_text(app.pid, "allowlist.new.value", allow_value)
    gui_driver.click(app.pid, "allowlist.add")
    gui_driver.wait_until(
        "allowlist entry saved",
        lambda: app.api("GET", f"/profiles/{pid}/allowlist").get("entries", []),
        lambda entries: any(e.get("value") == allow_value for e in entries))

    gui_driver.click(app.pid, "tab.test")
    gui_driver.set_text(app.pid, "rules.test.input", f"{allow_value} keep me private@example.com")
    gui_driver.click(app.pid, "rules.test.run")
    gui_driver.wait_until(
        "dry-run output produced",
        lambda: gui_driver.get_text(app.pid, "rules.test.output"),
        lambda out: len(out) > 0)
    # Switching mode clears previous result while preserving typed input.
    gui_driver.click(app.pid, "test.mode.model")
    gui_driver.wait_until(
        "mode switch cleared dry-run output",
        lambda: gui_driver.get_text(app.pid, "rules.test.output"),
        lambda out: out == "", timeout=10)
    assert allow_value in gui_driver.get_text(app.pid, "rules.test.input")
    # Clear button wipes input and output.
    gui_driver.click(app.pid, "rules.test.clear")
    gui_driver.wait_until(
        "clear button wiped input and output",
        lambda: (gui_driver.get_text(app.pid, "rules.test.input"),
                 gui_driver.get_text(app.pid, "rules.test.output")),
        lambda vals: vals == ("", ""), timeout=10)


def test_detection_logging_and_language(app: MacAppProcess) -> None:
    gui_driver.click(app.pid, "tab.ai")
    gui_driver.click(app.pid, "detection.ai-enabled")
    gui_driver.wait_until(
        "AI detection disabled", lambda: selected_profile(app),
        lambda profile: profile.get("use_openai_model") is False)

    gui_driver.click(app.pid, "settings.open")
    gui_driver.wait_until(
        "Settings title shown", lambda: gui_driver.exists(app.pid, "settings.title"),
        lambda shown: shown)
    gui_driver.wait_until(
        "Updates card check button shown on non-Store build",
        lambda: gui_driver.exists(app.pid, "settings.check-updates"),
        lambda shown: shown)
    gui_driver.click(app.pid, "logging.enabled")
    gui_driver.wait_until(
        "logging enabled", lambda: app.api("GET", "/settings"),
        lambda settings: settings.get("loggingEnabled") is True)

    gui_driver.select_popup(app.pid, "settings.language", "Deutsch")
    gui_driver.wait_until(
        "German language saved", lambda: app.api("GET", "/settings"),
        lambda settings: settings.get("appLanguage") == "de")

    # Top tab stays visible (Phase 1 English label) and returns to Proxy tab.
    gui_driver.click(app.pid, "tab.proxy")
    gui_driver.wait_until(
        "proxy tab restored from Settings",
        lambda: gui_driver.exists(app.pid, "prompt.enabled"),
        lambda shown: shown)
    assert not gui_driver.exists(app.pid, "settings.title")


def test_unlock_restores_sensitive_fields_before_gui_save(app: MacAppProcess) -> None:
    profile = selected_profile(app)
    pid = profile["id"]
    # Seed rules through the package API (profile arrays are retired post-migration).
    kw = app.api("POST", f"/packages/{CUSTOM_PKG}/rules", {
        "type": "keyword", "value": "Unlock keyword", "case_sensitive": False,
    })
    rx = app.api("POST", f"/packages/{CUSTOM_PKG}/rules", {
        "type": "regex", "value": r"\bUNLOCK-\d{5}\b",
    })
    assert "rule" in kw and "rule" in rx
    # Enable allowlist-independent package already enabled by default for fresh profiles.
    app.api("PUT", f"/profiles/{pid}/connection", {
        "upstreamUrl": profile.get("upstream_url") or "http://127.0.0.1:8080",
        "apiKey": "sk-unlock-gui-test",
    })
    app.api("PUT", "/settings/enableMasterPassword", {"password": "unlock-gui-test"})

    app.stop()
    time.sleep(1)
    app.start()
    app.wait_for_engine()
    gui_driver.wait_window(app.pid)
    gui_driver.wait_until(
        "locked startup", lambda: app.api("GET", "/status"),
        lambda status: status.get("unlocked") is False)

    result = app.api("POST", "/unlock", {"password": "unlock-gui-test"})
    assert result.get("ok") is True

    gui_driver.click(app.pid, "tab.rules")
    gui_driver.click(app.pid, f"packages.row.{CUSTOM_PKG}")

    def restored_rule_values() -> tuple[str, str]:
        try:
            return (
                gui_driver.get_text(app.pid, f"rules.row.{kw['rule']['id']}.value"),
                gui_driver.get_text(app.pid, f"rules.row.{rx['rule']['id']}.value"),
            )
        except Exception as error:
            return (type(error).__name__, str(error))

    gui_driver.wait_until(
        "rules restored in the GUI", restored_rule_values,
        lambda values: values == ("Unlock keyword", r"\bUNLOCK-\d{5}\b"))

    gui_driver.click(app.pid, "tab.proxy")
    masked_len = len(selected_profile(app)["api_key"])
    gui_driver.wait_until(
        "masked api key rendered",
        lambda: gui_driver.get_text(app.pid, "profile.api-key"),
        lambda v: v == "\uf79a" * masked_len)

    gui_driver.click(app.pid, "tab.ai")
    gui_driver.click(app.pid, "detection.ai-enabled")
    gui_driver.wait_until(
        "post-unlock GUI save", lambda: selected_profile(app),
        lambda value: value.get("use_openai_model") is False)

    values = [r.get("value") for r in package_rules(app)]
    assert "Unlock keyword" in values
    assert any(v.removeprefix("(?i)") == r"\bUNLOCK-\d{5}\b" for v in values)
    assert app.api("GET", f"/profiles/{pid}/apikey")["apiKey"] == "sk-unlock-gui-test"


def test_rtl_language_switch_mirrors_shell_and_rules(app: MacAppProcess) -> None:
    pid = app.pid

    def is_rtl() -> bool:
        proxy_x = gui_driver.get_rect(pid, "tab.proxy")[0]
        settings_x = gui_driver.get_rect(pid, "settings.open")[0]
        pkgs_x = gui_driver.get_rect(pid, "rules.subtab.packages")[0]
        allow_x = gui_driver.get_rect(pid, "rules.subtab.allowlist")[0]
        return proxy_x > settings_x and pkgs_x > allow_x

    def is_ltr() -> bool:
        proxy_x = gui_driver.get_rect(pid, "tab.proxy")[0]
        settings_x = gui_driver.get_rect(pid, "settings.open")[0]
        pkgs_x = gui_driver.get_rect(pid, "rules.subtab.packages")[0]
        allow_x = gui_driver.get_rect(pid, "rules.subtab.allowlist")[0]
        return proxy_x < settings_x and pkgs_x < allow_x

    def on_rules_tab(want_rtl: bool) -> bool:
        # Language switch rebuilds the root view via .id(loc.effectiveTag);
        # a click right after select_popup can land on a stale AX tab element.
        # Re-click a fresh tab.rules until Rules sub-tabs exist and positions match.
        try:
            if (not gui_driver.exists(pid, "rules.subtab.packages")
                    or not gui_driver.exists(pid, "rules.subtab.allowlist")):
                gui_driver.click(pid, "tab.rules")
                return False
            return is_rtl() if want_rtl else is_ltr()
        except Exception:
            return False

    try:
        gui_driver.click(pid, "settings.open")
        gui_driver.wait_until("language picker shown",
                              lambda: gui_driver.exists(pid, "settings.language"),
                              lambda v: v)
        gui_driver.select_popup(pid, "settings.language", "العربية")
        gui_driver.wait_until("Arabic RTL shell and Rules tabs",
                              lambda: on_rules_tab(True), lambda v: v, timeout=30, interval=0.5)

        gui_driver.wait_until("Test tab title localized",
                              lambda: gui_driver.get_title(pid, "tab.test"),
                              lambda t: t == "اختبار", timeout=15)
        gui_driver.wait_until("Packages sub-tab localized",
                              lambda: gui_driver.get_title(pid, "rules.subtab.packages"),
                              lambda t: t == "الحزم", timeout=15)

        # Package list column swapped to the opposite side of the banner's trailing buttons.
        def master_detail_swapped() -> bool:
            search_x = gui_driver.get_rect(pid, "packages.search")[0]
            detail_x = gui_driver.get_rect(pid, "packages.duplicate")[0]
            return search_x > detail_x
        gui_driver.wait_until("Package list on right of detail in RTL",
                              master_detail_swapped, lambda v: v, timeout=20)

        gui_driver.click(pid, "settings.open")
        gui_driver.wait_until("language picker shown again",
                              lambda: gui_driver.exists(pid, "settings.language"),
                              lambda v: v)
        gui_driver.select_popup(pid, "settings.language", "English")
        gui_driver.wait_until("Back to LTR shell and Rules tabs",
                              lambda: on_rules_tab(False), lambda v: v, timeout=30, interval=0.5)
        gui_driver.wait_until("Test tab title back to English",
                              lambda: gui_driver.get_title(pid, "tab.test"),
                              lambda t: t == "Test", timeout=15)
    except Exception:
        exists_map = {k: gui_driver.exists(pid, k) for k in (
            "tab.proxy", "tab.rules", "settings.open", "rules.subtab.packages",
            "rules.subtab.allowlist", "settings.language")}
        try:
            lang = app.api("GET", "/settings").get("appLanguage")
        except Exception as exc:
            lang = f"unavailable: {exc}"
        print("\n--- RTL SWITCH DIAGNOSTICS ---\n", {
            "exists": exists_map, "settings_appLanguage": lang,
            "title_tab_test": (gui_driver.get_title(pid, "tab.test")
                               if gui_driver.exists(pid, "tab.test") else None),
        }, "\nAX DUMP:\n", gui_driver.dump(pid)[:20000], file=sys.stderr)
        raise
    finally:
        try:
            app.api("PUT", "/settings/appLanguage", {"value": "en"})
        except Exception:
            pass
