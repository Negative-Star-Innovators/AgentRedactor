"""macOS RTL layout mirroring and localized Test/Rules strings on in-session language switch."""

from __future__ import annotations

import gui_driver
from app_process import MacAppProcess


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

    try:
        gui_driver.click(pid, "settings.open")
        gui_driver.wait_until("language picker shown",
                              lambda: gui_driver.exists(pid, "settings.language"),
                              lambda v: v)
        gui_driver.select_popup(pid, "settings.language", "العربية")
        gui_driver.click(pid, "tab.rules")
        gui_driver.wait_until("Arabic RTL shell and Rules tabs", is_rtl, lambda v: v, timeout=30)

        gui_driver.wait_until("Test tab title localized",
                              lambda: gui_driver.get_title(pid, "tab.test"),
                              lambda t: t == "اختبار", timeout=15)
        gui_driver.wait_until("Packages sub-tab localized",
                              lambda: gui_driver.get_title(pid, "rules.subtab.packages"),
                              lambda t: t == "الحزم", timeout=15)

        # Package list column and detail pane swapped sides.
        def master_detail_swapped() -> bool:
            search_x = gui_driver.get_rect(pid, "packages.search")[0]
            detail_x = gui_driver.get_rect(pid, "packages.enabled-for-profile")[0]
            return search_x > detail_x
        gui_driver.wait_until("Package list on right of detail in RTL",
                              master_detail_swapped, lambda v: v, timeout=20)

        gui_driver.click(pid, "settings.open")
        gui_driver.wait_until("language picker shown again",
                              lambda: gui_driver.exists(pid, "settings.language"),
                              lambda v: v)
        gui_driver.select_popup(pid, "settings.language", "English")
        gui_driver.click(pid, "tab.rules")
        gui_driver.wait_until("Back to LTR shell and Rules tabs", is_ltr, lambda v: v, timeout=30)
        gui_driver.wait_until("Test tab title back to English",
                              lambda: gui_driver.get_title(pid, "tab.test"),
                              lambda t: t == "Test", timeout=15)
    finally:
        try:
            app.api("PUT", "/settings/appLanguage", {"value": "en"})
        except Exception:
            pass
