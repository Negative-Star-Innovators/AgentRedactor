# Agent Redactor

[![Emerging in Awesome AI Agents](https://img.shields.io/badge/Emerging_in-Awesome_AI_Agents-0969da)](https://nipunaranasinghe.github.io/awesome-ai-agents/#emerging?q=AgentRedactor)

A local privacy proxy for AI coding agents, with a desktop app on Windows,
macOS, and Linux. It sits between your agents and their LLM endpoints, redacting
PII (names, emails, phone numbers, secrets, and more) from outbound requests
before they leave your machine — and un-redacting the responses coming back.

- Local HTTP proxy with an on-device ONNX NER model — no cloud calls for detection
- Custom keyword and regex redaction rules on top of model-based PII detection
- Works with any agent that can point at a local proxy — Claude Code, Codex, OpenClaw, OpenCode, Hermes (guides below)
- Localized UI in 53 languages
- Per-user install — no admin or root required; on headless Linux the installer sets up a systemd user service
- Auto-updates via the Microsoft Store, Mac App Store, or the built-in Velopack updater

**Website:** <https://agentredactor.negativestarinnovators.com/>

## Install

### Windows

**Microsoft Store** (x64 and ARM64; updates via the Store):
<https://apps.microsoft.com/detail/9pn44k2tm2g3>

**Self-release** (x64 and ARM64; updates itself via Velopack). Run in PowerShell:

```powershell
iex "& { $(irm https://api.agentredactor.negativestarinnovators.com/install.ps1) }"
```

The installer picks the native build for your architecture (falling back to
the x64 build on ARM64 if no native package is published yet) and installs
per-user under `%LOCALAPPDATA%\AgentRedactor`. Self-release builds are
unsigned for now — Windows SmartScreen may warn on first run.

### macOS

**Mac App Store** (macOS 14+ on Apple silicon; sandboxed; updates via the Store):
submitted and awaiting Apple approval.

**Self-release** (macOS 14+ on Apple silicon; updates itself via Velopack):
[download the DMG](https://api.agentredactor.negativestarinnovators.com/updates/osx-arm64/AgentRedactor-osx-arm64.dmg),
open it, and drag Agent Redactor to Applications.

The self-release downloads the AI model on first run and installs the
`agentredactor` CLI under `~/.agentredactor/bin` for new terminal sessions. The
App Store build includes the model, but its sandbox does not permit installing
the CLI on your PATH.

### Linux

(x64 and ARM64; per-user AppImage install). Run in a terminal:

```bash
curl -fsSL https://api.agentredactor.negativestarinnovators.com/install.sh | bash
```

The installer detects your architecture and:

- places the AppImage in `~/Applications` and symlinks the `agentredactor` CLI into `~/.local/bin`
- with a display, starts the GUI; on a headless machine it instead installs a
  systemd user service (starts at boot, survives logout), downloads the AI
  model, and confirms with `agentredactor status`
- works under WSL as well (GUI via WSLg, headless otherwise)

Remove with `agentredactor uninstall`.

**Updates.** Linux GUI installs self-update in-app, like Windows: the app
checks at startup and offers "Restart now / later" once an update is
downloaded (Settings also has a "Check for updates" button). Headless installs
have no GUI prompt — `agentredactor status` reports when a newer release
exists, then run `agentredactor update` and
`systemctl --user restart agentredactor` to apply.

## Documentation

Step-by-step integration guides for the supported AI coding agents are on the
website:

- [Claude Code](https://agentredactor.negativestarinnovators.com/claude-code.html)
- [Codex](https://agentredactor.negativestarinnovators.com/codex.html)
- [OpenClaw](https://agentredactor.negativestarinnovators.com/openclaw.html)
- [OpenCode](https://agentredactor.negativestarinnovators.com/opencode.html)
- [Hermes](https://agentredactor.negativestarinnovators.com/hermes.html)

The engine binary also doubles as a scriptable CLI (`agentredactor status`,
`keywords add`, `profiles add`, …) for terminals, scripts, and headless
machines — see [docs/cli.md](docs/cli.md).

## Repository layout

| Path | Contents |
|---|---|
| `windows/` | The Windows app (WinUI 3, C++/WinRT), build scripts, models, resources, MSIX packaging |
| `macos/` | The macOS app (SwiftUI plus engine/CLI build), Velopack DMG and sandboxed App Store packaging |
| `linux/` | The Linux app (Qt 6 GUI plus engine/CLI build), AppImage packaging, systemd user unit |
| `core/` | OS-agnostic C++ core (HTTP proxy, ONNX NER, regex/redaction engines, CLI) shared by all three platform frontends |
| `cloudflare/` | The Cloudflare worker + R2 behind the self-release channel (`/install.ps1`, `/install.sh`, `/updates`, `/models`) |
| `website/` | The website with the agent integration guides, translated into every supported language |
| `docs/` | Additional documentation — currently the [CLI reference](docs/cli.md) |
| `tests/` | pytest suites: cross-platform `cli/` and `migration/`, macOS release/package tests, Linux GUI tests (AT-SPI), Windows GUI end-to-end tests (FlaUI + mock LLM), self-release install/upgrade E2E |
| `third_party_tests/` | Integration tests driving real third-party agent CLIs through the proxy |
| `scripts/` | Build/release helpers and scripts that configure third-party clients for the integration tests |
| `.github/workflows/` | CI and release workflows for Windows, macOS, Linux, and the Cloudflare worker |

## Building

### Windows

Prerequisites:

- Windows 10/11, x64 or ARM64
- Visual Studio 2022 (or Build Tools) with the *Desktop development with C++* workload
- Windows 10/11 SDK (10.0.19041.0 or newer)
- [vcpkg](https://github.com/microsoft/vcpkg) cloned **as a sibling folder** of this
  repository (the project references `..\..\vcpkg`), with the dependencies installed:
  ```powershell
  git clone https://github.com/microsoft/vcpkg ..\vcpkg
  ..\vcpkg\bootstrap-vcpkg.bat
  ..\vcpkg\vcpkg install onnxruntime:x64-windows nlohmann-json:x64-windows wil:x64-windows
  ```
- Rust/Cargo via [rustup](https://rustup.rs/) for the default Hugging Face tokenizer build. The pinned toolchain is selected by `third_party/hf_tokenizer/rust-toolchain.toml`; end users do not need Rust.
- The ONNX model weights. `model_quantized.onnx_data` (~1.6 GB) is **not in the
  repo**; download it from the
  [Releases](https://github.com/Negative-Star-Innovators/AgentRedactor/releases) page and
  place it in `windows\models\onnx\`.

Quick build for local development (EXE only, no packaging):

```powershell
cd windows
.\buildquick.ps1
```

Release build producing the per-architecture MSIX package (`windows\build\AgentRedactor-x64.msix`; pass `-Platform ARM64` for the ARM64 build):

```powershell
cd windows
.\build.ps1
```

For the Store, upload **both** per-architecture MSIX files (`AgentRedactor-x64.msix`
and `AgentRedactor-arm64.msix`) to a single Partner Center submission — the Store
serves the right architecture to each device. (A combined `.msixbundle` also works
— `.\buildbundle.ps1` builds one — but the two-file submission is what we publish,
since the bundle exceeds GitHub's 2 GB release-asset limit.)

The MSIX packages are unsigned; the Microsoft Store signs them on submission. To install
locally you must sign with your own certificate first.

Self-release (Velopack) build producing the installer, feed and full package under
`windows\build\velopack\` (pass `-Platform ARM64` for the ARM64 channel):

```powershell
cd windows
.\build-selfrelease.ps1 -Version 1.1.1
```

Releases are published by pushing a `v*` tag — the Self-Release workflow builds,
tests and uploads both Windows channels to R2 (see `cloudflare/README.md`).

### macOS

Prerequisites: macOS 14+ on Apple silicon, Xcode, and Homebrew. From the
repository root, build the engine/CLI and SwiftUI app:

```bash
brew install cmake ninja nlohmann-json openssl@3 xcodegen rustup
rustup toolchain install 1.100.0 --profile minimal
rustup default 1.100.0
rustup target add aarch64-apple-darwin

# Fetch the pinned, checksum-verified ONNX Runtime dependency:
macos/fetch-deps.sh

cmake -B macos/build -G Ninja -S macos
cmake --build macos/build
macos/build-app.sh
open macos/build/AgentRedactor.app
```

The development app downloads the ~1.6 GB AI model on first run. For a signed,
notarized self-release DMG and its Velopack update artifacts, use
`macos/build-release.sh`; output is under `macos/build-release/velopack/`.
For the sandboxed Mac App Store variant and Transporter-ready PKG, use
`macos/build-store.sh`. Store builds include the model and require Apple
Distribution and Mac Installer Distribution signing credentials for a submittable
package.

See [macos/README.md](macos/README.md) for dependency details, signing,
notarization, entitlements, CLI installation, release tests, and clean-slate
testing.

### Linux

Prerequisites (Ubuntu 24.04):

```bash
sudo apt install -y build-essential cmake ninja-build pkg-config \
  libsecret-1-dev libcurl4-openssl-dev libssl-dev nlohmann-json3-dev \
  qt6-base-dev qt6-l10n-tools libgl1-mesa-dev patchelf

# onnxruntime is not packaged in apt; use the official prebuilt library from
# the pinned NuGet package (developed/tested against 1.29.0; on ARM64 use the
# linux-arm64 runtime). Microsoft disabled the onnxruntime GitHub Releases in
# Nov 2026, so NuGet is the distribution channel:
mkdir -p ~/onnxruntime
curl -fsSL -o ort.nupkg https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/1.29.0/microsoft.ml.onnxruntime.1.29.0.nupkg
unzip -q ort.nupkg -d ort_pkg
mkdir -p ~/onnxruntime/include ~/onnxruntime/lib
cp -r ort_pkg/build/native/include/. ~/onnxruntime/include/
cp ort_pkg/runtimes/linux-x64/native/* ~/onnxruntime/lib/
# the loader resolves the SONAME (libonnxruntime.so.1), not the file name:
ln -sf libonnxruntime.so ~/onnxruntime/lib/libonnxruntime.so.1
rm -rf ort.nupkg ort_pkg

# Install the pinned Rust tokenizer toolchain (build-time only):
rustup toolchain install 1.100.0 --profile minimal
rustup default 1.100.0
rustup target add x86_64-unknown-linux-gnu  # use aarch64-unknown-linux-gnu on ARM64
```

The engine also needs the NER model files: `config.json`, `tokenizer.json`,
`viterbi_calibration.json` and `onnx/model_quantized.onnx` live in
`windows/models/`; the ~1.6 GB `onnx/model_quantized.onnx_data` weights are
downloaded automatically on first run.

Build the GUI and engine/CLI:

```bash
cd linux
cmake -B build -G Ninja \
  -DONNXRUNTIME_INCLUDE_DIR=~/onnxruntime/include \
  -DONNXRUNTIME_LIB=~/onnxruntime/lib/libonnxruntime.so
cmake --build build
```

Release packaging (Velopack AppImage, produced under
`linux/build-release/velopack/`) is `linux/build-release.sh` — it needs the
.NET SDK and the pinned `vpk` tool. See `linux/README.md` for packaging,
publishing and running the AppImage. Linux releases publish the same way as
Windows: push a `v*` tag and the Build Linux workflow builds, tests and
uploads both channels to R2.

## Tests

The suites live in `tests/` (see `tests/README.md`) and `third_party_tests/`
(see `third_party_tests/README.md`). The cross-platform suites (`cli/`,
`migration/`) and the Linux suite (`linux/`) run in CI on every PR; the
`linux/` AT-SPI GUI tests need a display (CI runs them under Xvfb + D-Bus —
see `linux/README.md`):

```bash
cd tests
python -m pytest cli -q
python -m pytest migration -q
python -m pytest linux -q
```

The Windows GUI end-to-end tests in `tests/gui/` drive the real application UI
(FlaUI) and therefore require an interactive Windows desktop session — in CI
they run on GitHub-hosted runners (`windows-latest` and `windows-11-arm`,
which provide one) via the workflow-dispatch **Tests** workflow, or locally on
any Windows desktop. The dispatched Tests workflow also runs the CLI suite on
Windows. Third-party integration tests additionally need an
OpenRouter API key (copy `third_party_tests\.env.example` to `.env`).

## License

MIT — see [LICENSE](LICENSE). Desktop release packages include
`THIRD_PARTY_NOTICES.txt`; its sources and release generator live under
`third_party/notices/` and `scripts/package_third_party_notices.py`.
