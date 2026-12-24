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


def test_appstore_updates_string_consistent_across_mac_sources() -> None:
    key = "MacSettings_UpdatesAppStoreManaged"
    en_text = "Updates are managed by the App Store."
    root = ET.parse(ROOT / "macos/strings/en/Resources.resw").getroot()
    resw_vals = [d.findtext("value") for d in root.iter("data") if d.attrib.get("name") == key]
    manifest = json.loads(
        (ROOT / "macos/gui/AgentRedactor/strings-manifest.json").read_text(encoding="utf-8"))
    catalog = json.loads(
        (ROOT / "macos/gui/AgentRedactor/Localizable.xcstrings").read_text(encoding="utf-8"))
    assert resw_vals == [en_text]
    assert manifest[key] == {"en": en_text}
    unit = catalog["strings"][key]["localizations"]["en"]["stringUnit"]
    assert unit == {"state": "translated", "value": en_text}
