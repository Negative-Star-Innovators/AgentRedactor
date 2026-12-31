"""Headless settings-schema migration tests.

Each test drives the real agentredactor binary (AgentRedactorUI.exe on
Windows, the Linux engine binary elsewhere) with --selftest-migrate-settings
against an isolated config dir (AGENTREDACTOR_CONFIG_DIR) — no GUI session is
needed. The exe path comes from AGENTREDACTOR_EXE or the local build;
the whole module skips when no binary is available. See tests/migration/README.md.
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
from pathlib import Path

import pytest

FIXTURES = Path(__file__).parent / "fixtures" / "settings"

# Defaults the app fills in for keys missing from a settings file
# (SettingsManager ctor in src/settings_manager.cpp).
APP_DEFAULTS = {
    "app_language": "",
    "installed_official_package_ids": [
        "com.agentredactor.packs.cloud-secrets",
        "com.agentredactor.packs.private-keys-credentials",
        "com.agentredactor.packs.financial-cards-iban",
        "com.agentredactor.packs.government-ids",
    ],
    "logging_enabled": False,
    "settings_version": 5,
    "start_on_boot": True,
}


def _migration_fixtures() -> list[Path]:
    return sorted(
        p
        for pattern in ("v1_*.json", "v2_*.json")
        for p in FIXTURES.glob(pattern)
        if not p.name.endswith(".expected.json")
    )


def _expected_path(fixture: Path) -> Path:
    return fixture.with_name(fixture.name.replace(".json", ".expected.json"))


@pytest.mark.parametrize("fixture", _migration_fixtures(), ids=lambda p: p.name)
def test_older_fixture_migrates_to_current(fixture: Path, run_selftest, tmp_path):
    expected_path = _expected_path(fixture)
    assert expected_path.is_file(), f"missing expected-output fixture {expected_path}"

    shutil.copy(fixture, tmp_path / "settings.json")
    result = run_selftest(tmp_path)

    assert result.returncode == 0, f"selftest failed: {result.stdout} {result.stderr}"
    assert "SETTINGS_MIGRATION_OK" in result.stdout

    migrated = json.loads((tmp_path / "settings.json").read_text(encoding="utf-8"))
    expected = json.loads(expected_path.read_text(encoding="utf-8"))
    if "custom_packages" not in expected and "custom_packages" in migrated:
        # Explicit Custom rules package is encrypted in the on-disk envelope.
        envelope = migrated.pop("custom_packages")
        assert isinstance(envelope, dict) and envelope.get("_enc")
    assert migrated == expected
    assert migrated["settings_version"] == 5
    assert "verbose_logging" not in migrated


def test_current_v5_fixture_is_left_untouched(run_selftest, tmp_path):
    fixture = FIXTURES / "v5_defaults.json"
    original_bytes = fixture.read_bytes()
    shutil.copy(fixture, tmp_path / "settings.json")

    result = run_selftest(tmp_path)

    assert result.returncode == 0, f"selftest failed: {result.stdout} {result.stderr}"
    assert "SETTINGS_MIGRATION_OK" in result.stdout
    # Already current-schema with all defaults present: the app must not
    # rewrite the file at all.
    assert (tmp_path / "settings.json").read_bytes() == original_bytes


def test_corrupt_json_is_backed_up_and_reset(run_selftest, tmp_path):
    corrupt = b'{"start_on_boot": true, "verbose_log'
    (tmp_path / "settings.json").write_bytes(corrupt)

    result = run_selftest(tmp_path)

    assert result.returncode == 0, f"selftest failed: {result.stdout} {result.stderr}"
    assert "SETTINGS_MIGRATION_OK" in result.stdout

    # A fresh, valid, schema-current settings file is produced.
    repaired = json.loads((tmp_path / "settings.json").read_text(encoding="utf-8"))
    assert repaired == APP_DEFAULTS

    # The unreadable original is preserved as a timestamped backup.
    backups = list(tmp_path.glob("settings.json.corrupt-*.bak"))
    assert len(backups) == 1, f"expected one .corrupt-*.bak, found {backups}"
    assert backups[0].read_bytes() == corrupt


def test_wrong_typed_values_do_not_crash(run_selftest, tmp_path):
    # Valid JSON, wrong types for known keys. The app only fills in *missing*
    # keys — it does not re-type existing ones — so "start_on_boot" keeps its
    # (bogus) value; the contract under test is: no crash, file stays valid
    # JSON, schema version is stamped, missing defaults are applied.
    (tmp_path / "settings.json").write_text(
        '{"start_on_boot": "yes"}', encoding="utf-8"
    )

    result = run_selftest(tmp_path)

    assert result.returncode == 0, f"selftest failed: {result.stdout} {result.stderr}"
    assert "SETTINGS_MIGRATION_OK" in result.stdout

    repaired = json.loads((tmp_path / "settings.json").read_text(encoding="utf-8"))
    assert repaired["settings_version"] == 5
    assert repaired["logging_enabled"] is False
    assert repaired["app_language"] == ""


def test_locked_settings_survive_global_saves_and_restart(agentredactor_exe, tmp_path):
    env = os.environ.copy()
    env["AGENTREDACTOR_CONFIG_DIR"] = str(tmp_path)
    env["AGENTREDACTOR_DISABLE_KEYRING"] = "1"
    result = subprocess.run(
        [str(agentredactor_exe), "--selftest-locked-settings"],
        env=env,
        capture_output=True,
        text=True,
        timeout=60,
    )

    assert result.returncode == 0, f"selftest failed: {result.stdout} {result.stderr}"
    assert "LOCKED_SETTINGS_OK" in result.stdout
