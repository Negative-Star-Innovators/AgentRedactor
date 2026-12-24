from __future__ import annotations

import json
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
KEYS = {
    "MacOpenAtLogin_PromptTitle",
    "MacOpenAtLogin_NotNowButton",
    "MacOpenAtLogin_EnableButton",
    "MacSettings_PrivacyPolicy",
    "MacSettings_UpdatesAppStoreManaged",
}


def test_consent_and_privacy_localizations_match_every_catalog() -> None:
    languages = sorted(
        path.name for path in (ROOT / "windows/Strings").iterdir() if path.is_dir())
    assert len(languages) == 53
    manifest = json.loads(
        (ROOT / "macos/gui/AgentRedactor/strings-manifest.json").read_text(encoding="utf-8"))
    catalog = json.loads(
        (ROOT / "macos/gui/AgentRedactor/Localizable.xcstrings").read_text(encoding="utf-8"))
    assert "MacOpenAtLogin_PromptMessage" not in manifest
    assert "MacOpenAtLogin_PromptMessage" not in catalog["strings"]

    for language in languages:
        root = ET.parse(ROOT / "macos/strings" / language / "Resources.resw").getroot()
        values = {
            item.attrib["name"]: item.findtext("value")
            for item in root.iter("data")
            if item.attrib.get("name") in KEYS
        }
        assert set(values) == KEYS, language
        for key, value in values.items():
            assert manifest[key][language] == value, (language, key)
            unit = catalog["strings"][key]["localizations"][language]["stringUnit"]
            assert unit == {"state": "translated", "value": value}, (language, key)

    assert manifest["MacOpenAtLogin_PromptTitle"]["en"] == "Start Agent Redactor on login?"
    assert manifest["MacOpenAtLogin_NotNowButton"]["en"] == "No, Don’t Ask Again"
    assert manifest["MacOpenAtLogin_EnableButton"]["en"] == "Start on Login"


def test_supportreport_and_saveprofile_error_translations_synced() -> None:
    def resw(path):
        root = ET.parse(path).getroot()
        return {d.attrib["name"]: d.findtext("value") for d in root.iter("data")}

    manifest = json.loads(
        (ROOT / "macos/gui/AgentRedactor/strings-manifest.json").read_text(encoding="utf-8"))
    catalog = json.loads(
        (ROOT / "macos/gui/AgentRedactor/Localizable.xcstrings").read_text(encoding="utf-8"))
    win_en = resw(ROOT / "windows/Strings/en/Resources.resw")
    langs = sorted(p.name for p in (ROOT / "windows/Strings").iterdir() if p.is_dir())

    keys = sorted(k for k in manifest if k.startswith("SupportReport_"))
    assert len(keys) == 25
    for key in keys:
        for lang in langs:
            expected = win_en[key] if lang == "en" else resw(
                ROOT / "windows/Strings" / lang / "Resources.resw")[key]
            assert manifest[key][lang] == expected, (key, lang)
            unit = catalog["strings"][key]["localizations"][lang]["stringUnit"]
            assert unit["value"] == expected and unit["state"] == "translated", (key, lang)

    ekey = "Error_SaveProfileFailed"
    for lang in langs:
        expected = resw(ROOT / "windows/Strings" / lang / "Resources.resw")[ekey]
        assert expected and manifest[ekey][lang] == expected
        assert catalog["strings"][ekey]["localizations"][lang]["stringUnit"]["value"] == expected

        assert manifest["Error_SaveProfileFailed"][lang] == expected

    # Linux uses the same message text via tr() so sync_ts.py reuses .resw values.
    for tf in (ROOT / "linux/gui/i18n").glob("agentredactor_*.ts"):
        root = ET.parse(tf).getroot()
        matches = [m for m in root.iter("message")
                   if m.findtext("source") == win_en[ekey]]
        assert matches, tf.name
        for m in matches:
            tr = m.find("translation")
            assert tr is not None and (tr.text or "").strip() and tr.get("type") != "unfinished", (tf.name, ekey)


def test_linux_report_build_format_uses_localized_template() -> None:
    src = "App: %1 (engine %2)\nOS: %3 %4 | Arch: %5\nChannel: %6 | Package: %7"
    ts_files = list((ROOT / "linux/gui/i18n").glob("agentredactor_*.ts"))
    assert len(ts_files) == 52
    for tf in ts_files:
        root = ET.parse(tf).getroot()
        found = False
        for m in root.iter("message"):
            if m.findtext("source") == src:
                tr = m.find("translation")
                text = (tr.text or "") if tr is not None else ""
                if tr is not None and tr.get("type") != "unfinished" and all(
                    f"%{i}" in text for i in range(1, 8)
                ):
                    found = True
        assert found, tf.name


def test_macos_report_visible_build_block_uses_localized_template() -> None:
    view_src = (ROOT / "macos/gui/AgentRedactor/UI/Support/SupportReportView.swift").read_text(encoding="utf-8")
    model_src = (ROOT / "macos/gui/AgentRedactor/Core/SupportReportModels.swift").read_text(encoding="utf-8")
    assert "Text(build.displayText)" in view_src
    assert 'Text("App version:' not in view_src
    assert 'Text("Engine version:' not in view_src
    assert 'Text("Architecture:' not in view_src
    assert 'LocFormat("SupportReport_BuildFormat.Text"' in model_src
