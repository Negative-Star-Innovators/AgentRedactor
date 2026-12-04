from __future__ import annotations

import subprocess
import sys
from pathlib import Path

from scripts.package_third_party_notices import dpkg_candidates

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts/package_third_party_notices.py"


def generate(tmp_path: Path, platform: str, selfrelease: bool = False) -> str:
    onnx = tmp_path / "onnx"
    onnx.mkdir(exist_ok=True)
    (onnx / "LICENSE").write_text("test ONNX license", encoding="utf-8")
    (onnx / "ThirdPartyNotices.txt").write_text("test ONNX dependencies", encoding="utf-8")
    output = tmp_path / f"{platform}-{selfrelease}.txt"
    command = [
        sys.executable, str(SCRIPT), "--platform", platform,
        "--output", str(output), "--onnxruntime-root", str(onnx),
    ]
    if platform == "windows":
        package = tmp_path / "packages" / "Microsoft.Test.1.0.0"
        package.mkdir(parents=True)
        (package / "LICENSE.txt").write_text("test NuGet license", encoding="utf-8")
        command.extend(["--packages-dir", str(package.parent)])
    if selfrelease:
        command.append("--selfrelease")
    subprocess.run(command, check=True, capture_output=True, text=True, timeout=60)
    return output.read_text(encoding="utf-8")


def test_common_and_macos_notices(tmp_path: Path) -> None:
    store = generate(tmp_path, "macos")
    assert "OpenAI-PrivacyFilter-LICENSE" in store
    assert "test ONNX license" in store
    assert "test ONNX dependencies" in store
    assert "nlohmann-json-LICENSE" in store
    assert "OpenSSL-LICENSE" in store
    assert "Hugging Face Tokenizers and Rust dependencies" in store
    assert "Velopack-LICENSE\n" not in store
    assert "Velopack-LICENSE\n" in generate(tmp_path, "macos", selfrelease=True)


def test_windows_nuget_notices(tmp_path: Path) -> None:
    result = generate(tmp_path, "windows")
    assert "WIL-LICENSE" in result
    assert "Microsoft.Test.1.0.0 — LICENSE.txt" in result
    assert "test NuGet license" in result


def test_linux_license_set(tmp_path: Path) -> None:
    result = generate(tmp_path, "linux", selfrelease=True)
    assert "curl-COPYING" in result
    assert "LGPL-3.0" in result
    assert "GPL-3.0" in result
    assert "Velopack-LICENSE" in result


def test_linux_merged_usr_paths() -> None:
    candidates = dpkg_candidates("/lib/aarch64-linux-gnu/libICE.so.6")
    assert candidates[:2] == [
        "/lib/aarch64-linux-gnu/libICE.so.6",
        "/usr/lib/aarch64-linux-gnu/libICE.so.6",
    ]
