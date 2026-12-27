"""Static check that Linux AppImage CLI wrapper dispatch covers all CLI commands."""

from __future__ import annotations

import re
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]


def test_appimage_wrapper_dispatch_covers_cli_commands() -> None:
    cli_cpp = (REPO / "core" / "src" / "cli.cpp").read_text(encoding="utf-8")
    sh = (REPO / "linux" / "build-release.sh").read_text(encoding="utf-8")
    m = re.search(r"is_cli_arg\(\) \{\s*case \"\$1\" in\s*([^\)]+)\)\s*return 0", sh)
    assert m, "is_cli_arg case list not found in linux/build-release.sh"
    entries = set(m.group(1).split("|"))
    for name in ("packages", "rules", "allowlist", "regex", "keywords"):
        assert name in entries, f"{name} missing from AppImage CLI dispatch"
    for cmd in set(re.findall(r'cmd == L"([^"]+)"', cli_cpp)):
        if cmd == "/?":
            continue
        assert cmd in entries, f"CLI command '{cmd}' missing from AppImage wrapper dispatch"
    for hook in ("--selftest-rules", "--selftest-migrate-settings", "--selftest-locked-settings"):
        assert hook in entries, f"{hook} missing from AppImage wrapper dispatch"
