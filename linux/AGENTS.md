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

- `linux/gui/` — Qt6 GUI (`agentredactor-gui`), a thin client over the loopback control API that never computes rules locally and uses scoped endpoints instead of full-profile PUT for narrow edits. Persistent top-bar shell (built in `MainWindow::buildUi` inside `centralStack_` page 0 so the lock overlay at index 1 covers the top bar, profile rail and content): left top tabs `Proxy` (`topTabProxy`), `Rules` (`topTabRules`), `AI Detection` (`topTabAIDetection`), `Test` (`topTabTest`, main stack page 3), `Activity` (`topTabActivity`, main stack page 4); right top tabs `Settings` (`settingsButton`, selects main stack page 5) and `Report a problem` (`reportProblemButton`, opens `SupportReportDialog`). `packageDetailsCard` header banner sits above both `packageListCard` and `packageRulesCard` (Packages sub-tab `pkgOuter` top row). A compact profile rail (`sidebarPanel_`, max width 205px, `profileList` with accessible name `Profiles`, Add/Remove buttons) stays visible below the top bar on all tabs. `mainTabsStack_` pages: 0 Proxy = scroll with collapsible QuickStart (`quickStartToggleBtn` + `quickStartBody_`, choice persisted via `PUT /settings/ui` `quickstart_expanded`) above Proxy card (`profileCard`), then Prompt card (`promptCard`); 1 Rules = `MainWindow::buildRulesPage()` (implemented in `main_window_rules.cpp` so `tr()` context stays `MainWindow`; also added to `linux/gui/CMakeLists.txt`); 2 AI Detection = `detectionCard`; 3 Test = `buildTestPage()` page (implemented in `main_window_rules.cpp`: mode buttons `testModeRulesBtn`/`testModeModelBtn`/`testModeAllBtn` (`testMode_` 0 Rules only / 1 Model only / 2 Rules + Model) sending `includeRules`/`includeAiModel` to `/test-redaction`, scope label `testScopeLabel`, `testInputEdit_`/`testRunBtn_`/`testClearBtn_`/`testOutputEdit_`/`testSummaryLabel_` with same accessible names; mode switch clears output+summary keeping input, `Clear` button wipes all three); 4 Activity = `statsCard` + `matchesCard`; 5 Settings = `settingsPage_` (Language, Start on Boot, Password, Logs, Updates; `settingsBackButton` kept hidden, top bar has no visible Back). Scoped saves: Proxy Save/Discard uses `PUT /profiles/<id>/connection` (`dirty_` tracks only the 4 proxy text fields); AI toggle/threshold (editingFinished)/PII checkboxes autosave via `PUT /profiles/<id>/ai`; prompt enable saves `promptEnabled` immediately via `PUT /profiles/<id>/prompt`, Save prompt sends `promptCustom` only (explicit Save, draft preserved across tab/language changes via `promptDirty_`/`promptLoadedId_` guards), Reset sends `promptCustom:""`; clear statistics uses `POST /profiles/<id>/clear-stats`. Top-tab container has fixed non-localized accessible name `topTabBar` and Rules sub-tab bar has `rulesSubTabBar` so AT-SPI tests can switch tabs independent of language. Rules tab: Packages/Allowlist sub-tabs (`rulesPackagesSubTab`/`rulesAllowlistSubTab`); package `QListWidget` (`packageList`) filtered by `packageSearchBox_` plus a persisted collapsible Disabled group button (`PUT /settings/ui` `disabled_packages_expanded`), detail card with per-profile package enable `pkgEnableCheck_` (`Enable package`), Rename (custom only)/Duplicate as custom/Delete (custom and official; official deletion removes it from `installed_official_package_ids` and does NOT auto-resurrect), Move up/down, Packages-card bottom 2x2 action grid (`pkgActionGrid` in `main_window_rules.cpp` below `disabledGroupBtn_`: `newPackageBtn_`, `addBuiltinBtn_` with short one-word labels `New`/`Built-in`/`Import`/`Export` with full tooltips and accessible names, `objectName` still `addBuiltinPackagesBtn`, `importPackageBtn_`, `exportPackageBtn_`) — `subBar` holds only sub-tab buttons and right-aligned `rulesScopeLabel_` (`Profile: %1`); `addBuiltinBtn_` opens a local non-network QDialog over `/builtin-packages/catalog` + `POST /builtin-packages/install` (Available to add / All radios, search, checkboxes with rule preview, Enable-for-current-profile checkbox defaulting to package `default_enabled`), flat divider-separated rule rows (`WA_StyledBackground` bottom hairline, no card box; name + options on row 1, full-width monospace value on row 2) inline autosaving on custom packages only (`Enable keyword`/`Enable pattern`, `Keyword text`/`Regex pattern`, `Yes`/`No` keyword case button, `Whole word` or `Ignore case`, `Rule name`, `Delete`; value edits autosave on editingFinished AND an 800 ms debounce without row rebuild so AT-SPI `setText` and cursor focus both survive) — on official packages rows are read-only (read-only `QLineEdit`s, option/delete controls omitted, `isRulesRowEditing` ignores them) with only the per-profile enable checkbox, collapsible Add rule toggle bar (`addRuleToggleBtn`, accessible name `Add rule`, hidden on official packages) above rule rows with collapsible `Add rule` group box content (`addCard_` / `addRuleCard`: Keyword/Regex radios, `New rule value`, `Rule name (optional)`, dynamic `New keyword case sensitive`/`New rule ignore case` accessible name, `Whole word`, `Add`), Allowlist UI (`allowlistMasterCheck`, keyword default case-sensitive false & whole-word true, broad-entry confirmation QMessageBox, per-entry toggles/edit/delete), and dry-run lives on the top-level Test tab (`POST /profiles/<id>/test-redaction` with `includeRules`/`includeAiModel`, never calls upstream/network LLM). Package import/export uses `QFileDialog` `.arpkg.json` reading/writing file bytes in the GUI process and `POST /packages/import` / `GET /packages/<id>/export` (import dry-runs first and offers Import as new / Replace custom on conflict). Phase 1 new UI strings use `tr("...")` in English (untranslated in existing `.ts` files until Phase 2 sync from Windows `.resw`); existing translated strings are reused via their existing English `tr()` source text. Settings widgets and Rules widgets are built inside `MainWindow` methods so `tr()` context stays `MainWindow` and existing `.ts` translations apply. `support_report_dialog.*` implements the opt-in report-a-problem flow (`GET /support/diagnostics` + direct Qt Network submission to the Cloudflare Worker; build-info preview uses `tr()` template matched to `SupportReport_BuildFormat.Text` `.resw` value so labels reuse `.resw` translations and pass OS name as a `%3` value).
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
