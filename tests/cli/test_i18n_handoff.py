"""Pure-Python round-trip tests for i18n_export_templates.py / i18n_merge_translations.py.

Runs against an isolated minimal fixture tree in tmp_path — no engine or GUI needed.
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

import pytest

PROJECT_ROOT = Path(__file__).resolve().parents[2]


def _build_fixture_repo(base: Path) -> Path:
    root = base / "repo"
    for rel in [
        "windows/Strings/en/Resources.resw",
        "windows/Strings/de/Resources.resw",
        "windows/Strings/fr/Resources.resw",
        "linux/gui/i18n/agentredactor_de.ts",
        "linux/gui/i18n/agentredactor_fr.ts",
        "macos/gui/AgentRedactor/Localizable.xcstrings",
        "macos/gui/AgentRedactor/strings-manifest.json",
        "scripts/embed_builtin_rules.py",
        "scripts/i18n_export_templates.py",
        "scripts/i18n_merge_translations.py",
    ]:
        dst = root / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(PROJECT_ROOT / rel, dst)

    builtin_dst = root / "rules" / "builtin"
    builtin_dst.mkdir(parents=True, exist_ok=True)
    for p in (PROJECT_ROOT / "rules" / "builtin").glob("*.arpkg.json"):
        shutil.copy2(p, builtin_dst / p.name)

    (root / "core" / "include").mkdir(parents=True, exist_ok=True)
    subprocess.run(
        [sys.executable, str(root / "scripts" / "embed_builtin_rules.py")],
        cwd=str(root), check=True, env=_py_env(),
    )
    return root


def _py_env() -> dict[str, str]:
    env = dict(os.environ)
    env["PYTHONUTF8"] = "1"
    env["PYTHONIOENCODING"] = "utf-8"
    return env


def _run_merge(root: Path, in_dir: Path) -> subprocess.CompletedProcess:
    return subprocess.run(
        [
            sys.executable, str(root / "scripts" / "i18n_merge_translations.py"),
            "--in", str(in_dir), "--root", str(root), "--skip-qt-sync",
        ],
        cwd=str(root), capture_output=True, text=True, encoding="utf-8", errors="replace", env=_py_env(),
    )


def test_export_and_merge_roundtrip(tmp_path: Path) -> None:
    root = _build_fixture_repo(tmp_path)
    out_dir = tmp_path / "out"
    subprocess.run(
        [sys.executable, str(root / "scripts" / "i18n_export_templates.py"),
         "--out", str(out_dir), "--root", str(root)],
        cwd=str(root), check=True, env=_py_env(),
    )
    assert (out_dir / "de.json").is_file()
    assert (out_dir / "_en_reference.json").is_file()
    assert (out_dir / "_README.txt").is_file()

    de_payload = json.loads((out_dir / "de.json").read_text(encoding="utf-8"))
    tricky_val = 'Profil für {0} \\ Pfad <b>"x"</b>'
    de_payload["gui"]["Rules_EnableOnCurrentProfileFormat"] = tricky_val

    ts_path = root / "linux" / "gui" / "i18n" / "agentredactor_de.ts"
    ts_root = ET.parse(ts_path).getroot()
    tr_source = None
    for m in ts_root.iter("message"):
        src = m.findtext("source") or ""
        if src and "%" not in src:
            t = m.find("translation")
            if t is None:
                t = ET.SubElement(m, "translation")
            t.text = src
            t.set("type", "unfinished")
            tr_source = src
            break
    assert tr_source is not None
    ET.indent(ts_root)
    ET.ElementTree(ts_root).write(ts_path, encoding="utf-8", xml_declaration=True)
    tr_val = f"{tr_source} (übersetzt \\ Test)"
    de_payload["linux_tr"][tr_source] = tr_val

    cloud_id = "com.agentredactor.packs.cloud-secrets"
    de_payload["packages"][cloud_id] = {
        "name": "Cloud- und KI-Schlüssel",
        "description": "Sichere Schlüssel für Entwickler \\ und Teams.",
    }
    de_payload["rules"][cloud_id]["aws-access-key-id"] = "AWS-Zugriffsschlüssel"
    # Leave another rule equal to English to exercise same-as-English summary.
    de_payload["rules"][cloud_id]["groq-api-key"] = de_payload["rules"][cloud_id]["groq-api-key"]

    (out_dir / "de.json").write_text(
        json.dumps(de_payload, ensure_ascii=False, indent=2), encoding="utf-8")
    # _en_reference.json and unrelated files must be ignored.
    shutil.copy2(out_dir / "_en_reference.json", out_dir / "_extra.json")

    proc = _run_merge(root, out_dir)
    assert proc.returncode == 0, proc.stderr
    assert "same-as-English" in proc.stdout

    # Verify .resw value with backslashes, quotes, and XML chars.
    de_resw = ET.parse(root / "windows" / "Strings" / "de" / "Resources.resw").getroot()
    found = [d for d in de_resw.findall("data") if d.attrib["name"] == "Rules_EnableOnCurrentProfileFormat"]
    assert len(found) == 1
    assert found[0].find("value").text == tricky_val

    # Verify package/rule i18n layout preserved (no root labels, default only on en).
    pack_files = list((root / "rules" / "builtin").glob("*.arpkg.json"))
    cloud_doc = next(
        json.loads(p.read_text(encoding="utf-8")) for p in pack_files
        if json.loads(p.read_text(encoding="utf-8"))["id"] == cloud_id
    )
    assert "name" not in cloud_doc and "description" not in cloud_doc
    assert cloud_doc["i18n"]["en"]["default"] is True
    assert "default" not in cloud_doc["i18n"]["de"]
    assert cloud_doc["i18n"]["de"]["name"] == "Cloud- und KI-Schlüssel"
    assert cloud_doc["i18n"]["de"]["description"] == "Sichere Schlüssel für Entwickler \\ und Teams."
    assert "name" not in cloud_doc["rules"][0]
    for r in cloud_doc["rules"]:
        assert "name" not in r
        if r["id"] == "aws-access-key-id":
            assert r["i18n"]["de"]["name"] == "AWS-Zugriffsschlüssel"
        if r["id"] == "groq-api-key":
            # Same-as-English input is still a valid localized entry.
            assert r["i18n"]["de"]["name"] == r["i18n"]["en"]["name"]

    # Header regenerated.
    header = (root / "core" / "include" / "builtin_rules_data.h").read_text(encoding="utf-8")
    import re
    # Reassemble adjacent C++ raw string literals per package (chunks <=16000 chars each).
    entries = []
    cur = []
    for line in header.splitlines():
        m = re.fullmatch(r'R"ARPKG\((.*)\)ARPKG"(,?)(?:\s*)', line)
        if not m:
            continue
        cur.append(m.group(1))
        if m.group(2) == ",":
            entries.append(json.loads("".join(cur)))
            cur = []
    assert not cur and len(entries) == 4
    hdr_cloud = next(e for e in entries if e["id"] == cloud_id)
    assert hdr_cloud["i18n"]["de"]["name"] == "Cloud- und KI-Schlüssel"
    assert hdr_cloud["i18n"]["en"]["default"] is True

    # macOS catalogs updated.
    mf = json.loads((root / "macos/gui/AgentRedactor/strings-manifest.json").read_text(encoding="utf-8"))
    assert mf["Rules_EnableOnCurrentProfileFormat"]["de"] == tricky_val
    xc = json.loads((root / "macos/gui/AgentRedactor/Localizable.xcstrings").read_text(encoding="utf-8"))
    unit = xc["strings"]["Rules_EnableOnCurrentProfileFormat"]["localizations"]["de"]["stringUnit"]
    assert unit["state"] == "translated"
    assert unit["value"] == tricky_val

    # Linux .ts updated and unfinished cleared.
    updated_ts = ET.parse(ts_path).getroot()
    matched = [m for m in updated_ts.iter("message") if m.findtext("source") == tr_source]
    assert len(matched) >= 1
    for m in matched:
        tr_el = m.find("translation")
        assert tr_el.text == tr_val
        assert "type" not in tr_el.attrib


def test_merge_accepts_single_combined_multilocale_file(tmp_path: Path) -> None:
    root = _build_fixture_repo(tmp_path)
    fr_payload = {
        "gui": {"Rules_AddBuiltinPackagesBtn": "Ajouter des packages intégrés"},
        "linux_tr": {},
        "packages": {
            "com.agentredactor.packs.cloud-secrets": {"name": "Clés cloud et IA"},
        },
        "rules": {},
    }
    de_payload = {
        "gui": {"Rules_AddBuiltinPackagesBtn": "Integrierte Pakete hinzufügen"},
        "linux_tr": {},
        "packages": {
            "com.agentredactor.packs.cloud-secrets": {"name": "Cloud- und KI-Paket"},
        },
        "rules": {},
    }
    combined_file = tmp_path / "combined_return.json"
    combined_file.write_text(
        json.dumps({"fr": fr_payload, "de": de_payload}, ensure_ascii=False), encoding="utf-8")

    proc = subprocess.run(
        [
            sys.executable, str(root / "scripts" / "i18n_merge_translations.py"),
            "--in", str(combined_file), "--root", str(root), "--skip-qt-sync",
        ],
        cwd=str(root), capture_output=True, text=True, encoding="utf-8", errors="replace", env=_py_env(),
    )
    assert proc.returncode == 0, proc.stderr

    fr_resw = ET.parse(root / "windows" / "Strings" / "fr" / "Resources.resw").getroot()
    de_resw = ET.parse(root / "windows" / "Strings" / "de" / "Resources.resw").getroot()
    assert any(d.find("value").text == "Ajouter des packages intégrés" for d in fr_resw.findall("data"))
    assert any(d.find("value").text == "Integrierte Pakete hinzufügen" for d in de_resw.findall("data"))

    cloud_doc = next(
        json.loads(p.read_text(encoding="utf-8"))
        for p in (root / "rules" / "builtin").glob("*.arpkg.json")
        if json.loads(p.read_text(encoding="utf-8"))["id"] == "com.agentredactor.packs.cloud-secrets"
    )
    assert cloud_doc["i18n"]["fr"]["name"] == "Clés cloud et IA"
    assert cloud_doc["i18n"]["de"]["name"] == "Cloud- und KI-Paket"
    assert cloud_doc["i18n"]["en"]["default"] is True


def test_merge_rejects_bad_placeholders_atomically(tmp_path: Path) -> None:
    root = _build_fixture_repo(tmp_path)
    resw_de = root / "windows/Strings/de/Resources.resw"
    cloud_file = next(
        p for p in (root / "rules" / "builtin").glob("*.arpkg.json")
        if json.loads(p.read_text(encoding="utf-8"))["id"] == "com.agentredactor.packs.cloud-secrets"
    )
    before_resw = resw_de.read_bytes()
    before_cloud = cloud_file.read_bytes()
    before_header = (root / "core" / "include" / "builtin_rules_data.h").read_bytes()

    bad_payload = {
        "gui": {
            # German is missing in many keys, pick one valid key that exists in en_resw
            "Rules_AddBuiltinPackagesBtn": "Gültige Übersetzung",
            # English has {0}; translation drops it -> must fail validation.
            "Rules_EnableOnCurrentProfileFormat": "Profil ohne Platzhalter",
        },
        "linux_tr": {},
        "packages": {
            "com.agentredactor.packs.cloud-secrets": {"name": "Gültiger Name"},
        },
        "rules": {},
    }
    in_dir = tmp_path / "in"
    in_dir.mkdir()
    (in_dir / "de.json").write_text(json.dumps(bad_payload, ensure_ascii=False), encoding="utf-8")

    proc = _run_merge(root, in_dir)
    assert proc.returncode == 1
    assert "placeholders mismatch" in proc.stderr
    assert "no files written" in proc.stderr
    assert resw_de.read_bytes() == before_resw
    assert cloud_file.read_bytes() == before_cloud
    assert (root / "core" / "include" / "builtin_rules_data.h").read_bytes() == before_header
