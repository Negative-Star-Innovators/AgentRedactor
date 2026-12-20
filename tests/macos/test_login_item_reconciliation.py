from __future__ import annotations

import subprocess
import sys
from pathlib import Path

import pytest

pytestmark = pytest.mark.skipif(sys.platform != "darwin", reason="macOS ServiceManagement test")

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "macos/gui/AgentRedactor/Core/LoginItemController.swift"

HARNESS = r'''
import ServiceManagement

func expect(
    _ store: Bool,
    _ setting: Bool,
    _ status: SMAppService.Status,
    _ previous: Bool?,
    _ expected: LoginItemReconciliation.Action
) {
    let actual = LoginItemReconciliation.action(
        storeBuild: store,
        settingEnabled: setting,
        serviceStatus: status,
        previouslyEnabled: previous)
    guard actual == expected else {
        fatalError("store=\(store) setting=\(setting) status=\(status.rawValue) previous=\(String(describing: previous)): \(actual) != \(expected)")
    }
}

expect(true, false, .notRegistered, nil, .none)
expect(true, true, .notRegistered, nil, .none)
expect(true, true, .notRegistered, false, .none)
expect(false, true, .notRegistered, nil, .register)
expect(false, true, .notRegistered, false, .register)
expect(false, true, .notFound, nil, .register)
expect(false, true, .notFound, false, .register)
expect(false, true, .notFound, true, .register)
expect(true, true, .notFound, nil, .none)
expect(true, true, .notFound, false, .none)
expect(true, true, .notFound, true, .none)
expect(false, false, .notFound, true, .none)
expect(true, true, .notRegistered, true, .persistDisabled)
expect(false, true, .notRegistered, true, .persistDisabled)
expect(true, false, .enabled, true, .unregister)
expect(false, false, .enabled, true, .unregister)
expect(false, true, .requiresApproval, false, .none)
expect(false, true, .requiresApproval, true, .none)
expect(false, true, .enabled, true, .none)
print("login-item reconciliation passed")
'''


def test_login_item_reconciliation(tmp_path: Path) -> None:
    main = tmp_path / "main.swift"
    executable = tmp_path / "login-item-tests"
    main.write_text(HARNESS, encoding="utf-8")
    subprocess.run(
        ["swiftc", str(SOURCE), str(main), "-o", str(executable)],
        check=True, capture_output=True, text=True, timeout=120)
    result = subprocess.run(
        [str(executable)], check=True, capture_output=True, text=True, timeout=30)
    assert result.stdout.strip() == "login-item reconciliation passed"
