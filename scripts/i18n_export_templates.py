#!/usr/bin/env python3
"""Export per-locale translation handoff JSON files for PR #114.

Only untranslated strings are included per locale:
  - gui: English .resw keys missing/empty in the target locale's .resw
  - linux_tr: Qt MainWindow tr() sources with no Windows .resw match that are
    still unfinished in that locale's .ts catalog
  - packages: package id -> {name, description} (from built-in i18n English)
  - rules: package id -> {rule id -> English name}

Run:
  python scripts/i18n_export_templates.py --out "C:/path/to/folder"
"""

from __future__ import annotations

import argparse
import json
import re
import xml.etree.ElementTree as ET
from pathlib import Path

REPO_DEFAULT = Path(__file__).resolve().parents[1]


def parse_resw(path: Path) -> dict[str, str]:
    root = ET.parse(path).getroot()
    out = {}
    for d in root.findall("data"):
        v = d.find("value")
        out[d.attrib["name"]] = (v.text or "") if v is not None else ""
    return out


PLACEHOLDER_RE = re.compile(r"%\d+|\{\d+\}")


def normalize(s: str) -> str:
    return PLACEHOLDER_RE.sub("#", s.replace("&", "")).strip()


def qt_locale(tag: str) -> str:
    return tag.replace("-", "_")


def export_locale(root: Path, tag: str) -> dict:
    en_resw = parse_resw(root / "windows" / "Strings" / "en" / "Resources.resw")
    loc_resw = parse_resw(root / "windows" / "Strings" / tag / "Resources.resw")

    gui = {}
    for key, en_val in en_resw.items():
        loc_val = loc_resw.get(key, "").strip()
        if not loc_val and en_val.strip():
            gui[key] = en_val

    en_by_norm = {}
    for key, val in en_resw.items():
        en_by_norm.setdefault(normalize(val), key)

    linux_tr = {}
    ts_path = root / "linux" / "gui" / "i18n" / f"agentredactor_{qt_locale(tag)}.ts"
    if ts_path.is_file():
        tree = ET.parse(ts_path).getroot()
        for ctx in tree.findall("context"):
            if (ctx.findtext("name") or "") != "MainWindow":
                continue
            for msg in ctx.findall("message"):
                src = msg.findtext("source") or ""
                tr_el = msg.find("translation")
                text = (tr_el.text or "") if tr_el is not None else ""
                unfinished = tr_el is not None and tr_el.get("type") == "unfinished"
                if not src:
                    continue
                if normalize(src) in en_by_norm:
                    continue
                if unfinished or not text:
                    linux_tr[src] = src

    packages = {}
    rules = {}
    for pack_path in sorted((root / "rules" / "builtin").glob("*.arpkg.json")):
        doc = json.loads(pack_path.read_text(encoding="utf-8"))
        pid = doc["id"]
        en_p = doc["i18n"]["en"]
        packages[pid] = {"name": en_p["name"], "description": en_p.get("description", "")}
        rules[pid] = {}
        for r in doc["rules"]:
            en_r = r["i18n"]["en"]
            rules[pid][r["id"]] = en_r["name"]

    return {
        "gui": gui,
        "linux_tr": linux_tr,
        "packages": packages,
        "rules": rules,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", required=True, help="Output folder for per-locale JSON files")
    ap.add_argument("--root", default=str(REPO_DEFAULT), help="Repository root")
    ap.add_argument("--skip-existing", action="store_true",
                    help="Do not overwrite locale files that already exist in --out")
    args = ap.parse_args()

    root = Path(args.root)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    tags = sorted(d.name for d in (root / "windows" / "Strings").iterdir()
                  if d.is_dir() and d.name != "en" and (d / "Resources.resw").is_file())
    counts = {}
    for tag in tags:
        dest = out / f"{tag}.json"
        if args.skip_existing and dest.exists():
            continue
        payload = export_locale(root, tag)
        dest.write_text(
            json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        counts[tag] = (len(payload["gui"]), len(payload["linux_tr"]))

    # English reference file (underscore prefix ignored by merge).
    reference = export_locale(root, "en")
    # For English reference include ALL gui source keys for context, not just missing.
    all_en_resw = parse_resw(root / "windows" / "Strings" / "en" / "Resources.resw")
    reference["gui_all_reference"] = all_en_resw
    (out / "_en_reference.json").write_text(
        json.dumps(reference, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    readme = (
        "Agent Redactor PR #114 translation files\n"
        "======================================\n\n"
        "One JSON file per locale (file name = Windows language tag, e.g. de.json, zh-CN.json).\n"
        "Translate ONLY the string values. Keep every JSON key unchanged.\n\n"
        "Sections:\n"
        "  gui:      Windows/macOS resource strings (write into Resources.resw on merge).\n"
        "            Preserve placeholders like {0}, {1} exactly.\n"
        "  linux_tr: Qt-only strings on Linux Rules pages. Preserve placeholders like %1, %2.\n"
        "  packages: Official package names/descriptions -> package 'i18n' entries.\n"
        "  rules:    Official rule names -> rule 'i18n' entries (keyed by package id, then rule id).\n\n"
        "Notes:\n"
        "- Brand names and acronyms (AWS, OpenAI, Anthropic, OpenRouter, Groq, Perplexity, GitHub,\n"
        "  GitLab, npm, PyPI, Stripe, Slack, Telegram, Luhn, mod-97, IBAN, CPF, NIR, SVNR, PAN, NINO)\n"
        "  can stay recognizable; translate surrounding words.\n"
        "- Values initialised to English mean 'needs translation'. Strings already translated in\n"
        "  your existing resources were omitted so you do not translate them twice.\n"
        "- You may return all 52 files or a subset (merge processes whichever <tag>.json files\n"
        "  are present in the returned folder, ignoring files starting with '_').\n"
    )
    (out / "_README.txt").write_text(readme, encoding="utf-8")

    sample = next(iter(counts.items()))
    print(f"Exported {len(tags)} locale files to {out}")
    print(f"Per-locale counts (gui, linux_tr): sample {sample[0]}={sample[1]}")
    all_same = all(v == next(iter(counts.values())) for v in counts.values())
    print(f"Uniform counts across locales: {all_same}, values={sorted(set(counts.values()))}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
