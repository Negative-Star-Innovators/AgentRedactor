"""Integration tests for package-native rules, allowlist, import/export, and dry-run."""

from __future__ import annotations

import http.server
import json
import threading
import urllib.error
import urllib.request
from pathlib import Path

import pytest


class _EchoUpstream:
    def __init__(self):
        self.last_user = ""
        outer = self

        class H(http.server.BaseHTTPRequestHandler):
            def do_POST(self):
                n = int(self.headers.get("Content-Length", "0"))
                body = json.loads(self.rfile.read(n).decode("utf-8"))
                outer.last_user = body.get("messages", [{}])[-1].get("content", "") if body.get("messages") else ""
                payload = json.dumps({"choices": [{"message": {"role": "assistant", "content": outer.last_user}}]}).encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                self.wfile.write(payload)

            def log_message(self, *a):
                pass

        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.port = self.srv.server_address[1]
        self.url = f"http://127.0.0.1:{self.port}"
        self.thread = threading.Thread(target=self.srv.serve_forever, daemon=True)
        self.thread.start()

    def close(self):
        self.srv.shutdown()
        self.srv.server_close()


@pytest.fixture()
def echo_upstream():
    u = _EchoUpstream()
    yield u
    u.close()


def _ctl(engine, method: str, path: str, body=None):
    ctrl = json.loads((engine.config_dir / "control.json").read_text(encoding="utf-8"))
    data = json.dumps(body).encode("utf-8") if body is not None else None
    req = urllib.request.Request(
        f"http://127.0.0.1:{ctrl['port']}{path}",
        data=data,
        method=method,
        headers={"Authorization": "Bearer " + ctrl["token"], "Content-Type": "application/json"},
    )
    with urllib.request.urlopen(req, timeout=15) as resp:
        raw = resp.read().decode("utf-8")
        return json.loads(raw) if raw else {}


def _ctl_status(engine, method: str, path: str, body=None) -> tuple[int, dict]:
    ctrl = json.loads((engine.config_dir / "control.json").read_text(encoding="utf-8"))
    data = json.dumps(body).encode("utf-8") if body is not None else None
    req = urllib.request.Request(
        f"http://127.0.0.1:{ctrl['port']}{path}",
        data=data,
        method=method,
        headers={"Authorization": "Bearer " + ctrl["token"], "Content-Type": "application/json"},
    )
    try:
        with urllib.request.urlopen(req, timeout=15) as resp:
            raw = resp.read().decode("utf-8")
            return resp.status, (json.loads(raw) if raw else {})
    except urllib.error.HTTPError as e:
        raw = e.read().decode("utf-8")
        return e.code, (json.loads(raw) if raw else {})


def _proxy_round_trip(engine, text: str) -> tuple[str, str]:
    body = json.dumps({"model": "m", "stream": False, "messages": [{"role": "user", "content": text}]}).encode("utf-8")
    req = urllib.request.Request(f"http://127.0.0.1:{engine.proxy_port}/v1/chat/completions",
                                 data=body, method="POST", headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=20) as resp:
        j = json.loads(resp.read().decode("utf-8"))
    return j["choices"][0]["message"]["content"], ""


def _upstream_user(engine, text: str, upstream: _EchoUpstream | None = None) -> str:
    body = json.dumps({"model": "m", "stream": False, "messages": [{"role": "user", "content": text}]}).encode("utf-8")
    req = urllib.request.Request(f"http://127.0.0.1:{engine.proxy_port}/v1/chat/completions",
                                 data=body, method="POST", headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=20) as resp:
        resp.read()
    if upstream is not None:
        return upstream.last_user
    return ""


def test_legacy_regex_and_keywords_are_stubs_without_mutation(engine) -> None:
    before = _ctl(engine, "GET", "/packages")
    for args in (("regex", "list"), ("regex", "add", "abc"), ("keywords", "list"),
                 ("keywords", "add", "xyz")):
        r = engine.run_cli(*args)
        assert r.returncode == 2, (args, r.stdout)
        assert "agentredactor rules" in r.stdout
    after = _ctl(engine, "GET", "/packages")
    assert before == after


def test_custom_package_crud_per_profile_enable_and_builtin_protection(engine) -> None:
    r = engine.run_cli("packages", "create", "TeamPack", "--description", "team terms")
    assert r.returncode == 0, r.stdout
    pkg_id = r.stdout.split("created package ")[1].split(" ")[0].strip()

    assert engine.run_cli("rules", "add", "TeamPack", "keyword", "TeamSecretKw").returncode == 0
    assert engine.run_cli("rules", "add", "TeamPack", "regex", r"ts-[0-9]{6}").returncode == 0
    assert engine.run_cli("packages", "enable", "TeamPack", "--profile", "1").returncode == 0
    r = engine.run_cli("rules", "list", "TeamPack", "--profile", "1")
    assert r.returncode == 0 and "TeamSecretKw" in r.stdout

    # Per-profile rule override: disable rule for profile 1 only.
    r = engine.run_cli("rules", "disable", "TeamPack", "TeamSecretKw", "--profile", "1")
    assert r.returncode == 0, r.stdout
    r = engine.run_cli("rules", "list", "TeamPack", "--profile", "1")
    row = next(l for l in r.stdout.splitlines() if "TeamSecretKw" in l)
    assert "\tdisabled\t" in row, row
    # Package default unaffected on a listing without profile.
    r = engine.run_cli("rules", "list", "TeamPack")
    row = next(l for l in r.stdout.splitlines() if "TeamSecretKw" in l)
    assert "\tenabled\t" in row, row

    r = engine.run_cli("packages", "create", "teampack")
    assert r.returncode == 1 and "exists" in r.stdout

    assert engine.run_cli("packages", "rename", pkg_id, "TeamPackRenamed").returncode == 0
    assert engine.run_cli("packages", "rename", "TeamPackRenamed", "TeamPack").returncode == 0

    assert engine.run_cli("packages", "delete", pkg_id).returncode == 0
    r = engine.run_cli("packages", "list")
    assert pkg_id not in r.stdout


def test_official_package_readonly_and_per_profile_toggles(engine) -> None:
    pkg = "com.agentredactor.packs.cloud-secrets"
    pid = _ctl(engine, "GET", "/profiles")[0]["id"]

    status, body = _ctl_status(engine, "PUT", f"/packages/{pkg}", {"name": "Hijacked", "description": "x"})
    assert status == 400 and body.get("error") == "official_readonly", (status, body)
    assert "read-only" in body.get("message", "")

    status, body = _ctl_status(engine, "POST", f"/packages/{pkg}/rules",
                              {"type": "keyword", "value": "CustomInBuiltinKw"})
    assert status == 400 and body.get("error") == "official_readonly", (status, body)

    r = engine.run_cli("rules", "add", pkg, "keyword", "CustomInBuiltinKw")
    assert r.returncode != 0
    r_list = engine.run_cli("rules", "list", pkg)
    assert "CustomInBuiltinKw" not in r_list.stdout

    detail = _ctl(engine, "GET", f"/packages/{pkg}/rules?profile={pid}")
    rule = next(x for x in detail["rules"] if x["id"] == "aws-access-key-id")
    rid = rule["id"]

    status, body = _ctl_status(engine, "PUT", f"/packages/{pkg}/rules/{rid}", {"name": "Renamed"})
    assert status == 400 and body.get("error") == "official_readonly", (status, body)
    status, body = _ctl_status(engine, "DELETE", f"/packages/{pkg}/rules/{rid}")
    assert status == 400 and body.get("error") == "official_readonly", (status, body)
    status, body = _ctl_status(engine, "POST", f"/packages/{pkg}/rules/{rid}/enabled", {"enabled": False})
    assert status == 400 and body.get("error") == "official_readonly", (status, body)

    try:
        # Per-profile rule toggle works via API and persists override only for this profile.
        status, body = _ctl_status(engine, "POST", f"/packages/{pkg}/rules/{rid}/enabled",
                                  {"enabled": False, "profileId": pid})
        assert status == 200, (status, body)
        p_rules = _ctl(engine, "GET", f"/packages/{pkg}/rules?profile={pid}")["rules"]
        assert next(x for x in p_rules if x["id"] == rid)["enabledForProfile"] is False

        # Per-profile package toggle via API and CLI.
        status, body = _ctl_status(engine, "PUT", f"/profiles/{pid}/packages/{pkg}", {"enabled": False})
        assert status == 200 and pkg not in body.get("enabledPackageIds", []), (status, body)
        assert engine.run_cli("packages", "enable", pkg, "--profile", str(pid)).returncode == 0
    finally:
        _ctl_status(engine, "POST", f"/packages/{pkg}/rules/{rid}/enabled", {"enabled": True, "profileId": pid})
        _ctl_status(engine, "PUT", f"/profiles/{pid}/packages/{pkg}", {"enabled": True})


def test_official_delete_restore_and_restart_persistence(engine) -> None:
    pkg = "com.agentredactor.packs.government-ids"
    profs = _ctl(engine, "GET", "/profiles")
    pid = profs[0]["id"]
    prof_selector = str(pid)
    for pr in profs:
        _ctl(engine, "PUT", f"/profiles/{pr['id']}/packages/{pkg}", {"enabled": False})

    try:
        assert engine.run_cli("packages", "delete", pkg).returncode == 0
        assert pkg not in engine.run_cli("packages", "list").stdout
        builtin_out = engine.run_cli("packages", "builtin").stdout
        row = next(l for l in builtin_out.splitlines() if l.startswith(pkg))
        assert "  available  " in row, row

        # Restart engine: deleted official package must NOT resurrect.
        engine.stop()
        engine.start()
        assert pkg not in engine.run_cli("packages", "list").stdout

        # Restore to library without enabling on any profile.
        assert engine.run_cli("packages", "restore", pkg).returncode == 0
        assert pkg in engine.run_cli("packages", "list").stdout
        cat = _ctl(engine, "GET", "/builtin-packages/catalog")
        entry = next(x for x in cat["packages"] if x["id"] == pkg)
        assert entry["installed"] is True
        for pr in profs:
            pov = _ctl(engine, "GET", f"/packages?profile={pr['id']}")["packages"]
            assert next(x for x in pov if x["id"] == pkg)["enabledForProfile"] is False

        # Restore + enable on one profile via CLI --profile.
        assert engine.run_cli("packages", "restore", pkg, "--profile", prof_selector).returncode == 0
        pov1 = _ctl(engine, "GET", f"/packages?profile={pid}")["packages"]
        assert next(x for x in pov1 if x["id"] == pkg)["enabledForProfile"] is True
    finally:
        _ctl_status(engine, "POST", "/builtin-packages/install", {"packageIds": [pkg], "enableOnProfile": False})
        for pr in _ctl(engine, "GET", "/profiles"):
            _ctl_status(engine, "PUT", f"/profiles/{pr['id']}/packages/{pkg}", {"enabled": False})


def test_cli_validator_flag_and_official_import_to_custom(engine, tmp_path: Path) -> None:
    r = engine.run_cli("packages", "create", "ValPack")
    assert r.returncode == 0, r.stdout
    pkg_id = r.stdout.split("created package ")[1].split(" ")[0].strip()
    patterns = {
        "luhn": r"zzluhn[0-9]{6}",
        "iban": r"zziban[0-9]{6}",
        "br-cpf": r"zzcpf[0-9]{6}",
        "fr-nir": r"zznir[0-9]{6}",
        "it-codice-fiscale": r"zzit[0-9]{6}",
        "kr-rrn": r"zzkr[0-9]{6}",
        "cn-resident-id": r"zzcn[0-9]{6}",
        "de-svnr": r"zzde[0-9]{6}",
    }
    try:
        for vname, pat in patterns.items():
            res = engine.run_cli("rules", "add", pkg_id, "regex", pat, "--validator", vname)
            assert res.returncode == 0, (vname, res.stdout, res.stderr)
        listing = engine.run_cli("rules", "list", pkg_id).stdout
        for vname in patterns:
            assert f"(validator={vname})" in listing

        assert engine.run_cli("rules", "add", pkg_id, "regex", r"zzbad[0-9]+", "--validator", "bogus").returncode == 2
        assert engine.run_cli("rules", "add", pkg_id, "keyword", "ValKw", "--validator", "luhn").returncode == 2

        # Export official (i18n layout, no root name) -> import as editable custom package.
        exp_file = tmp_path / "gov_official.arpkg.json"
        assert engine.run_cli("packages", "export", "com.agentredactor.packs.government-ids", str(exp_file)).returncode == 0
        doc = json.loads(exp_file.read_text(encoding="utf-8"))
        assert "i18n" in doc and "name" not in doc
        assert doc["i18n"]["en"]["default"] is True

        before_ids = {p["id"] for p in _ctl(engine, "GET", "/packages")["packages"]}
        imported = engine.run_cli("packages", "import", str(exp_file))
        assert imported.returncode == 0, imported.stdout
        after_pkgs = _ctl(engine, "GET", "/packages")["packages"]
        new_pkgs = [p for p in after_pkgs if p["id"] not in before_ids]
        assert len(new_pkgs) == 1, new_pkgs
        cid = new_pkgs[0]["id"]
        assert cid != "com.agentredactor.packs.government-ids"
        assert new_pkgs[0]["builtin"] is False and new_pkgs[0]["ruleCount"] == len(doc["rules"])
        assert engine.run_cli("packages", "rename", cid, "GovImportedEditable").returncode == 0
        for line in _ctl(engine, "GET", f"/packages/{cid}/rules")["rules"][:1]:
            assert engine.run_cli("rules", "remove", cid, line["id"]).returncode == 0
        engine.run_cli("packages", "delete", cid)
    finally:
        engine.run_cli("packages", "delete", pkg_id)


def test_proxy_redaction_allowlist_and_dry_run_stats(engine, echo_upstream) -> None:
    assert engine.run_cli("set", "upstream-url", echo_upstream.url).returncode == 0
    assert engine.run_cli("set", "use-ai-model", "false").returncode == 0

    added_ids = []
    for args in (
        ("rules", "add", "Custom rules", "keyword", "ProjectZeta", "--whole-word"),
        ("rules", "add", "Custom rules", "regex", r"tok-[A-Z]{6}"),
    ):
        r = engine.run_cli(*args)
        assert r.returncode == 0, r.stdout
        added_ids.append(r.stdout.split("added rule ")[1].split(" ")[0])

    try:
        up = _upstream_user(engine, "ProjectZeta tok-ABCDEF ProjectZeta2 tok-abcdef", echo_upstream)
        assert "ProjectZeta2" in up and "tok-abcdef" in up
        assert "ProjectZeta " not in up and "ProjectZeta\n" not in up and "ProjectZeta" != up
        # First two originals replaced by labels, rest preserved
        assert up.count("<<REDACTED_KEYWORD_") == 1 and up.count("<<REDACTED_REGEX_") == 1, up

        stats_before = _ctl(engine, "GET", "/profiles")[0]["stats"]
        pid = _ctl(engine, "GET", "/profiles")[0]["id"]
        prev = _ctl(engine, "POST", f"/profiles/{pid}/test-redaction",
                    {"text": "ProjectZeta tok-ABCDEF ProjectZeta2", "includeAiModel": False})
        stats_after = _ctl(engine, "GET", "/profiles")[0]["stats"]
        assert stats_before == stats_after, (stats_before, stats_after)
        assert "ProjectZeta2" in prev["redactedText"]

        # Allowlist keyword spares ProjectZeta from redaction on live proxy.
        r = engine.run_cli("allowlist", "add", "ProjectZeta")
        assert r.returncode == 0, r.stdout
        up2 = _upstream_user(engine, "ProjectZeta and tok-ABCDEF", echo_upstream)
        assert "ProjectZeta" in up2 and "tok-ABCDEF" not in up2, up2

        # Master allowlist toggle off restores redaction without deleting entries.
        assert engine.run_cli("allowlist", "disable").returncode == 0
        up3 = _upstream_user(engine, "ProjectZeta here", echo_upstream)
        assert "ProjectZeta" not in up3, up3
        assert engine.run_cli("allowlist", "enable").returncode == 0

        # Broad allow entry requires --yes
        r = engine.run_cli("allowlist", "add", "x")
        assert r.returncode == 1 and "--yes" in r.stdout
        assert engine.run_cli("allowlist", "add", "x", "--yes").returncode == 0
    finally:
        r = engine.run_cli("allowlist", "list")
        for line in r.stdout.splitlines()[1:]:
            parts = line.split("\t")
            if len(parts) > 1:
                engine.run_cli("allowlist", "remove", parts[1])
        for rid in added_ids:
            engine.run_cli("rules", "remove", "Custom rules", rid)
        engine.run_cli("allowlist", "enable")


def test_package_export_import_conflicts_and_round_trip(engine, tmp_path: Path) -> None:
    assert engine.run_cli("packages", "create", "ExportMe", "--description", "desc").returncode == 0
    assert engine.run_cli("rules", "add", "ExportMe", "keyword", "ExportKw", "--name", "Exp name").returncode == 0
    assert engine.run_cli("rules", "add", "ExportMe", "regex", r"prefix=(exp[a-z]{4})", "--group", "1", "--name", "Grouped").returncode == 0

    out_file = tmp_path / "exportme.arpkg.json"
    r = engine.run_cli("packages", "export", "ExportMe", str(out_file))
    assert r.returncode == 0, r.stdout
    doc = json.loads(out_file.read_text(encoding="utf-8"))
    assert doc["format"] == "agent-redactor-ruleset" and doc["format_version"] == 1
    assert doc["name"] == "ExportMe"
    assert any(x.get("name") == "Grouped" and x.get("group") == 1 for x in doc["rules"])

    r = engine.run_cli("packages", "export", "ExportMe", str(out_file))
    assert r.returncode == 1 and "--force" in r.stdout
    assert engine.run_cli("packages", "export", "ExportMe", str(out_file), "--force").returncode == 0

    r = engine.run_cli("packages", "import", str(out_file), "--on-conflict", "rename")
    assert r.returncode == 0, r.stdout
    r = engine.run_cli("packages", "list")
    assert "ExportMe (2)" in r.stdout

    count_before = len(engine.run_cli("packages", "list").stdout.splitlines())
    r = engine.run_cli("packages", "import", str(out_file), "--on-conflict", "skip")
    assert r.returncode == 0
    assert len(engine.run_cli("packages", "list").stdout.splitlines()) == count_before

    bad_doc = dict(doc)
    bad_doc["name"] = "ShouldNeverImport"
    bad_doc["id"] = "bad-package-import"
    bad_doc["rules"] = [
        {"id": "r1", "type": "keyword", "value": "Same"},
        {"id": "r2", "type": "keyword", "value": "Same"},
        {"id": "r3", "type": "regex", "value": "x*"},
    ]
    bad_file = tmp_path / "bad.arpkg.json"
    bad_file.write_text(json.dumps(bad_doc), encoding="utf-8")
    r = engine.run_cli("packages", "import", str(bad_file))
    assert r.returncode == 1 and "ShouldNeverImport" not in engine.run_cli("packages", "list").stdout

    builtin_exp = tmp_path / "builtin_exp.arpkg.json"
    assert engine.run_cli("packages", "export", "com.agentredactor.packs.government-ids", str(builtin_exp)).returncode == 0
    r = engine.run_cli("packages", "import", str(builtin_exp), "--on-conflict", "replace")
    assert r.returncode == 1

    for name in ("ExportMe", "ExportMe (2)"):
        engine.run_cli("packages", "delete", name)


def test_case_in_pattern_and_capture_group_via_cli_and_dry_run(engine, echo_upstream) -> None:
    assert engine.run_cli("set", "upstream-url", echo_upstream.url).returncode == 0
    assert engine.run_cli("set", "use-ai-model", "false").returncode == 0
    r1 = engine.run_cli("rules", "add", "Custom rules", "regex", r"key=([A-Za-z]{8})", "--group", "1")
    r2 = engine.run_cli("rules", "add", "Custom rules", "keyword", "MixedCase", "--ignore-case", "--whole-word")
    assert r1.returncode == 0 and r2.returncode == 0
    rid1 = r1.stdout.split("added rule ")[1].split(" ")[0]
    rid2 = r2.stdout.split("added rule ")[1].split(" ")[0]
    try:
        wire_user = _upstream_user(engine, "key=AbCdEfGh and MIXEDCASE here", echo_upstream)
        # Mock echoes redacted user content; check wire via proxy unredacted restoration separately:
        assert "key=AbCdEfGh" not in wire_user and "key=" in wire_user
        prev = _ctl(engine, "POST", f"/profiles/{_ctl(engine, 'GET', '/profiles')[0]['id']}/test-redaction",
                    {"text": "key=AbCdEfGh and MIXEDCASE here", "includeAiModel": False})
        rt = prev["redactedText"]
        assert "AbCdEfGh" not in rt and "key=" in rt, rt
        assert "MIXEDCASE" not in rt, rt
    finally:
        engine.run_cli("rules", "remove", "Custom rules", rid1)
        engine.run_cli("rules", "remove", "Custom rules", rid2)



def test_rule_add_scoped_to_profile_by_default(engine):
    import socket
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        port2 = s.getsockname()[1]

    r = engine.run_cli("profiles", "add", "ScopeP2", "--port", str(port2))
    assert r.returncode == 0, r.stdout + r.stderr

    profs = _ctl(engine, "GET", "/profiles")
    p1 = next(p for p in profs if p["alias"] != "ScopeP2")
    p2 = next(p for p in profs if p["alias"] == "ScopeP2")

    added = _ctl(engine, "POST", "/packages/user.custom.default/rules", {
        "type": "keyword", "value": "ScopeOnlyOne", "case_sensitive": False,
        "profileId": p1["id"],
    })
    rule_id = added["rule"]["id"]

    d1 = _ctl(engine, "GET", f"/packages/user.custom.default/rules?profile={p1['id']}")
    d2 = _ctl(engine, "GET", f"/packages/user.custom.default/rules?profile={p2['id']}")
    r1 = next(x for x in d1["rules"] if x["id"] == rule_id)
    r2 = next(x for x in d2["rules"] if x["id"] == rule_id)
    assert r1["enabledForProfile"] is True
    assert r2["enabledForProfile"] is False

    en = engine.run_cli("rules", "enable", "user.custom.default", rule_id, "--profile", "ScopeP2")
    assert en.returncode == 0, en.stdout + en.stderr
    d2_after = _ctl(engine, "GET", f"/packages/user.custom.default/rules?profile={p2['id']}")
    assert next(x for x in d2_after["rules"] if x["id"] == rule_id)["enabledForProfile"] is True

    # Explicit enabled flag (CLI default path) still sets base rule enabled for all.
    cli_add = engine.run_cli("rules", "add", "user.custom.default", "keyword", "SharedDefaultKw")
    assert cli_add.returncode == 0, cli_add.stdout + cli_add.stderr
    d2_shared = _ctl(engine, "GET", f"/packages/user.custom.default/rules?profile={p2['id']}")
    assert next(x for x in d2_shared["rules"] if x["value"] == "SharedDefaultKw")["enabledForProfile"] is True



def test_dry_run_include_rules_flag(engine) -> None:
    out = engine.run_cli("rules", "add", "Custom rules", "keyword", "IncludeFlagKw777")
    assert out.returncode == 0, out.stdout
    rid = out.stdout.split("added rule ")[1].split(" ")[0]
    try:
        pid = _ctl(engine, "GET", "/profiles")[0]["id"]
        rules_only = _ctl(engine, "POST", f"/profiles/{pid}/test-redaction",
                          {"text": "token IncludeFlagKw777", "includeRules": True, "includeAiModel": False})
        assert "IncludeFlagKw777" not in rules_only["redactedText"], rules_only
        no_rules = _ctl(engine, "POST", f"/profiles/{pid}/test-redaction",
                        {"text": "token IncludeFlagKw777", "includeRules": False, "includeAiModel": False})
        assert "IncludeFlagKw777" in no_rules["redactedText"], no_rules
    finally:
        engine.run_cli("rules", "remove", "Custom rules", rid)
