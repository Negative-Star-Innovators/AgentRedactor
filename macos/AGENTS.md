# Agent Redactor — macOS Agent Notes

This folder builds the engine/CLI (`macos/engine/`, CMake — see
[README.md](README.md)) and the SwiftUI GUI (`macos/gui/`).

## Layout

- `engine/` — dual-mode engine/CLI binary (`agentredactor`) built via CMake;
  output lands in `macos/build/engine/agentredactor`. `AcquireSingleInstanceLock`
  opens `engine.lock` with `O_CLOEXEC` and retries `flock(LOCK_EX|LOCK_NB)` every
  25 ms up to a ~2 s `steady_clock` deadline before exiting 0 (with stderr notice)
  on contention, absorbing
  the window where an outgoing engine closed its listener but has not finished
  process exit yet. On the GUI side, `AppState.ensureEngineRunningBlocking`
  (on `engineQueue`) waits for the old engine's real PID exit (`kill(pid, 0)`
  ESRCH, SIGTERM escalation to verified `agentredactor` executable paths only),
  keeps `engineProcess` in memory and checks `isRunning` in
  `waitForEngineReady` (accepting only once `control.json` pid matches the
  spawned child), and retries spawning up to 3 times before showing the startup
  failure alert. `AppDelegate.showEngineStartFailure` sets `terminating = true`
  before `NSApp.terminate(nil)` so Exit does not trigger a second quit-confirm
  dialog via `applicationShouldTerminate`.
- `gui/` — SwiftUI thin client over the engine's loopback control API (zero
  C++; HTTP+JSON only). Project is generated with XcodeGen from
  `gui/project.yml` (folder source `AgentRedactor` includes new `.swift` files
  recursively; re-run xcodegen via build-app.sh); sources live in `gui/AgentRedactor/`. The report-a-problem
  sheet is `UI/Support/SupportReportView.swift`, with models/submission in
  `Core/SupportReport*`; it reads only `GET /support/diagnostics` and submits
  directly with URLSession.
- `build-app.sh` — xcodegen + xcodebuild Release build, then assembles
  `macos/build/AgentRedactor.app` with the engine copied to
  `Contents/Resources/agentredactor` and ad-hoc signed (no sandbox; hardened
  runtime comes with release packaging). The engine binary is expected at
  `macos/build/agentredactor`; the CMake output is picked up automatically.

## Native tokenizer dependency

The default Hugging Face tokenizer is statically linked into the engine
through `third_party/hf_tokenizer`; see README.md for the pinned rustup setup.
Rust/Cargo is needed only to build, not on end-user machines.
`AGENTREDACTOR_HF_TOKENIZER=OFF` selects the old custom-tokenizer fallback.
Tokenizer and transitive Rust notices are included in the packaged
`THIRD_PARTY_NOTICES.txt`.

## GUI quick build

```bash
brew install xcodegen   # once
macos/build-app.sh      # needs the engine built (see README.md above)
open macos/build/AgentRedactor.app
```

## Conventions

- Persistent top-tab shell (`UI/RootView.swift`, phase 1): a `VStack` top bar (always visible, never scrolls away, inside root so lock + model-download overlays cover it) with `tab.proxy` (`Tab_Proxy`), `tab.rules` (`Tab_Rules`), `tab.ai` (`Tab_AIDetection`), `tab.test` (`Test` top-level tab between AI Detection and Activity), `tab.activity` (`Tab_Activity`) on the left and `settings.open` (`SettingsPage_Title.Text`, a top-right tab selecting `.settings`, not a sheet) plus `support.report` (opens `.sheet` `SupportReportView`) on the right. A compact left profile rail (width 190; `SidebarProfileList` + `profiles.add`/`profiles.remove`) stays visible below the top bar on every tab. `appState.selectedTab` (`MainTab` enum) is stored on `AppState` because RootView uses `.id(loc.effectiveTag)` for live language switching. Switching profiles while proxy/prompt drafts are dirty shows a Save / Discard / Cancel `confirmationDialog` (`AppState.saveAllDirtyDrafts()` / `discardAllDrafts()`, hosted on `profileRail`); all `RootView` alerts (profile removal, update prompt, update error, draft-save error) share ONE `.alert(item:)` host (`rootAlertBinding` / `RootAlert`) because stacked `.alert` modifiers on one view clobber each other on macOS. Phase 1 new strings reuse the new `Tab_*`/`Rules_*`/`Allowlist_*`/`Test_*` keys already added purely additively (0 existing entries changed) to both `Localizable.xcstrings` and `strings-manifest.json` from the new English `.resw` values (English-only values in Phase 2 until English UX is approved on builds; existing keys like `Dialog_RemoveButton`, `MatchType_Keyword`, `Common_Discard`, `Prompt_ResetToDefault` are reused so they stay translated). `HomePage` (`UI/Home/HomePage.swift`) is the Proxy tab content: `QuickStartCard` above `ProfileEditorCard` (`quickstart.toggle`, persisted via `PUT /settings/ui` `quickstart_expanded` and `EngineSettings.quickStartExpanded`), then `PromptCard`. `UI/AI` uses `DetectionCard` directly on the AI Detection tab; Activity tab shows `StatisticsCard` + `MatchesCard` (Statistics Clear uses `POST /profiles/<id>/clear-stats`). `SettingsPage` renders as tab page with no Back button (Back removed in phase 1; `settings.title` ID retained; Privacy Policy `Link` `settings.privacy-policy` near top retained for App Store rule 5.1.1(i), plus Language, Start on login, `MasterPasswordCard`, `LogsCard`, `UpdatesCard` — non-APPSTORE builds show `settings.check-updates`, APPSTORE builds show store-managed note `MacSettings_UpdatesAppStoreManaged`). Legacy `RegexPage.swift`, `KeywordsPage.swift` and the small card-wrapper page files were removed. Scoped saves: `ProfileEditorCard` calls `PUT /profiles/<id>/connection` (`AppState.saveProxyConnection` publishes refreshed profiles synchronously on return) with draft buffer `AppState.proxyDraft` + `proxyDraftDirty` so drafts survive tab/language changes; `DetectionCard` autosaves via `PUT /profiles/<id>/ai` (`AppState.saveProfileAi` optimistic local + revert on failure); `PromptCard` saves `promptEnabled` immediately via `PUT /prompt` and text via `Save prompt` sending `promptCustom` only (Reset sends `promptCustom:""`), with `AppState.promptDraftText`/`promptDraftProfileID`/`promptDraftDirty` preserving drafts across tabs and language switches.
- Rules tab (`UI/Rules/RulesView.swift`): two sub-tabs `rules.subtab.packages` / `rules.subtab.allowlist` (dry-run moved to top-level `Test` tab); top bar has sub-tab buttons left and right-aligned `Rules_ProfileScopeFormat` (`Profile: {0}`) label on the right; package action buttons sit in a 2x2 `LazyVGrid` at the bottom of the left Packages `Card` (`packages.new`, `packages.add-builtin` with short one-word labels (`Rules_NewShortBtn`, `Rules_BuiltinBadge`, `Rules_ImportShortBtn`, `Rules_ExportShortBtn`) with `.help` and `.accessibilityLabel` full labels, `packages.import`, `packages.export`), with `packages.import`/`packages.export` AppKit `NSSavePanel`/`NSOpenPanel` file IO (reads/writes file bytes in the GUI process with `startAccessingSecurityScopedResource` + `defer stop`; Store sandbox entitlement `com.apple.security.files.user-selected.read-write` added to `macos/packaging/AgentRedactor-Store.entitlements`; `GET /packages/<id>/export` returns the top-level `.arpkg.json` document and `POST /packages/import` takes `document` object; import dry-runs via `AppState.previewImportPackage` and shows conflict `confirmationDialog` for Import as new / Replace custom). Packages layout: full-width `packageDetailHeader` banner above both left package column (width 255) and right rule list; `rulesListCard` rows separated by `Divider` without per-row card strokes. Packages UI: searchable `packages.search` box, enabled list of `packages.row.<id>` buttons, collapsible persisted Disabled group (`packages.disabled-group`, `disabled_packages_expanded`, auto-expanded once on first load when disabled packages exist and while searching; each package row has an enable checkbox `packages.enable.<id>`, `Used by N | badge` subtitle, and up/down buttons `packages.row.<id>.move-up`/`.move-down`), detail card (title `packages.detail.title` (do not put `.accessibilityIdentifier` on a `Card` container on macOS — it overwrites descendant identifiers), top-line right-aligned buttons `packages.rename` custom-only/`packages.duplicate`/`packages.delete` allowed on custom and official — no header enable toggle or move buttons since package rows carry those; official packages are read-only in engine, so official rule rows render selectable value `Text` and read-only name without edit/delete/case controls, and `packages.new` add-rule section is hidden on official packages). Bottom Packages-card grid button `packages.add-builtin` opens local `BuiltinPackagesSheet` (no network) over `AppState.loadBuiltinCatalog()` (`GET /builtin-packages/catalog`) and `installBuiltinPackages` (`POST /builtin-packages/install`) with filter radios `builtin.filter`, search `builtin.search`, per-package checkbox `builtin.item.<id>`, rule preview toggle `builtin.expand.<id>`, `builtin.enable-on-profile` checkbox (default package `defaultEnabled`), and `builtin.add-selected`. Rule rows keyed by rule ID (`rules.row.<id>.enabled/.value/.name/.delete/.case/.whole-word` for keywords or `.ignore-case` for regex toggling the `(?i)` prefix on custom packages; rule rows are keyed by package+rule ID (never array index, `.id("<pkg>/<rule>")`), value/name text autosaves via `.task(id:)` debounce ONLY for user-originated edits (`valueDirty`/`nameDirty` flags set by TextField binding setters, cleared on save/server sync so refreshes/package switches never write) and reverts on server validation error; `AppState.updatePackageRule` sends `profileId` and updates local `value`+`name`). Collapsible add-rule bar (`rules.new.toggle`, custom only) sits above the rule list; its expanded form uses `rules.new.type.keyword`/`rules.new.type.regex` buttons and `rules.new.value`/`name`/`case-sensitive`/`whole-word`/`ignore-case`/`rules.add` IDs. Rule rows use 2-row layout (name + options on row 1, full-width monospace value on row 2) keeping all `rules.row.<id>.*` IDs. Allowlist UI has master checkbox `allowlist.enabled` below the intro card, add form IDs `allowlist.new.*` + `allowlist.add` (keyword defaults case-sensitive false, whole-word true; separate regex ignore-case flag `allowIgnoreCase`), broad-entry confirmation alert (`confirmBroad:true`), and Windows-style per-entry cards `allowlist.row.<id>.enabled/.name/.value/.delete` plus case/whole-word or ignore-case controls (no `(unnamed)` placeholder when empty). Dry-run Test rules is a top-level `Test` tab rendered by `UI/Test/TestView.swift` (`MainTab.test`, `tab.test`): 3-mode selector `test.mode.rules`/`test.mode.model`/`test.mode.all` (`mode` state 0 Rules only / 1 Model only / 2 Rules + Model, default 0) over one shared input/output (`AppState.testRedaction(text:includeRules:includeAI:)` sends `includeRules`/`includeAiModel` to `/test-redaction` via background `engineQueue`); inside one card: mode buttons + profile scope on top, placeholder-labeled input/output boxes (`rules.test.input`/`rules.test.output`), left-aligned Run/Copy/Clear row (`rules.test.run`, `rules.test.copy` copies output to NSPasteboard, `rules.test.clear` wipes input+output+summary), and summary `rules.test.summary`. Switching mode or `selectedProfileID` clears output+summary and keeps input sample. Rule package models live in `Core/PackageModels.swift`; `EngineClient` splits `?query` paths properly, exposes `*Raw` methods returning 4xx JSON bodies for `broad_allow_entry`/conflict branching, and prefers human-readable `message` in thrown errors. Package/rule/allowlist models and scoped AppState methods are appended in `Core/AppState.swift` (same file so `private` queue helpers and `private(set)` setters are accessible).
- The GUI mirrors the Windows/Linux thin-client architecture: read
  `<configDir>/control.json`, bearer-authenticated requests to
  `127.0.0.1:<port>`; `<configDir>` is
  `~/Library/Application Support/AgentRedactor` with the shared
  `AGENTREDACTOR_CONFIG_DIR` override. Control-API shapes must match
  `core/src/engine_app.cpp` exactly.
- Localization: `gui/AgentRedactor/Localizable.xcstrings` plus
  `strings-manifest.json`; regenerate both with
  `python3 macos/tools/resw_to_xcstrings.py` for complete localization updates.
  For an explicitly English-first change such as problem reporting, append the
  English entries to both files and preserve all existing translations and
  catalog formatting rather than committing unrelated generator normalization.
  Always pass keys present in `strings-manifest.json` to `LocString`/`LocFormat`/
  `LocText`/`Card` — `LocString` returns the raw key as fallback, so `Card("Add rule")`
  or `Text("...")` English literals bypass translations. `RootView` applies
  `.environment(\.layoutDirection, loc.layoutDirection)` and `.id(loc.effectiveTag)`
  so RTL/LTR switches rebuild cleanly; regex `TextField`/`Text` values (and
  URL/port/API-key fields in `ProfileEditorCard.swift`) must stay LTR via
  `.environment(\.layoutDirection, .leftToRight)` (or ternary on `isKeyword`) so
  bidi layout does not scramble regex punctuation.
  Package and rule `i18n` labels (`PackageModels.swift` `I18nLabels`) resolve via
  `LocalizationManager.shared.effectiveTag` -> base tag -> entry with `default == true`
  -> literal `name`; custom packages do not use `i18n`. Official `.arpkg.json` files
  carry labels in `i18n` with `"default": true` on `en` and no root `name`/`description`
  (schema v5 model — see `windows/AGENTS.md`); `scripts/i18n_merge_translations.py`
  surgically updates only touched keys in `strings-manifest.json` and `Localizable.xcstrings`.
  Mac-only strings use the `Mac*` prefix and live in `macos/strings/`.
  The 53-language list in `Localization/Languages.swift` stays in sync with
  `SUPPORTED_LANGUAGES` in `core/include/constants.h`. All 25 `SupportReport_*`
  keys and `Error_SaveProfileFailed` carry all 53 languages in the manifest and
  xcstrings; keep non-en `SupportReport_*` values in sync with
  `windows/Strings/<tag>/Resources.resw` when they change. macOS's
  `SupportBuildMetadata.displayText` uses `LocFormat("SupportReport_BuildFormat.Text", ...)`
  with `"macOS"` as the `{2}` OS-name argument so its labels translate from the
  same template as Windows, and `SupportReportView`'s build GroupBox renders
  `Text(build.displayText)` directly (never hardcoded label `Text` rows);
  Linux's report build summary likewise uses a `tr()`
  `%1`-`%7` source matched to that `.resw` value via `sync_ts.py`.
- Master password: the GUI gates the engine's typed-password flow with
  LocalAuthentication and stores the secret in a device-only Keychain item.
  Touch ID never replaces the engine-side secret. Keychain failures are
  surfaced; there is no file-based fallback. The GUI locks when hidden to the
  tray, after 30 seconds inactive, and after 10 minutes without activity.
- Update check: `UI/Settings/UpdateProvider.swift` fetches the Velopack feed
  for development builds. `VelopackUpdateProvider.swift`, compiled only with
  `SELFRELEASE`, performs check → download → apply-on-exit through the bundled
  `velopack_libc_osx.dylib`. Store builds compile the entire update flow out.
- Three build flavors: `build-app.sh` (development), `--selfrelease`
  (Velopack updater and existing fresh-install startup default), and
  `--appstore` (`APPSTORE` Swift + `AR_APPSTORE` engine conditions). Store
  defaults Open at Login to Off, asks once on first launch, and registers only
  from explicit prompt/Settings/tray actions. Both macOS flavors honor a
  System Settings disable rather than re-registering. Never mix flavors.
- Release packages include `THIRD_PARTY_NOTICES.txt`, generated by
  `scripts/package_third_party_notices.py` from the common/platform sources,
  exact ONNX Runtime NuGet notices, and tokenizer/Rust notices.

## Release signing and distribution

- Never commit private keys, keychain exports, API credentials, or real team
  details. Local signing uses the login Keychain and a saved notarytool
  profile. GitHub signing secrets live only in protected environments.
- `release-macos.yml` is the reusable unsigned PR/signed-candidate build.
  Platform-selective CI uses `scripts/ci_platform_changes.py`; shared code,
  models, translations, common tests, version files, and workflow changes
  build every platform. Protected environments gate signing and publication.
- `release-macos-store.yml` builds an unsigned sandboxed Store app and PKG on
  PRs. Its protected `macos-appstore` environment gates Apple Distribution
  signing and signed Store tests. Store artifacts are retained for manual
  submission; there is no automatic upload or required TestFlight step.
- **Self-distribution:** `build-release.sh` uses a Developer ID Application
  identity (`SIGN_APP_IDENTITY`), `packaging/AgentRedactor.entitlements`
  through `SIGN_ENTITLEMENTS`, and a saved notarytool profile:

  ```bash
  SIGN_APP_IDENTITY="Developer ID Application: ..." \
  SIGN_ENTITLEMENTS="$PWD/macos/packaging/AgentRedactor.entitlements" \
  NOTARY_PROFILE="..." ./macos/build-release.sh
  ```

  The script signs nested code innermost-first, creates the DMG, and uses
  Velopack only for update artifacts. Never use `--no-sign` for user artifacts.
  Output lands in `build-release/velopack/`; do not publish it during tests.
- **Mac App Store:** `build-store.sh` uses an Apple Distribution identity and
  `STORE_PROVISIONING_PROFILE`, embedding the matching Store profile before
  sealing the app. The GUI and inherited-sandbox engine use only the required
  sandbox/network entitlements. The Store app does not install the CLI on PATH
  and has no updater. `SIGN_INSTALLER_IDENTITY` signs the Transporter PKG.
  Unsigned local builds retain the Store entitlements for layout validation.
- Before publishing, verify signatures, notarization, and Gatekeeper
  assessment. Signed authentication coverage is in
  `tests/macos/test_signed_auth.py`; unsigned SwiftUI Accessibility GUI tests
  live in `tests/gui/macos/`. A successful local build alone does not prove
  release validation passed.

## Cross-platform testing

For shared-core changes, follow [docs/testing-cross-platform.md](../docs/testing-cross-platform.md):
build checklist, CLI suite invocation, and the chunking/window regression test
(`tests/cli/test_pii_chunking.py`, corpus in `tests/cli/fixtures/`).
The login-item state-machine tests are in
`tests/macos/test_login_item_reconciliation.py`; Store package tests also
assert that update-feed symbols are absent and notices are present.
