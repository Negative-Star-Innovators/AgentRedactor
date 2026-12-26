# Agent Redactor — macOS Agent Notes

This folder builds the engine/CLI (`macos/engine/`, CMake — see
[README.md](README.md)) and the SwiftUI GUI (`macos/gui/`).

## Layout

- `engine/` — dual-mode engine/CLI binary (`agentredactor`) built via CMake;
  output lands in `macos/build/engine/agentredactor`.
- `gui/` — SwiftUI thin client over the engine's loopback control API (zero
  C++; HTTP+JSON only). Project is generated with XcodeGen from
  `gui/project.yml`; sources live in `gui/AgentRedactor/`. The report-a-problem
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

- Settings & prompt layout: global Settings is a detail-pane view in
  `RootView` (sidebar `settings.open` button above Report a problem;
  `settings.back` button or selecting a profile returns to HomePage).
  While Settings is open `RootView` sets `splitViewVisibility` to `.detailOnly`
  (and holds it closed) so the profile sidebar is hidden like Windows.
  Top bar has `settings.back` + bold `settings.title` (`SettingsPage_Title.Text`).
  Content holds a near-top Privacy Policy `Link` (`settings.privacy-policy`;
  required above fold for App Store rule 5.1.1(i) easy access), language,
  start on login (reusing `TrayMenu_*` keys), `MasterPasswordCard`,
  `LogsCard`, and `UpdatesCard` — always present: non-APPSTORE builds show the
  `settings.check-updates` button, APPSTORE builds show no button and a
  store-managed note (`MacSettings_UpdatesAppStoreManaged` translated in all 53
  `macos/strings/<tag>/` overlays + manifest/xcstrings; Windows MSIX uses
  `SettingsPage_Updates_StoreManaged`). `HomePage` is per-profile
  cards plus `PromptCard` (`UI/Home/PromptCard.swift`) at the bottom.
  `ApiKeyProfileModel` round-trips `prompt_enabled`, `prompt_custom`, and
  server-computed `effective_prompt` on every profile PUT. On all GUI
  platforms the prompt enable checkbox saves `prompt_enabled` immediately on
  click; only prompt text edits use Save prompt.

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
- `tests-macos-fast.yml` runs only the CLI, migration, and SwiftUI Accessibility
  GUI suites on a dev build with no packaging, signing, or `environment` gate.
  It is an ungated parallel signal and does not replace the release E2Es.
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
