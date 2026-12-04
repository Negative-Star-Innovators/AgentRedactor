#!/usr/bin/env python3
from __future__ import annotations

import argparse
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
NOTICES = ROOT / "third_party" / "notices"


def section(title: str, text: str) -> str:
    return f"\n\n{'=' * 80}\n{title}\n{'=' * 80}\n{text.strip()}\n"


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8-sig")


def onnx_file(root: Path, name: str) -> Path:
    candidates = [root / name, root / "share" / "onnxruntime" / name]
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    raise FileNotFoundError(f"ONNX Runtime {name} not found under {root}")


def nuget_notices(root: Path) -> list[tuple[str, Path]]:
    found = []
    prefixes = ("license", "notice", "thirdpartynotices", "copying")
    for package in sorted(p for p in root.iterdir() if p.is_dir()):
        package_notices = []
        for path in sorted(package.rglob("*")):
            if path.is_file() and path.name.lower().startswith(prefixes):
                package_notices.append((f"{package.name} — {path.relative_to(package)}", path))
        if not package_notices:
            raise FileNotFoundError(f"No license/notice file found for restored package {package.name}")
        found.extend(package_notices)
    return found


def dpkg_candidates(origin: str) -> list[str]:
    candidates = [origin]
    if origin.startswith("/lib/"):
        candidates.append("/usr/lib/" + origin.removeprefix("/lib/"))
    resolved = str(Path(origin).resolve())
    if resolved not in candidates:
        candidates.append(resolved)
    return candidates


def debian_notices(manifest: Path) -> list[tuple[str, str]]:
    origins = set()
    for line in read(manifest).splitlines():
        if not line.strip():
            continue
        _, origin = line.split("\t", 1)
        origins.add(origin)
    packages = set()
    for origin in sorted(origins):
        result = None
        for candidate in dpkg_candidates(origin):
            result = subprocess.run(
                ["dpkg-query", "-S", candidate], capture_output=True, text=True, check=False)
            if result.returncode == 0:
                break
        if result is None or result.returncode != 0:
            raise RuntimeError(f"No Debian package owns bundled file {origin}")
        packages.add(result.stdout.split(":", 1)[0].strip())
    notices = []
    for package in sorted(packages):
        copyright = Path("/usr/share/doc") / package / "copyright"
        if not copyright.is_file():
            raise FileNotFoundError(f"copyright file missing for bundled package {package}: {copyright}")
        notices.append((f"{package} — Debian/Ubuntu copyright", read(copyright)))
    return notices


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--platform", choices=("macos", "windows", "linux"), required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--onnxruntime-root", type=Path, required=True)
    parser.add_argument("--packages-dir", type=Path)
    parser.add_argument("--linux-origin-manifest", type=Path)
    parser.add_argument("--selfrelease", action="store_true")
    args = parser.parse_args()

    parts = [read(ROOT / "THIRD_PARTY_NOTICES.txt").strip()]
    static = ["OpenAI-PrivacyFilter-LICENSE.txt", "nlohmann-json-LICENSE.txt"]
    if args.platform == "macos":
        static.append("OpenSSL-LICENSE.txt")
    elif args.platform == "windows":
        static.append("WIL-LICENSE.txt")
    else:
        static.extend([
            "curl-COPYING.txt", "OpenSSL-LICENSE.txt", "LGPL-2.1.txt",
            "LGPL-3.0.txt", "GPL-3.0.txt",
        ])
    if args.selfrelease:
        static.append("Velopack-LICENSE.txt")
    for name in static:
        parts.append(section(name.removesuffix(".txt"), read(NOTICES / name)))

    for name in ("LICENSE", "ThirdPartyNotices.txt"):
        path = onnx_file(args.onnxruntime_root, name)
        parts.append(section(f"ONNX Runtime — {name}", read(path)))
    parts.append(section(
        "Hugging Face Tokenizers and Rust dependencies",
        read(ROOT / "third_party" / "hf_tokenizer" / "LICENSE.tokenizers")))

    if args.platform == "windows":
        if not args.packages_dir:
            raise ValueError("--packages-dir is required for Windows")
        for title, path in nuget_notices(args.packages_dir):
            parts.append(section(title, read(path)))
    if args.platform == "linux" and args.linux_origin_manifest:
        for title, text in debian_notices(args.linux_origin_manifest):
            parts.append(section(title, text))

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", encoding="utf-8", newline="\n") as handle:
        handle.write("".join(parts).rstrip() + "\n")
    print(f"Wrote {args.output}")


if __name__ == "__main__":
    main()
