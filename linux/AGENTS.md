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

# Suites with top-level conftest.py must run in separate pytest processes:
cd .. && python -m pytest tests/cli -q -n auto && python -m pytest tests/migration -q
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

- `linux/gui/` — Qt6 GUI (`agentredactor-gui`). Persistent top tabs (`Proxy`, `Rules`, `AI Detection`, `Test`, `Activity` on the left; `Settings` and `Report a problem` on the right in `topTabBar`) above a fixed 195 px profile rail (`sidebarPanel_`, `profileList_`, Add/Remove) and `mainTabsStack_` (`QStackedWidget`; indices 0 Proxy, 1 Rules, 2 AI Detection, 3 Test, 4 Activity, 5 Settings; `centralStack_` stays dedicated to lock overlay). Proxy tab has collapsible QuickStart (`quickStartToggleBtn_` + `quickStartTitleLabel_`) above API Proxy and Prompt cards (all cards expand full width inside `makePageHost` + `makeShellScrollPage`). Rules tab has `Packages`/`Allowlist` sub-tabs: `Packages` has the full-width detail banner (`Rename`/`Duplicate as custom`/`Delete package` top-right, meta, editable custom/read-only builtin `packageDescriptionBox`), a 280 px left card (`packageSearchBox_`, `Enabled (N)` header + package rows (`QFrame[pkgRowCard]`) with enable checkbox, wrapping name/subtitle labels, full-height equal-split per-row ▲▼ buttons, collapsible `disabledPackagesGroupBtn_` inside the scroll area, and 2x2 `New`/`Built-in`/`Import`/`Export` footer), and an unboxed right rule column (`rulesCountTitleLabel_`, `addRuleToggleBtn_` collapsible `addRuleCard` hidden by default and hidden on official packages, flat rule rows in `packageRulesCard` with bottom borders only and auto-expanding multiline `RuleValueEdit` (`QPlainTextEdit`) value fields showing full regexes). `Start on Boot` on Settings uses `AgentToggleSwitch` (`startOnBootCheck_`, On/Off caption synced on load) inside card `startOnBootCard`, matching the AI Detection switch. Test tab is a single expanding card (`testRulesCard`, title empty + accessibleName `Test rules`) with mode buttons inside top-left, scope label, monospace input, left-aligned `Run test`/`Copy` (`testCopyBtn_` copies output to clipboard)/`Clear`, expanding output, and max-height summary scroll. Global Settings lives in `mainTabsStack_` index 5 with `tr()` context `MainWindow` and cards in Windows order (`languageCard`, `startOnBootCard`, `passwordCard`, `logsCard`, `updatesCard` with `settingsCheckUpdatesButton` only when `AppUpdateManager::IsSelfRelease()` — never store-managed text on Linux). `theme.cpp` resolves dark/light from xdg-desktop-portal `org.freedesktop.appearance` `color-scheme` (Qt `colorScheme()` and palette fallback) and forces matching palette + QSS (links `Qt6::DBus`); `TranslatorLoader` also loads Qt's `qtbase_<locale>.qm` / `qt_<locale>.qm` so standard dialog buttons (Yes/No/OK/Cancel) localize. Radio type selectors use custom-painted `AgentRadioButton` (`agent_radio_button.h`) for crisp dark-mode rings/dots. `QCheckBox` indicators use a PNG checkmark resource (`:/icons/checkmark.png`) plus accent `:checked` fill in `theme.cpp` — never an SVG QSS `image:` URL, because the AppImage does not bundle Qt's `libqsvg.so` plugin and SVG images silently draw nothing (checked looked identical to unchecked); `--selftest-checkbox-style` (covered in `tests/linux/test_gui_smoke.py`) renders checked vs unchecked offscreen in dark and light modes and asserts pixel/accent differences. Run `python3 linux/gui/i18n/sync_ts.py` after changing `tr()` strings to reuse Windows resw translations without machine translation; guard newer Qt APIs with version checks for Qt 6.4 CI. `support_report_dialog.*` implements the opt-in report-a-problem flow (`GET /support/diagnostics` + direct Qt Network submission to the Cloudflare Worker).
- `linux/engine/` — dual-mode engine/CLI binary (`agentredactor`)
- `core/` — proxy, redaction, settings, and model-download code
- `linux/build-release.sh` — release build producing the Velopack AppImage
- Desktop integration writes to `$XDG_DATA_HOME/applications`,
  `$XDG_DATA_HOME/icons`, and `$XDG_CONFIG_HOME/autostart`.
- Per-user runtime state lives in the config dir next to `settings.json` so
  uninstall and clean-slate flows remove it automatically.
- AppImage entrypoint dispatch: the packed `agentredactor-gui` is a generated
  bash wrapper. Known CLI subcommands (`status|languages|get|set|profiles|packages|rules|allowlist|regex|keywords|prompt|password|pii-types|...`) always dispatch to the engine; without a
  display everything dispatches to it. `regex`/`keywords` are non-mutating exit-2
  stubs in `core/src/cli.cpp` (kept in the wrapper so they print the stub hint). Keep
  the wrapper list in sync with `core/src/cli.cpp` and see `windows/AGENTS.md` for
  the schema v5 package model (official packages read-only/deletable/restorable via `installed_official_package_ids`, `i18n` label resolution via `translator_->currentTag()` -> base tag -> `default:true` entry -> root fallback, `Custom rules` label via `Rules_CustomRulesName`, `sync_ts.py` includes `main_window_rules.cpp` context `MainWindow`) and scoped control endpoints.
- RTL and in-session language switching: `TranslatorLoader::applyLanguage` sets `QApplication::layoutDirection` (`Qt::RightToLeft` for `ar`/`he`/`ur`), and Qt layouts mirror automatically. Do not leave CSS `text-align: left` static on toggle/collapsible buttons — set direction-aware `text-align` in `retranslateRulesUi()` / `updateQuickStartUi()`. Use `collapsedDisclosure(layoutDirection())` (`◀` in RTL, `▶` in LTR) for collapsed expander text, and `applyPatternBoxDirection(edit, isRegex)` (`Qt::LeftToRight` + left alignment for regexes, inherited direction for keywords) on rule/allowlist `QLineEdit`s; port and upstream URL boxes are also pinned `Qt::LeftToRight`. `changeEvent(QEvent::LanguageChange)` must reload `loadPackagesOverview(true)` (and `loadAllowlist()` when on the Allowlist sub-tab) when `!isRulesRowEditing()` — `retranslateRulesUi()` alone only updates static labels and leaves dynamic rule rows/package labels in the previous language until a tab or profile switch.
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
