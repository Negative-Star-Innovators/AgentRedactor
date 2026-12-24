# Agent Redactor — Linux Agent Notes

## Before opening or updating a Linux pull request

Run the local build **and** Linux test suite before pushing.

The default Hugging Face tokenizer is linked statically through
`third_party/hf_tokenizer`. Install Rust/Cargo with rustup before building
(toolchain 1.100.0 and the host target). This is a build-time-only dependency.
Set `AGENTREDACTOR_HF_TOKENIZER=OFF` only for the old custom-tokenizer fallback.

1. Build:

```bash
cmake -S linux -B linux/build -G Ninja \
  -DONNXRUNTIME_INCLUDE_DIR="${ONNXRUNTIME_INCLUDE_DIR:-$HOME/onnxruntime/include}" \
  -DONNXRUNTIME_LIB="${ONNXRUNTIME_LIB:-$HOME/onnxruntime/lib/libonnxruntime.so}"
cmake --build linux/build
```

2. Test:

```bash
cd tests
python3 -m pytest linux -q
```

The AT-SPI GUI tests require a display and AT-SPI bindings; they skip cleanly
without them. CI builds on Ubuntu 24.04 with Qt 6.4. Guard newer Qt APIs with
version checks and a 6.4-compatible fallback.

If a change affects runtime libraries, Qt plugins, model companions, or output
artifacts, also run `linux/build-release.sh` and verify the AppImage. Release
packaging now records bundled library origins and generates
`THIRD_PARTY_NOTICES.txt` with the exact ONNX Runtime NuGet notices, Qt/Linux
licenses, Debian/Ubuntu package copyright files, Velopack, and Rust notices.
The ONNX Runtime directory must contain `LICENSE` and
`ThirdPartyNotices.txt` from the pinned NuGet package.

## Key files and concepts

- `linux/gui/` — Qt6 GUI (`agentredactor-gui`). Main page holds per-profile cards plus the per-profile Prompt card at the bottom (its `promptEnabledCheck` enable checkbox saves `prompt_enabled` immediately on click; text edits use Save prompt); sidebar `settingsButton` opens a global Settings page in `rightStack_` (`QStackedWidget`; `centralStack_` stays dedicated to lock overlay) and hides the profile sidebar (`sidebarPanel_`, splitter sizes restored on `onCloseSettings`) for full-window Settings like Windows. Top bar holds `settingsBackButton` + `settingsPageTitle` (no duplicate title card); cards in Windows order: `languageCard` (combo only, title Language), `startOnBootCard` (toggle-only card), `passwordCard`, `logsCard`, `updatesCard` (version + `settingsCheckUpdatesButton` only when `AppUpdateManager::IsSelfRelease()` in Velopack `build-release.sh` builds; non-selfrelease dev builds show version only — never store-managed/Microsoft Store text on Linux). Settings widgets are built inside `MainWindow` methods so Qt `tr()` context stays `MainWindow` and existing `.ts` translations apply.; `support_report_dialog.*` implements the opt-in report-a-problem flow (build-info preview uses `tr()` template matched to `SupportReport_BuildFormat.Text` `.resw` value so labels reuse `.resw` translations and pass OS name as a `%3` value) and uses `GET /support/diagnostics` plus direct Qt Network submission to the Cloudflare Worker.
- `linux/engine/` — dual-mode engine/CLI binary (`agentredactor`)
- `core/` — proxy, redaction, settings, and model-download code
- `linux/build-release.sh` — release build producing the Velopack AppImage
- Desktop integration writes to `$XDG_DATA_HOME/applications`,
  `$XDG_DATA_HOME/icons`, and `$XDG_CONFIG_HOME/autostart`.
- Per-user runtime state lives in the config dir next to `settings.json` so
  uninstall and clean-slate flows remove it automatically.
- AppImage entrypoint dispatch: the packed `agentredactor-gui` is a generated
  bash wrapper. Known CLI subcommands always dispatch to the engine; without a
  display everything dispatches to it. Keep the wrapper list in sync with
  `core/src/cli.cpp`.
- Headless installs enable a systemd user service and lingering so the engine
  starts at boot; `AGENTREDACTOR_NO_SERVICE=1` opts out. The uninstaller
  removes the unit and CLI symlink.
- WSL/xcb: the AppImage bundles required libxcb extension libraries and
  `libxkbcommon-x11`; core X libraries remain host-side. The entrypoint checks
  the xcb plugin and falls back to headless mode when host dependencies are
  unresolvable.

## General rules

- Keep Linux-specific code in `linux/`; share logic through `core/` when it is
  not platform-specific.
- Match existing style and update this file when build/test commands or the
  project layout change.

## Release candidates

`build-linux.yml` builds and tests final-version x64/ARM64 candidates on
`main`. Tags and manual publication promote the existing successful candidate
rather than rebuilding. Both architectures must pass in that candidate run.
Platform-selective CI uses `scripts/ci_platform_changes.py`; shared code,
models, translations, common tests, version files, and workflow changes build
all platforms.

## Cross-platform testing

For shared-core changes, follow [docs/testing-cross-platform.md](../docs/testing-cross-platform.md):
build checklist, CLI suite invocation, and the chunking/window regression test
(`tests/cli/test_pii_chunking.py`, corpus in `tests/cli/fixtures/`).
