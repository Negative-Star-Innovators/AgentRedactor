#!/usr/bin/env python3
"""Check that newly added UI string keys are translated in every locale.

Intended to run in the translation pass before merging a release PR (not in the
English-only desk-check pass, where new keys intentionally fall back to English).

Checks, for keys in windows/Strings/en/Resources.resw matching --prefix
(default: Prompt_):
  1. Present and non-empty in every windows/Strings/<lang>/Resources.resw.
  2. Non-trivial multi-word strings do not still equal the English text verbatim
     (single-word labels like "Prompt" can legitimately match English).
  3. Present in macOS strings-manifest.json and Localizable.xcstrings with the
     exact English value.

Exit code 0 = complete, 1 = gaps found (details printed).
"""

from __future__ import annotations

import argparse
import json
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WIN_STRINGS = ROOT / "windows" / "Strings"


def resw_values(path: Path) -> dict[str, str]:
    root = ET.parse(path).getroot()
    out: dict[str, str] = {}
    for d in root.findall("data"):
        v = d.find("value")
        out[d.attrib["name"]] = (v.text or "") if v is not None else ""
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", action="append", dest="prefixes",
                        help="Key prefix to check (repeatable; default: Prompt_)")
    args = parser.parse_args()
    prefixes = tuple(args.prefixes or ["Prompt_"])

    en = resw_values(WIN_STRINGS / "en" / "Resources.resw")
    target_keys = sorted(k for k in en if any(k.startswith(p) for p in prefixes))
    if not target_keys:
        print("No keys matched the given prefixes.")
        return 1

    problems: list[str] = []
    locales = sorted(d for d in WIN_STRINGS.iterdir() if d.is_dir() and d.name != "en")
    for d in locales:
        loc = resw_values(d / "Resources.resw")
        for key in target_keys:
            val = loc.get(key, "").strip()
            en_val = en[key].strip()
            if not val:
                problems.append(f"{d.name}: missing/empty {key}")
            elif val == en_val and len(en_val.split()) >= 3:
                problems.append(f"{d.name}: untranslated English fallback for {key} ({en_val[:50]})")

    manifest = json.loads((ROOT / "macos/gui/AgentRedactor/strings-manifest.json").read_text(encoding="utf-8"))
    xcstrings = json.loads((ROOT / "macos/gui/AgentRedactor/Localizable.xcstrings").read_text(encoding="utf-8"))
    for key in target_keys:
        if manifest.get(key, {}).get("en") != en[key]:
            problems.append(f"macOS strings-manifest.json missing/mismatched en for {key}")
        unit = (xcstrings.get("strings", {}).get(key, {})
                .get("localizations", {}).get("en", {}).get("stringUnit", {}))
        if unit.get("value") != en[key]:
            problems.append(f"macOS Localizable.xcstrings missing/mismatched en for {key}")

    if problems:
        print(f"Localization incomplete ({len(problems)} issues across {len(target_keys)} keys):")
        for item in problems[:60]:
            print("  -", item)
        if len(problems) > 60:
            print(f"  ... and {len(problems) - 60} more")
        return 1

    print(f"OK: {len(target_keys)} keys fully translated across {len(locales)} locales and present in macOS catalogs.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
