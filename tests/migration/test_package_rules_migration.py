"""End-to-end v3 legacy per-profile rule migration into one Custom rules package."""

from __future__ import annotations

import http.server
import json
import os
import shutil
import subprocess
import threading
import time
import urllib.request
from pathlib import Path

import pytest

FIXTURES = Path(__file__).parent / "fixtures" / "settings"


def test_v3_legacy_rules_migrate_and_preserve_per_profile_redaction(agentredactor_exe, tmp_path):
    config = tmp_path / "cfg"
    config.mkdir()
    shutil.copy(FIXTURES / "v3_legacy_rules.json", config / "settings.json")

    env = os.environ.copy()
    env["AGENTREDACTOR_CONFIG_DIR"] = str(config)
    env["AGENTREDACTOR_DISABLE_KEYRING"] = "1"

    r = subprocess.run([str(agentredactor_exe), "--selftest-migrate-settings"],
                       env=env, capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, (r.stdout, r.stderr)

    disk = json.loads((config / "settings.json").read_text(encoding="utf-8"))
    assert disk["settings_version"] == 5
    # User rule contents live inside encrypted custom_packages envelope, never plaintext on disk.
    assert isinstance(disk.get("custom_packages"), dict) and disk["custom_packages"].get("_enc")
    assert "AlphaOnly" not in json.dumps(disk) and "BetaOnly" not in json.dumps(disk)
    for p in disk["profiles"]:
        assert p["rule_packages_migrated"] is True
        assert p["keywords"] == [] and p["regex_patterns"] == []
        assert p["enabled_package_ids"] == ["user.custom.default"]

    received = []

    class H(http.server.BaseHTTPRequestHandler):
        def do_POST(self):
            n = int(self.headers.get("Content-Length", "0"))
            body = self.rfile.read(n).decode("utf-8")
            received.append(body)
            payload = json.dumps({"ok": True}).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)

        def log_message(self, *a):
            pass

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 19079), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()

    proc = subprocess.Popen([str(agentredactor_exe), "--console"], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ctrl = json.loads((config / "control.json").read_text(encoding="utf-8")) if (config / "control.json").exists() else None
    for _ in range(100):
        if (config / "control.json").exists():
            ctrl = json.loads((config / "control.json").read_text(encoding="utf-8"))
            try:
                req = urllib.request.Request(
                    f"http://127.0.0.1:{ctrl['port']}/status",
                    headers={"Authorization": "Bearer " + ctrl["token"]},
                )
                urllib.request.urlopen(req, timeout=2).read()
                break
            except Exception:
                pass
        time.sleep(0.1)

    def cli(*args):
        res = subprocess.run([str(agentredactor_exe), *args], env=env, capture_output=True, text=True, timeout=30)
        return res.returncode, res.stdout.strip(), res.stderr.strip()

    try:
        # Shared Custom rules holds deduped union: AlphaOnly, SharedWord, BetaOnly (3 keywords)
        # and beta-\d{4}, common-\d+ (brace-normalized common-{,4} == common-{0,4}? {,4} -> {0,4}, common-\d+ distinct -> 2 regex)
        rc, out, _ = cli("rules", "list", "Custom rules")
        assert rc == 0, out
        rows = [l for l in out.splitlines() if l.strip()]
        kw_rows = [l for l in rows if "\tkeyword\t" in l]
        assert len(kw_rows) == 3, rows  # SharedWord deduped into one rule row

        def send(port, text):
            body = json.dumps({"model": "m", "messages": [{"role": "user", "content": text}]}).encode()
            req = urllib.request.Request(f"http://127.0.0.1:{port}/v1/chat/completions",
                                         data=body, method="POST", headers={"Content-Type": "application/json"})
            urllib.request.urlopen(req, timeout=15).read()
            return json.loads(received[-1])["messages"][-1]["content"]

        # Profile A originally had AlphaOnly enabled, SharedWord disabled, beta-\d{4} enabled, common-\d+ disabled.
        a_up = send(19080, "AlphaOnly BetaOnly SharedWord beta-1234 common-12")
        assert "AlphaOnly" not in a_up and "beta-1234" not in a_up
        assert "BetaOnly" in a_up and "SharedWord" in a_up and "common-12" in a_up, a_up

        # Profile B originally had SharedWord enabled, BetaOnly enabled, common-{,4} enabled, no AlphaOnly/beta-\d{4}.
        b_up = send(19081, "AlphaOnly BetaOnly SharedWord beta-1234 common-123")
        assert "BetaOnly" not in b_up and "SharedWord" not in b_up and "common-123" not in b_up
        assert "AlphaOnly" in b_up and "beta-1234" in b_up, b_up
    finally:
        try:
            req = urllib.request.Request(
                f"http://127.0.0.1:{ctrl['port']}/engine/stop",
                data=b"{}", method="POST",
                headers={"Authorization": "Bearer " + ctrl["token"], "Content-Type": "application/json"},
            )
            urllib.request.urlopen(req, timeout=5).read()
        except Exception:
            pass
        try:
            proc.wait(timeout=10)
        except Exception:
            proc.kill()
        srv.shutdown()
