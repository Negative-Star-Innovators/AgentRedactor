"""Engine-level dry-run verification of bundled rule fixtures on a clean profile."""

from __future__ import annotations

import json
import socket
import urllib.error
import urllib.request
from pathlib import Path

import pytest

PROJECT_ROOT = Path(__file__).resolve().parents[2]
STEMS = [
    "cloud-secrets",
    "private-keys-credentials",
    "financial-cards-iban",
    "government-ids",
]


def _req(engine, method: str, path: str, body=None):
    ctrl = json.loads((engine.config_dir / "control.json").read_text(encoding="utf-8"))
    data = json.dumps(body).encode("utf-8") if body is not None else None
    req = urllib.request.Request(
        f"http://127.0.0.1:{ctrl['port']}{path}",
        data=data,
        method=method,
        headers={"Authorization": "Bearer " + ctrl["token"], "Content-Type": "application/json"},
    )
    try:
        with urllib.request.urlopen(req, timeout=20) as resp:
            raw = resp.read().decode("utf-8")
            return resp.status, (json.loads(raw) if raw else {})
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode("utf-8")


def _common_affixes(a: str, b: str) -> tuple[str, str]:
    p = 0
    while p < len(a) and p < len(b) and a[p] == b[p]:
        p += 1
    s = 0
    while s < len(a) - p and s < len(b) - p and a[len(a) - 1 - s] == b[len(b) - 1 - s]:
        s += 1
    return a[:p], (a[len(a) - s:] if s else "")


@pytest.mark.parametrize("stem", STEMS)
def test_builtin_fixture_cases_redact_expected_spans_in_engine(engine, stem: str) -> None:
    pack_doc = json.loads(
        (PROJECT_ROOT / "rules" / "builtin" / f"{stem}.arpkg.json").read_text(encoding="utf-8"))
    test_doc = json.loads(
        (PROJECT_ROOT / "rules" / "builtin" / "tests" / f"{stem}.tests.json").read_text(encoding="utf-8"))

    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]

    rc = engine.run_cli("profiles", "add", f"Fixture_{stem}", "--port", str(port))
    assert rc.returncode == 0, rc.stdout + rc.stderr
    profs = _req(engine, "GET", "/profiles")[1]
    prof = next(p for p in profs if p.get("alias") == f"Fixture_{stem}")
    pid = prof["id"]

    created_pkgs = []
    try:
        # Isolate profile: turn off every built-in and custom package on this profile.
        for p in _req(engine, "GET", f"/packages?profile={pid}")[1]["packages"]:
            _req(engine, "PUT", f"/profiles/{pid}/packages/{p['id']}", {"enabled": False})

        rules_by_id = {r["id"]: r for r in pack_doc["rules"]}
        for group in test_doc.get("rule_cases", []):
            rid = group["rule_id"]
            src_rule = rules_by_id[rid]
            st, created = _req(engine, "POST", "/packages", {
                "name": f"FixtureOnly_{stem}_{rid[:40]}",
                "profileId": pid,
                "enableOnProfile": True,
            })
            assert st == 200, (st, created)
            tmp_pkg = created["package"]["id"]
            created_pkgs.append(tmp_pkg)
            # Make sure the temporary package is the ONLY enabled one on this profile.
            for p in _req(engine, "GET", f"/packages?profile={pid}")[1]["packages"]:
                if p["id"] != tmp_pkg and p.get("enabledForProfile"):
                    _req(engine, "PUT", f"/profiles/{pid}/packages/{p['id']}", {"enabled": False})

            body = {k: v for k, v in src_rule.items() if k not in ("id", "i18n", "enabled")}
            body["enabled"] = True
            st, added = _req(engine, "POST", f"/packages/{tmp_pkg}/rules", body)
            assert st == 200, (st, added)

            for case in group.get("cases", []):
                text = "".join(case["input_parts"]) if "input_parts" in case else case["input"]
                expected = case.get("expected", text)
                st, prev = _req(engine, "POST", f"/profiles/{pid}/test-redaction", {
                    "text": text, "includeRules": True, "includeAiModel": False,
                })
                assert st == 200, (st, prev)
                got = prev["redactedText"]
                if expected == text:
                    assert got == text, (rid, text, got)
                else:
                    pre, suf = _common_affixes(text, expected)
                    assert got.startswith(pre) and got.endswith(suf), (rid, text, expected, got)
                    tail = got[len(pre): len(got) - len(suf) if suf else len(got)]
                    removed = text[len(pre): len(text) - len(suf) if suf else len(text)]
                    assert "REDACTED_" in tail and removed not in tail, (rid, text, expected, got)
    finally:
        for pkg_id in created_pkgs:
            _req(engine, "DELETE", f"/packages/{pkg_id}")
        engine.run_cli("profiles", "delete", pid)
