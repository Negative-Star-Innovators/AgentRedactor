#!/usr/bin/env python3
"""Merge returned per-locale translation JSON files into the repository.

Expects files named <tag>.json (e.g. de.json, zh-CN.json) in --in folder, with the
schema produced by scripts/i18n_export_templates.py. Files starting with '_' or
directories are ignored. Only provided tags are updated.

Writes:
  - windows/Strings/<tag>/Resources.resw (gui section)
  - linux/gui/i18n/agentredactor_<qt>.ts (linux_tr section; runs sync_ts.py first
    unless --skip-qt-sync so gui resw strings flow into .ts automatically)
  - rules/builtin/*.arpkg.json (packages + rules into i18n[tag])
  - core/include/builtin_rules_data.h via scripts/embed_builtin_rules.py
  - macOS Localizable.xcstrings + strings-manifest.json surgically for touched keys
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path
from xml.sax.saxutils import escape

REPO_DEFAULT = Path(__file__).resolve().parents[1]


def parse_resw(path: Path) -> dict[str, str]:
    root = ET.parse(path).getroot()
    out = {}
    for d in root.findall("data"):
        v = d.find("value")
        out[d.attrib["name"]] = (v.text or "") if v is not None else ""
    return out


def resw_value_block(key: str, value: str) -> str:
    return (f'  <data name="{key}" xml:space="preserve">\n'
            f'    <value>{escape(value)}</value>\n'
            f'  </data>\n')


def write_resw_values(path: Path, updates: dict[str, str]) -> None:
    if not updates:
        return
    text = path.read_text(encoding="utf-8")
    for key, val in updates.items():
        pat = rf'  <data name="{re.escape(key)}"[^>]*>.*?</data>\r?\n'
        block = resw_value_block(key, val)
        t2, n = re.subn(pat, lambda _m: block, text, count=1, flags=re.S)
        if n == 0:
            if "</root>" not in text:
                raise ValueError(f"Malformed resw {path}")
            t2 = text.replace("</root>", block + "</root>", 1)
        text = t2
    path.write_text(text, encoding="utf-8")
    # Verify round-trip
    after = parse_resw(path)
    for k, v in updates.items():
        if after.get(k) != v:
            raise ValueError(f"resw verification failed for {k} in {path}")


def qt_locale(tag: str) -> str:
    return tag.replace("-", "_")


def mf_block(k: str, inner: dict[str, str]) -> str:
    lines = []
    for lang in sorted(inner, key=lambda x: (x != "en", x)):
        val = json.dumps(inner[lang], ensure_ascii=False)
        lines.append(f'    {json.dumps(lang)}: {val}')
    body = ",\n".join(lines)
    return f'  {json.dumps(k)}: {{\n{body}\n  }}'


def update_manifest(mf_path: Path, updates_by_tag: dict[str, dict[str, str]]) -> None:
    text = mf_path.read_text(encoding="utf-8")
    data = json.loads(text)
    touched_keys = sorted({k for upd in updates_by_tag.values() for k in upd})
    for key in touched_keys:
        inner = dict(data.get(key, {}))
        for tag, mapping in updates_by_tag.items():
            if key in mapping:
                inner[tag] = mapping[key]
        data[key] = inner
        pat = rf'  {re.escape(json.dumps(key))}: \{{\n(?:    .*\n)+?  \}}'
        m = re.search(pat, text)
        if not m:
            raise ValueError(f"Manifest entry block not found for {key}")
        text = text[:m.start()] + mf_block(key, inner) + text[m.end():]
    after = json.loads(text)
    for key in touched_keys:
        if after.get(key) != data[key]:
            raise ValueError(f"Manifest verification failed for {key}")
    mf_path.write_text(text, encoding="utf-8")


def xc_entry_text(key: str, obj: dict) -> str:
    # Serialize single xcstrings entry preserving the Xcode spacing style.
    localizations = obj["localizations"]
    lines = [f'    {json.dumps(key)} : {{', '      "localizations" : {']
    langs = sorted(localizations, key=lambda x: (x != "en", x))
    for i, lang in enumerate(langs):
        unit = localizations[lang]["stringUnit"]
        state = unit.get("state", "translated")
        val = json.dumps(unit["value"], ensure_ascii=False)
        comma = "," if i + 1 < len(langs) else ""
        lines.extend([
            f'        {json.dumps(lang)} : {{',
            '          "stringUnit" : {',
            f'            "state" : {json.dumps(state)},',
            f'            "value" : {val}',
            '          }',
            f'        }}{comma}',
        ])
    lines.extend(['      }', '    }'])
    return "\n".join(lines)


def update_xcstrings(xc_path: Path, updates_by_tag: dict[str, dict[str, str]]) -> None:
    text = xc_path.read_text(encoding="utf-8")
    before = json.loads(text)["strings"]
    touched_keys = sorted({k for upd in updates_by_tag.values() for k in upd})
    for key in touched_keys:
        lines = text.split("\n")
        start_line = f'    {json.dumps(key)} : {{'
        start = None
        for i, line in enumerate(lines):
            if line == start_line:
                start = i
                break
        if start is None:
            raise ValueError(f"xcstrings entry not found for {key}")
        end = None
        for j in range(start + 1, len(lines)):
            if lines[j] in ("    },", "    }"):
                end = j
                break
        if end is None:
            raise ValueError(f"xcstrings entry end not found for {key}")
        import copy
        entry_obj = copy.deepcopy(before[key])
        localizations = entry_obj["localizations"]
        for tag, mapping in updates_by_tag.items():
            if key in mapping:
                localizations[tag] = {"stringUnit": {"state": "translated", "value": mapping[key]}}
        new_block = xc_entry_text(key, entry_obj).split("\n")
        trailing_comma = lines[end].endswith(",")
        if trailing_comma:
            new_block[-1] += ","
        lines[start:end + 1] = new_block
        text = "\n".join(lines)
    after = json.loads(text)["strings"]
    for key in touched_keys:
        assert key in after, key
    xc_path.write_text(text, encoding="utf-8")


def update_ts_linux_tr(ts_path: Path, mapping: dict[str, str]) -> None:
    if not mapping:
        return
    tree = ET.parse(ts_path)
    root = tree.getroot()
    found = set()
    for ctx in root.findall("context"):
        for msg in ctx.findall("message"):
            src = msg.findtext("source") or ""
            if src in mapping:
                found.add(src)
                tr = msg.find("translation")
                if tr is None:
                    tr = ET.SubElement(msg, "translation")
                tr.text = mapping[src]
                tr.attrib.pop("type", None)
    missing = set(mapping) - found
    if missing:
        raise ValueError(f"Linux Qt source strings not found in {ts_path.name}: {list(missing)[:5]}")
    ET.indent(tree)
    tree.write(ts_path, encoding="utf-8", xml_declaration=True)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--in", dest="in_dir", required=True,
                    help="Folder of <tag>.json files or a combined JSON file {tag: payload}")
    ap.add_argument("--root", default=str(REPO_DEFAULT), help="Repository root")
    ap.add_argument("--skip-qt-sync", action="store_true",
                    help="Do not run sync_ts.py (for tests on minimal fixture trees)")
    args = ap.parse_args()

    root = Path(args.root)
    in_dir = Path(args.in_dir)
    valid_tags = sorted(d.name for d in (root / "windows" / "Strings").iterdir()
                        if d.is_dir() and d.name != "en" and (d / "Resources.resw").is_file())
    tag_set = set(valid_tags)

    builtin_files = sorted((root / "rules" / "builtin").glob("*.arpkg.json"))
    pack_docs = {}
    for p in builtin_files:
        d = json.loads(p.read_text(encoding="utf-8"))
        pack_docs[d["id"]] = (p, d)

    en_resw = parse_resw(root / "windows" / "Strings" / "en" / "Resources.resw")
    # Accept per-locale <tag>.json files (folder mode) OR one combined JSON mapping
    # { "<tag>": {gui,linux_tr,packages,rules}, ... } (optionally wrapped in "translations").
    meta_keys = {"target_languages", "languages", "translations", "gui", "linux_tr", "packages", "rules"}
    candidates: list[tuple[str, str, object]] = []

    def collect_from_object(obj, label: str, fallback_stem: str | None) -> None:
        if not isinstance(obj, dict):
            candidates.append((fallback_stem or label, label, obj))
            return
        inner = obj.get("translations") if isinstance(obj.get("translations"), dict) else None
        if fallback_stem is None and (inner is not None or any(k in tag_set for k in obj)):
            src = inner if inner is not None else obj
            for t, val in src.items():
                if str(t).startswith("_") or t in meta_keys:
                    continue
                candidates.append((str(t), f"{label}:{t}", val))
        else:
            candidates.append((fallback_stem or "", label, obj))

    if in_dir.is_file():
        try:
            raw_top = json.loads(in_dir.read_text(encoding="utf-8"))
        except Exception as e:
            print(f"Invalid JSON in {in_dir}: {e}", file=sys.stderr)
            return 2
        collect_from_object(raw_top, in_dir.name, None)
    else:
        files = sorted(p for p in in_dir.glob("*.json") if not p.name.startswith("_"))
        if not files:
            print(f"No <tag>.json files found in {in_dir}", file=sys.stderr)
            return 2
        for f in files:
            try:
                obj = json.loads(f.read_text(encoding="utf-8"))
            except Exception as e:
                print(f"{f.name}: invalid JSON: {e}", file=sys.stderr)
                return 2
            if f.stem in tag_set:
                candidates.append((f.stem, f.name, obj))
            else:
                collect_from_object(obj, f.name, None if isinstance(obj, dict) and (isinstance(obj.get("translations"), dict) or any(k in tag_set for k in obj)) else f.stem)

    if not candidates:
        print(f"No locale translation payloads found in {in_dir}", file=sys.stderr)
        return 2

    errors: list[str] = []
    # Validate everything first so a bad file cannot partially apply.
    prepared: dict[str, dict] = {}
    raw_inputs: dict[str, dict] = {}
    for tag, label, payload in candidates:
        if tag not in tag_set:
            errors.append(f"{label}: tag '{tag}' is not a supported non-English locale")
            continue
        if not isinstance(payload, dict):
            errors.append(f"{label}: expected JSON object")
            continue
        raw_inputs[tag] = payload
        gui = payload.get("gui", {}) or {}
        linux_tr = payload.get("linux_tr", {}) or {}
        packages = payload.get("packages", {}) or {}
        rules = payload.get("rules", {}) or {}
        for name, sec in (("gui", gui), ("linux_tr", linux_tr), ("packages", packages), ("rules", rules)):
            if not isinstance(sec, dict):
                errors.append(f"{label}: section {name} must be an object")

        ts_path = root / "linux" / "gui" / "i18n" / f"agentredactor_{qt_locale(tag)}.ts"
        ts_sources = set()
        if ts_path.is_file():
            troot = ET.parse(ts_path).getroot()
            for m in troot.iter("message"):
                ts_sources.add(m.findtext("source") or "")

        loc_resw = parse_resw(root / "windows" / "Strings" / tag / "Resources.resw")
        resw_updates = {}
        for k, v in gui.items():
            if k not in en_resw:
                errors.append(f"{label} gui: unknown resw key {k}")
                continue
            if not isinstance(v, str) or not v.strip():
                errors.append(f"{label} gui[{k}]: value must be non-empty string")
                continue
            if "\0" in v:
                errors.append(f"{label} gui[{k}]: NUL not allowed")
                continue
            exp_ph = sorted(re.findall(r"\{\d+\}", en_resw[k]))
            got_ph = sorted(re.findall(r"\{\d+\}", v))
            if exp_ph != got_ph:
                errors.append(f"{label} gui[{k}]: placeholders mismatch (expected {exp_ph}, got {got_ph})")
            if v != en_resw[k] or k not in loc_resw:
                resw_updates[k] = v

        linux_clean = {}
        for src, v in linux_tr.items():
            if not ts_path.is_file() or src not in ts_sources:
                errors.append(f"{label} linux_tr: source not found in .ts catalog: {src[:60]}")
            if not isinstance(v, str) or not v.strip():
                errors.append(f"{label} linux_tr: translation must be non-empty for {src[:40]}")
                continue
            exp_pct = sorted(re.findall(r"%\d+", src))
            got_pct = sorted(re.findall(r"%\d+", v))
            if exp_pct != got_pct:
                errors.append(f"{label} linux_tr ({src[:40]}): % placeholders mismatch ({exp_pct} vs {got_pct})")
            exp_ph = sorted(re.findall(r"\{\d+\}", src))
            got_ph = sorted(re.findall(r"\{\d+\}", v))
            if exp_ph != got_ph:
                errors.append(f"{label} linux_tr ({src[:40]}): placeholders mismatch ({exp_ph} vs {got_ph})")
            if v != src:
                linux_clean[src] = v

        pack_clean: dict[str, dict[str, str]] = {}
        for pid, fields in packages.items():
            if pid not in pack_docs or not isinstance(fields, dict):
                errors.append(f"{label} packages: invalid package id {pid}")
                continue
            extra_keys = set(fields) - {"name", "description"}
            if extra_keys:
                errors.append(f"{label} packages[{pid}]: forbidden fields {sorted(extra_keys)}")
                continue
            entry = {}
            if "name" in fields:
                nm = fields["name"]
                if not isinstance(nm, str) or not nm.strip() or len(nm) > 100 or "\0" in nm:
                    errors.append(f"{label} package {pid}: invalid name")
                else:
                    entry["name"] = nm.strip()
            if "description" in fields:
                ds = fields["description"]
                if not isinstance(ds, str) or len(ds) > 2000 or "\0" in ds:
                    errors.append(f"{label} package {pid}: invalid description")
                elif ds.strip():
                    entry["description"] = ds
            if "name" not in entry:
                errors.append(f"{label} packages[{pid}]: non-empty translated name required")
            pack_clean[pid] = entry

        rule_clean: dict[str, dict[str, str]] = {}
        for pid, rmap in rules.items():
            if pid not in pack_docs or not isinstance(rmap, dict):
                errors.append(f"{label} rules: invalid package id {pid}")
                continue
            valid_rule_ids = {r["id"] for r in pack_docs[pid][1]["rules"]}
            r_out = {}
            for rid, rname in rmap.items():
                if rid not in valid_rule_ids:
                    errors.append(f"{label} rules[{pid}]: unknown rule id {rid}")
                    continue
                if not isinstance(rname, str) or not rname.strip() or len(rname.strip()) > 120 or "\0" in rname:
                    errors.append(f"{label} rule {pid}/{rid}: name must be 1-120 characters")
                    continue
                r_out[rid] = rname.strip()
            rule_clean[pid] = r_out

        prepared[tag] = {
            "resw": resw_updates, "linux_tr": linux_clean, "packages": pack_clean,
            "rules": rule_clean, "ts_path": ts_path,
        }

    if errors:
        print("Validation failed - no files written:", file=sys.stderr)
        for e in errors[:80]:
            print("  " + e, file=sys.stderr)
        if len(errors) > 80:
            print(f"  ... and {len(errors) - 80} more", file=sys.stderr)
        return 1

    # Apply .resw updates.
    touched_resw_by_tag = {}
    for tag, prep in prepared.items():
        resw_path = root / "windows" / "Strings" / tag / "Resources.resw"
        write_resw_values(resw_path, prep["resw"])
        loc_now = parse_resw(resw_path)
        touched_resw_by_tag[tag] = {k: loc_now[k] for k in prep["resw"]}

    # Apply package and rule i18n.
    for pid, (p, doc) in pack_docs.items():
        changed = False
        for tag, prep in prepared.items():
            if pid in prep["packages"] and prep["packages"][pid]:
                entry = dict(prep["packages"][pid])
                entry.pop("default", None)
                doc.setdefault("i18n", {})[tag] = entry
                changed = True
            rmap = prep["rules"].get(pid, {})
            for r in doc["rules"]:
                if r["id"] in rmap:
                    r.setdefault("i18n", {})[tag] = {"name": rmap[r["id"]]}
                    changed = True
        if changed:
            assert "name" not in doc and "description" not in doc
            for r in doc["rules"]:
                assert "name" not in r and "description" not in r
            p.write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    # Embed regenerated header.
    subprocess.run([sys.executable, str(root / "scripts" / "embed_builtin_rules.py")],
                   cwd=str(root), check=True)

    # macOS string catalogs for GUI resw keys written.
    update_manifest(root / "macos" / "gui" / "AgentRedactor" / "strings-manifest.json",
                    touched_resw_by_tag)
    update_xcstrings(root / "macos" / "gui" / "AgentRedactor" / "Localizable.xcstrings",
                     touched_resw_by_tag)

    # Qt catalogs: sync from resw first, then write linux_tr overrides.
    if not args.skip_qt_sync:
        subprocess.run([sys.executable, str(root / "linux" / "gui" / "i18n" / "sync_ts.py")],
                       cwd=str(root), check=True, stdout=subprocess.DEVNULL)
    for tag, prep in prepared.items():
        update_ts_linux_tr(prep["ts_path"], prep["linux_tr"])

    en_pkg_name = {pid: d["i18n"]["en"]["name"] for pid, (_, d) in pack_docs.items()}
    en_pkg_desc = {pid: d["i18n"]["en"].get("description", "") for pid, (_, d) in pack_docs.items()}
    en_rule_name = {pid: {r["id"]: r["i18n"]["en"]["name"] for r in d["rules"]}
                    for pid, (_, d) in pack_docs.items()}

    for tag, prep in prepared.items():
        raw = raw_inputs.get(tag, {})
        raw_gui = raw.get("gui") or {}
        raw_tr = raw.get("linux_tr") or {}
        raw_pkg = raw.get("packages") or {}
        raw_rules = raw.get("rules") or {}
        same_gui = sum(1 for k, v in raw_gui.items() if k in en_resw and v == en_resw[k])
        same_tr = sum(1 for k, v in raw_tr.items() if v == k)
        same_pkg = sum(1 for pid, f in raw_pkg.items() if isinstance(f, dict) and pid in en_pkg_name
                       and (f.get("name") == en_pkg_name[pid] or f.get("description") == en_pkg_desc[pid]))
        same_rules = sum(1 for pid, m in raw_rules.items() if isinstance(m, dict) and pid in en_rule_name
                         for rid, v in m.items() if en_rule_name[pid].get(rid) == v)
        print(f"{tag}: gui={len(prep['resw'])}, linux_tr={len(prep['linux_tr'])}, "
              f"packages={len(prep['packages'])}, rule_groups={len(prep['rules'])} | "
              f"same-as-English: gui={same_gui}, linux_tr={same_tr}, pkg_fields={same_pkg}, rules={same_rules}")
    print("Translation merge completed successfully.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
