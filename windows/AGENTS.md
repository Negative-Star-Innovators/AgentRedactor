# Agent Redactor — Agent Notes

This file is a quick reference for working on the Agent Redactor WinUI 3 C++ project.

## Project Layout

Two executables are built from this folder (both land in `build\<Platform>\Release`):

- `AgentRedactorUI.exe` — the WinUI 3 GUI (`AgentRedactor.vcxproj`). A thin frontend:
  it owns the tray, windows, and an `EngineClient` that talks to the engine.
  (Named `...UI` on purpose: the engine's `agentredactor.exe` differs only by
  case from the old name, and Windows filesystems are case-insensitive — the
  two outputs cannot share a directory otherwise.)
- `agentredactor.exe` — the engine (`AgentRedactorEngine.vcxproj`, console subsystem,
  dual-mode). Owns settings, PII detection, the proxy data plane, and a localhost
  control API (127.0.0.1 only, bearer token in `<configDir>/control.json`).
  Run the engine bare (`agentredactor.exe` with no args) or with `--console`
  for a foreground debug run; there is NO `engine run` / `engine stop` CLI
  command — engine lifecycle belongs to the GUI (spawn on startup, stop/lock
  on quit; the engine also launches directly without a console when the GUI
  CreateProcesses it).
  The same binary is also the CLI: `agentredactor <subcommand>` (status,
  get/set, profiles, regex, keywords, prompt, password) talks to
  the running engine over the control API — see "CLI" below.

Key sources:

- `engine/` — engine host: `main.cpp` (entry, mutex, console handling, CLI
  console/pipe plumbing), `EngineApp.*` (owns SettingsManager/PIIDetector/
  ProxyEngine/proxy HttpServers + the whole data plane moved out of the old
  AppState, plus the control-API router), `control_api_client.*` (WinHTTP
  client for the CLI subcommands; the engine-side mirror of the GUI's
  EngineClient — not shared because the GUI build requires pch.h as the
  unconditional first include), `engine_loc.cpp` (English-only LocString
  shim; the engine can't link MRT localization).
- `../core/src/cli.cpp` (+ `../core/include/cli.h`) — OS-agnostic CLI command
  logic: parsing, password gating, output formatting. The OS layer supplies a
  `CliTransport` (control-API calls) and `CliConsole` (print + no-echo
  password prompt); Linux will reuse this file with its own transport.
- `../core/src/control_server.cpp` — localhost-only control API server (bind + token
  auth + control.json). `../core/src/http_server.cpp` has a `loopbackOnly` bind mode.
- `EngineClient.*` — GUI-side WinHTTP client + `SettingsFacade`/`LogsFacade`/
  `ProxyFacade` mirroring the old in-process interfaces so pages barely changed.
- `AppState.*` — now a thin GUI-side holder: EngineClient, tray, message window,
  engine lifecycle (spawn hidden via CreateProcess when /status is unreachable,
  POST /engine/stop on quit if this GUI spawned it), 1-second /status poll thread.
- `AgentRedactor.vcxproj` — Main MSBuild project (WinUI 3 / C++/WinRT).
- `../core/src/` / `../core/include/` — OS-agnostic C++ core (proxy, PII detector, settings, redaction engines, etc.), compiled directly by both vcxprojs; `core/CMakeLists.txt` is scaffolding for future platform builds.
- `src/` / `include/` — Windows-only sources (system tray, secure storage/DPAPI, update manager).
- `HomePage.xaml` / `MainWindow.xaml` — WinUI 3 UI.
- `SupportReportDialog.*` — C++-constructed report-a-problem dialog and build metadata; `SupportReportClient.*` posts the reviewed payload directly to the Cloudflare Worker (no engine dependency for submission).
- `buildquick.ps1` — Fast local build (builds BOTH vcxprojs + copies models/resources).
- `build.ps1` — Full release build (MSIX packaging; much slower). With `-SelfRelease` it builds the Velopack channel instead (no MSIX). Both channels generate and package `THIRD_PARTY_NOTICES.txt` from `scripts/package_third_party_notices.py`, using the exact ONNX Runtime NuGet notices and restored Microsoft package notices. Keep the ONNX overlay's license/notice copying intact.
- `build-selfrelease.ps1` — Self-release wrapper: reads `version.txt`, calls `build.ps1 -SelfRelease`, then runs `vpk pack`.
- `version.txt` — Single version source of truth for BOTH release channels.
  `build.ps1` passes it to both vcxprojs as `-p:AppVersion=<version.txt>` for
  EVERY channel, so it is stamped into the exes as `AR_VERSION_STRING` /
  `APP_VERSION` for C++ (reported by `agentredactor status` as
  `engineVersion`), as `AR_VERSION_TEXT` / `AR_VERSION_QUAD` for the
  VERSIONINFO resource, and as the MSIX `Identity Version` at pack time
  (3-part `x.y.z` → 4-part `x.y.z.0`; the hardcoded version in
  `Package.appxmanifest` is only a fallback when version.txt is absent). A
  bare msbuild invocation falls back to 1.0.0. build.ps1 also verifies the
  produced exes are newer than every source file (stale-incremental-build
  guard) and warns when the MSIX version equals the version already
  installed (sideloading the same version is rejected by Add-AppxPackage, so
  the running app would silently stay on the old build — bump version.txt).

## CLI

The user-facing CLI reference lives in `../docs/cli.md` — update it when
`../core/src/cli.cpp` changes. The notes below are maintainer detail (password
model, transport quirks, test hooks) that intentionally stays out of the user
docs.

`agentredactor.exe` doubles as the CLI; every subcommand talks to the running
engine over the control API (so CLI and GUI always agree). Output goes to the
inherited console, or UTF-8 to stdout when piped (script/AI-agent friendly);
exit codes are 0 success, 1 runtime error, 2 usage.

```
agentredactor status                          engine + profile overview (ungated)
agentredactor languages                       list supported language codes (ungated)
agentredactor get <key> [--profile P]         read a setting
agentredactor set <key> <value> [--profile P] change a setting
agentredactor profiles list                   table incl. request/redaction stats
agentredactor profiles add <alias> [--port N] [--upstream-url U] [--api-key K]
agentredactor profiles delete <id>
agentredactor pii-types list|enable|disable <type> [--profile P]
agentredactor regex list [--profile P]
agentredactor regex add <pattern> [--profile P]
agentredactor regex remove <n|pattern> [--profile P]
agentredactor keywords list [--profile P]
agentredactor keywords add <text> [--ignore-case] [--profile P]
agentredactor keywords remove <n|text> [--ignore-case] [--profile P]
agentredactor prompt enable|disable [--profile P | --all]
agentredactor prompt get [--profile P]
agentredactor prompt set (<text> | --file <path>) [--profile P | --all]
agentredactor prompt reset [--profile P | --all]
agentredactor password enable | disable       Windows-Hello protection
agentredactor download-model                  download the AI model weights (first run; shows progress)
```

Linux-only maintenance commands: `agentredactor update` (swap the AppImage for
the latest channel release; restart to apply) and `agentredactor uninstall`.
`agentredactor status` additionally performs an on-demand update-feed check on
Linux and prints an "update available" line when a newer release exists; on
Windows the app self-updates through the GUI's Velopack flow instead.

`engine run` / `engine stop` are **not CLI commands at all**: both are
rejected as unknown. Engine lifecycle belongs to the GUI (spawn on startup,
stop/lock on quit), and the CLI test suite stops the engine by killing the
process. (For a foreground debug engine run, launch the bare exe with
`--console`.)

Global keys: `start-on-boot`, `logging`, `show-sensitive`,
`app-language`. Password state is NOT a get/set key: read it via `status`
(`password enabled:`), change it via `password enable|disable`. PII types are
NOT get/set keys either — they are owned by the `pii-types` command. Profile
keys:
`alias`, `upstream-url`, `api-key`, `port`, `confidence-threshold`,
`use-ai-model`. The `prompt` command group manages the per-profile privacy
prompt notice (`prompt_enabled` default true, `prompt_custom` empty =
follow `ApiKeyProfile::DefaultPrompt()`); `prompt get` prints the effective
prompt, `--file -` reads UTF-8 stdin (BOM stripped), and `--all` applies to
every profile (mutually exclusive with `--profile`; only valid on
`prompt`). `PUT /profiles/<id>` preserves omitted prompt fields, skips
`RequestProxyRestart()` for prompt-only diffs, and `GET /profiles` adds a
computed `effective_prompt` field for GUIs. `ProxyEngine::ApplyPromptNotice`
injects into the system field AFTER `RedactJsonStrings` (idempotent exact
full-prompt check + per-profile in-memory old-prompt tombstone with 3-turn
TTL, system field only; prompt fields are not in `ComputeConfigHash`). `--profile P` selects by list number, id, or
alias (optional when only one profile exists). `onnx-provider` and profile
`enabled` remain engine/GUI-only for now (not exposed on the CLI); profile
`enabled` no longer appears in `status` / `profiles list` output either.

CLI input validation mirrors the GUI, so a bad value is rejected before it
reaches the engine/proxy: `port` must be 1024..65535 and not already used by
another profile; `upstream-url` must be non-empty, start with `http://` or
`https://`, and have a real host; `confidence-threshold` must be 0..1;
`app-language` must be an exact supported BCP-47 tag (from `SUPPORTED_LANGUAGES`
in `core/include/constants.h`, listed by `agentredactor languages` — a partial
tag like `zh` is rejected instead of silently selecting nothing) and `set
show-sensitive true` is rejected while logging is disabled (the engine
enforces it, mirroring the GUI checkbox); `regex add` validates the pattern
(invalid regex is rejected) as well as rejecting an empty one. Every command
takes a fixed number of positional arguments — extra words are rejected as
`unexpected argument` (usage, exit 2) instead of being silently ignored; on
Linux shells, unquoted brace expansion (`{,20}`) otherwise splits a pattern
into two arguments, so the help text tells Linux users to quote patterns. `--ignore-case` selects an
ignore-case entry on `keywords remove <text>`; without it the first
case-sensitive match is removed, falling back to an ignore-case entry when no
case-sensitive one exists (deterministic — list order never decides);
`regex remove` matches text only. Duplicates are rejected on add
everywhere (CLI and both GUIs, showing the shared `Validation_DuplicateEntry`
/ "This entry already exists." string): a keyword is a duplicate when both
text and case-sensitivity match (the same text with the other case-sensitivity
is a distinct entry), and a regex is a duplicate when the normalized pattern
matches (`{,N}` == `{0,N}`). The CLI deals only in **single PII types** (e.g.
`secret`, `private_email`) — there are no PII categories on the CLI, matching
the GUI; a category name like `CONTACT` is rejected as an unknown type.

`profiles add` prints the created profile's id on success
("created profile <id> (<alias>)") or a failure message; without `--port` it
picks the first free port from 8080 like the GUI. `profiles delete` accepts
ONLY the profile id (never an alias or list number — those could point at a
different profile later) and refuses to delete the last profile.

Password model: with no master password everything is open. With Windows
Hello enabled there is **no `unlock` command and no session-wide unlock
step**: every gated command (get/set/profiles/regex/keywords/pii-types)
demands a fresh Windows Hello consent on the spot. The consent runs
**IN-PROCESS in the client** (the CLI via the transport's `consent` hook, the
GUI via `RequestHelloUnlockAsync`): Windows attaches the dialog to the window
of the ACTIVE application, so an engine-owned prompt would always land in the
background. On Verified the client unlocks the engine via `POST /unlock` (the
documented "caller has already verified in-process" path). `status` and bare
`agentredactor` (help) stay open; `password disable` is gated the same way —
consent, then `PUT /settings/disableMasterPassword`, which the engine only
accepts on an unlocked session. The engine lock itself remains UX-level; the
only server-side enforcement is `GET /profiles/<id>/apikey` AND
`PUT /settings/disableMasterPassword` (both 403 while locked) — `GET
/profiles` always masks keys as `abc...****`.

Windows Hello unlock (Windows only; Linux/CLI core stays password-only):
- Engine: `POST /unlock/hello` (always 200 with `ok`/`canceled`/
  `retriesExhausted`/`unavailable`/`helloNotEnabled`/`error` fields) and
  `POST /unlock` (SAME unlock but WITHOUT a consent prompt — the caller has
  already verified in-process; the GUI and the CLI transport both use this
  after their in-process prompts), `POST /hello/verify` (standalone consent, no
  state change), `PUT /settings/lock`
  (locks the session — the GUI sends it on quit when the engine survives),
  `enableMasterPassword` accepts `hello: true` (with an empty `value` it
  creates a **Hello-only** session: a random AES key wrapped in DPAPI, no
  typed password at all — `SecureStorage::EnableMasterPasswordHelloOnly`);
  `helloEnabled` in `status`/`settings`. The hello
  secret is a DPAPI-wrapped AES key persisted under `master_password.hello`
  in settings.json (`secure_storage.cpp` — `EnableHello`/`DisableHello`/
  `UnlockWithHello`/`EnableMasterPasswordHelloOnly`/`Lock`/`DpapiProtect`).
- CLI: `password enable` (no password anywhere) prints "windows hello
  protection enabled" and no typed password exists. With protection on, every
  gated command prompts for a fresh Hello consent IN-PROCESS (the transport's
  `ConsentWithHello`, which is the ACTIVE application when run from a
  terminal, so the dialog comes to the foreground) and then unlocks via
  `POST /unlock`; `get api-key` therefore works like any other gated read.
  `password disable` is gated the same way: consent → `POST /unlock` →
  `PUT /settings/disableMasterPassword` (the endpoint 403s while the session
  is locked).
- GUI: ALL consent prompts are in-process (the GUI compiles
  `engine/hello_unlock.cpp` too, so the Windows Security dialog belongs to
  the GUI process, attaches to the active window, and stays in front).
  Enabling protection is DIRECT (checkbox → engine, no
  dialog, no consent); disabling keeps that in-process prompt, then unlocks
  via `POST /unlock` and disables (the engine's disable endpoint requires an
  unlocked session) — all under the padlock overlay. When
  protection is on, the window shows a **lock overlay** (opaque
  black scrim + lock icon + "Windows Hello required" + Try again button) and
  the Windows Hello prompt runs immediately on every appearance: first start,
  and close-to-tray → tray Open re-open. The engine is locked on window hide
  and after **10 minutes without input** (any keyboard/mouse/touch activity
  resets the timer), at which point the overlay + prompt re-appear. A failed
  or cancelled prompt simply stays on the padlock overlay (no retry/exit
  dialog); `AppState::Shutdown`
  locks the engine (`PUT /settings/lock`) when it is left running so the next
  open must authenticate again. The overlay lives in MainWindow (covers all
  pages); `HomePage` no longer runs any startup lock flow. The overlay is
  ALSO shown for the duration of the disable-protection consent
  (`AppState::SetSessionLockOverlay`), so the
  regex/keywords/profile content is never visible behind the Windows Security
  dialog — the window always shows the padlock while Hello is on screen. As a
  hard privacy guarantee, `ShowLockOverlay`/`HideLockOverlay` ALSO collapse
  the content `frame_` itself (Visibility Collapsed/Visible): even if the
  overlay ever failed to render, nothing of the app content is in the visual
  tree while a Hello prompt is up.
- `windows/engine/hello_unlock.cpp` drives `UserConsentVerifier`
  (`IsWindowsHelloAvailable` + blocking `RequestHelloUnlock` for the engine's
  control-API handlers + coroutine `RequestHelloUnlockAsync` for the GUI):
  the consent prompt is real system UI and waits for the user. The BLOCKING
  path keeps a watchdog (default 60 s, overridable via
  `AGENTREDACTOR_HELLO_TIMEOUT_MS`) so a script can never hang on the prompt;
  the GUI ASYNC path has **no watchdog by default** — the prompt is a lock
  screen and waits for the user, and the only early cancels are the caller's
  shared cancel flag (the window hiding or being destroyed, so no orphaned
  system dialog survives) and the same env override for test harnesses.
  **`AGENTREDACTOR_HELLO_SUPPRESS_PROMPT` (test-only, runtime env var, no
  compile-time gate)** makes every consent prompt behave exactly as if the
  user pressed cancel: no system UI is ever shown and the result can NEVER be
  Verified. This is cancel-equivalent and therefore grants nothing — a user
  canceling the prompt was always possible in production, so the flag cannot
  be abused even though it exists in shipped binaries (env vars are settable
  by any process; that is fine because the flag only ever yields
  Canceled/false). SECURITY INVARIANT, enforced by the CLI test
  `test_hello_suppress_prompt_flag_never_grants_access` (runs against the
  release binary): the flag must never return Verified, never reach the
  engine's real unlock, never serve the API key, and never pass the
  disable-protection consent. Any change that lets it
  grant access is a critical vulnerability. The real unlock path (successful
  Windows Hello verification) is inherently interactive and is never
  automated by the test suite.
  The Windows Security dialog only comes to the FOREGROUND when the consent
  is attached to a window of the ACTIVE application (`RequestVerificationForWindowAsync`,
  `IUserConsentVerifierInterop`): the GUI attaches to its own main window on
  the UI thread (`RequestHelloUnlockAsync`), and the CLI transport attaches
  to a 1x1 window it owns in the CLI process (`ControlApiClient::ConsentWithHello`
  → blocking `RequestHelloUnlock` → `TryWindowedPrompt`/`RunWindowedPrompt`
  in `hello_unlock.cpp`, which creates the window on a dedicated message-pump
  thread, shows it and tries to make it the active window). Both clients then
  report the verified result to the engine via `POST /unlock`. An engine-owned
  prompt — even window-attached to an engine window — belongs to a BACKGROUND
  process and always lands behind other windows; the engine's blocking
  `RequestHelloUnlock` still makes that best-effort attempt for raw API
  callers (`/unlock/hello`, `/hello/verify`) and otherwise falls back to
  unowned `RequestVerificationAsync`. The interop COM calls are wrapped in SEH
  (raw COM only, `CreateWindowedVerification`) so a broken consent service
  degrades to the unowned fallback instead of an access violation. The async
  variant's prompt canceller is a detached `std::thread` holding shared_ptr
  ownership — the earlier `fire_and_forget` + `winrt::resume_after` watchdog
  coroutine raced its own frame teardown and crashed (SEH 0xC0000005 at the
  `xchg` of `done->exchange` after `CloseThreadpoolTimer`, fault offset
  0x930EE in the 1.1.3 build) — do NOT reintroduce a coroutine watchdog here.
  The CLI transport special-cases `/unlock/hello`, `/hello/verify` and
  `/settings/disableMasterPassword` with a
  90 s WinHTTP receive timeout (the usual 3 s would abort mid-prompt):
  `windows/engine/control_api_client.cpp`.
- Reminder: availability is NOT enrollment — `CheckAvailabilityAsync` returns
  Available on machines with no Hello configured; a headless run leaves an
  unanswered "Windows Security" prompt on the desktop until the blocking
  path's watchdog fires. The GUI stays on the padlock overlay after any
  failed/cancelled attempt (no dialog, no exit); the CLI reports exit code 1 +
  message ("windows hello consent canceled", "windows hello consent timed out
  (no answer)", "...not available on this
  device", ...).

## Quick Build (for testing)

Run from the `windows` folder:

```powershell
.\buildquick.ps1
```

This will:
1. Stop any running `AgentRedactorUI.exe` / `agentredactor.exe`.
2. Find MSBuild (BuildTools / Enterprise / Professional).
3. Build `Release|x64` for the GUI and the engine (change with `-Configuration Debug` if needed).
4. Copy the `models\` folder and icon resources to `build\x64\Release\`.
5. Produce `build\x64\Release\AgentRedactorUI.exe` and `agentredactor.exe`.

The EXE can be run directly from that folder for rapid iteration.

### Hugging Face tokenizer

Hugging Face tokenization is enabled by default through `../third_party/hf_tokenizer`, a pinned Rust static-library adapter that preserves the C++ `BPETokenizer` interface. MSBuild invokes Cargo automatically for the current architecture (`HFTokenizerRustTarget`); `HFTokenizerLib` can override the static-library path when Cargo uses a separate target directory. Pass `-p:HFTokenizer=false` only for a fallback build using the old custom tokenizer. Linux/macOS use the same adapter through `AGENTREDACTOR_HF_TOKENIZER` in `core/CMakeLists.txt`. Rust/Cargo is a build-time dependency, not a runtime dependency: the adapter and Hugging Face/transitive Rust license notices are linked/staged in the application packages. Regenerate the notices with `python third_party/hf_tokenizer/generate_notices.py` after changing the Cargo dependency lockfile.

`tests/cli/pii_tokenizer_ab.py` runs the real engine against the synthetic 804-entity corpus, clean text, a Unicode/token-offset probe, and long Anthropic signature fields. It records exact and overlap entity metrics, raw leaks, token/reference parity, wall/tokenizer/ONNX/Viterbi/entity-assembly/replacement/JSON/upstream time, and process memory. Set `AGENTREDACTOR_ENGINE_BIN` to the engine under test and use separate output labels for the custom and Hugging Face runs. `--signature-source <log>` replays unique Anthropic signatures from a local log without writing their contents into the result JSON; `--signature-chars` optionally selects lengths, and each real signature is sent twice to verify fragment-cache behavior.

## Full Release Build (MSI + MSIX)

Run from the `AgentRedactor` folder when you need installer packages:

```powershell
.\build.ps1
```

This performs a release build and then packages the output into:
- `build\AgentRedactor-<arch>.msix` (per architecture; pass `-Platform x64` or `-Platform ARM64`, default x64)
- `build\AgentRedactor.msixbundle` (x64 + ARM64 combined, via `.\buildbundle.ps1` after building both archs — optional; for the Store we submit the two per-arch `.msix` files in one submission instead, since the bundle exceeds GitHub's 2 GB release-asset limit)
- `build\msi\AgentRedactor.msi`

The script also:
- Generates a multilingual `resources.pri` from all `Strings\<lang>\Resources.resw`
  files using `makepri.exe`.
- Builds a multilingual MSI with embedded language transforms for every supported
  language.

This script downloads NuGet and WiX v3.14 if they are not present, so the first run may take a while.

## Release Channels

The app ships through two channels from the same codebase, both versioned from
`version.txt` (see the project layout above):

- **Microsoft Store (MSIX)** — `.\build.ps1`. The full ~1.6 GB model weights are
  packed inside the MSIX. Contains **zero** update code (Store policy). The MSIX
  `Identity Version` is stamped from `version.txt` at pack time (x.y.z → x.y.z.0),
  so a `new-release.ps1` bump also versions the next Store submission; submission
  itself is manual (download both per-arch MSIX files from the rolling `latest`
  GitHub release, upload to Partner Center).
- **Self-release (Velopack)** — `.\build-selfrelease.ps1 [-Platform x64|ARM64]`.
  Compiles with `AGENTREDACTOR_SELFRELEASE` (via `-p:SelfRelease=true
  -p:AppVersion=<version.txt>`), excludes `*.onnx_data` from the model copy
  (weights download on first run to `%LOCALAPPDATA%\windows\models`),
  skips MSIX packing, and runs `vpk pack` into `build\velopack\` (x64,
  channel `win`) or `build\velopack-arm64\` (ARM64, channel `win-arm64`).

Key pieces of the self-release channel:

- `version.txt` is the version source of truth; it becomes `AR_VERSION_STRING`
  → `APP_VERSION` (`../core/include/constants.h`) and the `vpk pack` version. For the
  exe's VERSIONINFO resource, the vcxproj passes `ResourceCompile` a separate
  quote-free define set (`AR_VERSION_TEXT` + `AR_VERSION_QUAD`, stringized in
  `resources/app.rc`) because embedded quotes do not survive the MSBuild →
  rc.exe command line (the quoted value silently compiled in empty and the exe
  read as 0.0.0.0). Keep `app.rc` to a SINGLE StringFileInfo block: version.dll
  (GetFileVersionInfo) rejects VERSIONINFO resources larger than 32 KB — the
  old fully-localized 53-block resource exceeded that and read as 0.0.0.0.
- `src/update_manager.cpp` (all inside `#ifdef AGENTREDACTOR_SELFRELEASE`):
  polls `releases.<channel>.json` from the arch-aware update feed
  (`https://api.agentredactor.negativestarinnovators.com/updates/win` on x64,
  `.../updates/win-arm64` on ARM64, selected via `_M_ARM64`),
  downloads newer full packages, and applies them via the bundled
  `Update.exe apply --package <nupkg> --waitPid <pid>` after a restart prompt.
  `App.cpp` exits immediately on `--veloapp-*` lifecycle args.
- `../core/src/model_downloader.cpp` (both channels): first-run download of
  `model_quantized.onnx_data` exclusively from the Cloudflare R2 endpoint
  (`https://api.agentredactor.negativestarinnovators.com/models/...`; R2 is
  the single host for model downloads — no fallback). The download is parallel
  segmented + resumable (`Utils::HttpDownloadFileSegmented`, 8 ranges to
  `.partN` files, falling back to a resumable single stream); interrupted
  downloads keep `.partial`/`.partN` files so a retry resumes. Weights are
  only accepted at exactly `kWeightsExpectedBytes` — a wrong-sized file is
  deleted and re-downloaded (self-heal for old corrupt installs). Only fires
  when the weights are missing. `AppState` resolves the model dir via
  `ModelDownloader::ResolveModelDir()` (exe-dir first, fallback second), and
  deletes fallback-dir weights (never MSIX exe-dir weights) when the detector
  fails to initialize right after a successful download.
- To cut a self-release: carry the version bump IN the release PR, merge once,
  and let `release-selfrelease.yml` produce a final-version candidate on
  `main`. The candidate builds and packs both arches and passes settings/
  locked-save tests, fresh-install E2E, both previous-live upgrade E2E modes
  (unprotected and password-enabled), and the FlaUI GUI suite on both arches.
  Then tag `v<version>` on that exact merge commit, or manually dispatch with
  `version`, `candidate_run_id`, and `publish=true`. Publication verifies and
  uploads the existing candidate artifacts instead of rebuilding. After
  publishing, `verify-live` runs the public `install.ps1` one-liner on fresh
  x64/ARM64 runners. PRs remain dry-runs (no publish or GUI suite; synthetic
  live+1 versioning lets the upgrade E2E run). Local loop:
  `.\build-selfrelease.ps1` then install `build\velopack\*-Setup.exe`.
- Docs-only changes (root `README.md`, `AGENTS.md` files) need no version bump
  and no release: the README ships in no release artifact (MSIX, AppImage, and
  the Cloudflare worker are all built from `windows/`, `linux/`, and
  `cloudflare/` only), so a docs PR is just a normal merge to main. The
  user-facing website under `website/` deploys separately (wrangler) and is
  likewise independent of the release tagging.
- Platform-selective CI uses `scripts/ci_platform_changes.py`. Windows-only
  changes skip Linux/macOS builds; shared code, models, translations, common
  tests, `version.txt`, and workflow changes build every platform. Main
  produces MSIX and self-release candidates only when Windows is affected.

## Common Files to Know

| Area | Key files |
|------|-----------|
| Startup / tray-only launch | `App.cpp`, `../core/include/constants.h` (`RegisterStartupTask`) |
| Main window sizing | `MainWindow.cpp` |
| Home page UI layout | `HomePage.xaml`, `HomePage.cpp` (per-profile cards incl. Prompt card at bottom; sidebar `SettingsButton` above `ReportProblemBtn` navigates to `SettingsPage`) |
| Global Settings page | `SettingsPage.xaml`, `SettingsPage.cpp` (fresh page: Language, Start on Boot immediate via `RegisterStartupTask`/`UnregisterStartupTask`, Windows Hello password reusing the real `RequirePassword` Hello flow, full Logs card, Updates; Back via `SettingsBackButton`). Tray menu Language/Start-on-Boot remain. |
| Proxy engine | `../core/src/proxy_engine.cpp`, `../core/src/http_server.cpp` |
| Settings persistence | `../core/src/settings_manager.cpp`, `../core/src/migrations/settings_migrator.cpp` |
| Per-user config dir | `%APPDATA%\AgentRedactor` — `settings.json` plus per-user state files such as `redaction_state.json` (placeholder label counters, no PII). Report-a-problem logs come from `agent_redactor.log` records tagged `[standard]` (current session) and the newest archived `sessions/*.log` (previous session), taking the last 100 records; `WriteLogLine` indents continuation lines so record headers are unambiguous. Tag rules (`core/include/logging.h`): `LOG`/`LOGF` write `[standard]` when `logging_enabled` is on (default for normal/redacted lines — headers via `MaskHeadersForLog`, URL query values via `MaskUrlQueryValues`); `LOG_SENSITIVE`/`LOG_SENSITIVEF` write `[sensitive]` ONLY when both `logging_enabled` and Show sensitive are on (hard-gated in `Utils::LogSensitiveMessage`; never in reports — used for raw keys, raw client bodies, raw matched PII, stage texts before full redaction, and setting string values other than `appLanguage`/`onnxProvider`, alongside a standard twin); `LOG_LOCAL` and `LOG_LIFECYCLE` write `[local-only]` (excluded from reports — lifecycle lines and per-chunk/label-ID debug spam). Only the engine rotates `agent_redactor.log` into `sessions/` at startup (GUI calls `InitializeLogging(..., false)`). Delete-all-logs (`DELETE /logs` -> `ClearLogs` -> `Utils::ClearLogFiles`) deletes `agent_redactor.log` and `sessions/*.log`; report preview uses `GET /support/diagnostics`. Keep any new per-user state file in this dir so clean/uninstall flows and the GUI-test `%APPDATA%` backup cover it automatically. |

## Prompt notice injection & schema v3

Per-profile `promptEnabled` / `promptCustom` (`ApiKeyProfile`) power the system-level privacy notice. Schema version 3 adds `prompt_enabled` to existing profile objects via `Migrate2To3`. `settings.json` stores `prompt_enabled` and `prompt_custom` (empty string = use `ApiKeyProfile::DefaultPrompt()`); GUI prompt checkboxes save `prompt_enabled` on click (text edits use Save prompt); control API `/profiles` also returns `effective_prompt` for GUIs. Prompt injection runs after JSON redaction in `ProxyEngine::ProcessRequest`, only on chat POST paths (`/messages`, `/chat/completions`, `/responses`, Gemini `:generateContent`/`:streamGenerateContent` — Gemini support is implemented and tested against mock SSE but unadvertised until live-verified). Streaming unredact trigger `needsUnredaction` checks session label maps, not a `<<REDACTED_` substring search (which false-positives on prompts/text mentioning that prefix).

## Changing the settings schema

`settings.json` is versioned via `settings_version` (absent == 1, the original
unversioned layout). The current version is `SETTINGS_SCHEMA_VERSION` in
`../core/include/migrations/settings_migrator.h`. To change the schema:

1. Bump `SETTINGS_SCHEMA_VERSION` by one.
2. Add a `MigrateNToN+1` step to the ordered table in
   `../core/src/migrations/settings_migrator.cpp` (marked "ADD FUTURE MIGRATIONS
   HERE"). Never edit or reorder steps that have shipped — older installs
   replay them verbatim.
3. Add a fixture under `tests/migration/fixtures/settings/` (a pre-migration
   `settings.json` plus its expected post-migration form) so the
   `--selftest-migrate-settings` migration tests cover the new step.

`SettingsManager` runs `SettingsMigrator::MigrateInPlace` right after every
load and saves when anything changed. On a JSON parse failure the corrupt file
is first backed up to `<name>.corrupt-<timestamp>.bak` and only then reset.

## Build Requirements

- Windows 10/11
- Visual Studio 2022 Build Tools (or higher) with the **Desktop development with C++** workload
- Windows SDK 10.0.17763.0 or later (the SDK's `makepri.exe`, `MakeAppx.exe`, `wilangid.vbs`, and `MsiTran.exe` are used for packaging)
- NuGet packages are already checked in under `packages\`; MSBuild will use them directly
- Rust/Cargo via rustup (pinned by `third_party/hf_tokenizer/rust-toolchain.toml`) for the default Hugging Face tokenizer build; no Rust runtime is needed on end-user machines

## End-to-End Tests

Testing is done through the GUI E2E suite in `tests/gui/`. It drives the **real** `AgentRedactorUI.exe` Windows UI with a FlaUI/C# helper and verifies proxy behaviour against an `aiohttp` mock LLM. The CLI suite in `tests/cli/` runs `agentredactor.exe` standalone against an isolated config dir (`AGENTREDACTOR_CONFIG_DIR`) and drives the CLI subcommands as subprocesses — fast, no GUI, no FlaUI helper needed (`pytest -v cli/`).

### Build for testing

The GUI tests use the normal Release binary; no test-only build flag is required.

```powershell
.\buildquick.ps1 -Configuration Release
```

### Run the tests

```powershell
cd ..\tests
pip install -r requirements.txt
pytest -v gui/
```

## GUI End-to-End Tests

A small FlaUI/C# helper drives the real Windows UI from Python. The goal is to exercise proxy redaction, statistics, and profiles through the actual application window and settings persistence path. Protocol-mode translation was removed; the proxy always forwards requests unchanged (`none` mode).

### Layout

- `tests/gui/windows/FlaUIHelper/` — C# console app using **FlaUI.UIA3**.
- `tests/gui/windows/build.ps1` — builds the helper with the same MSBuild toolchain used for AgentRedactor.
- `tests/gui/windows/gui_driver.py` — Python wrapper that invokes `FlaUIHelper.exe`.
- `tests/gui/gui_process.py` — starts/stops `AgentRedactorUI.exe` (and the `agentredactor.exe` engine it spawns) using the real `%APPDATA%` / `%LOCALAPPDATA%` directories.
- `tests/gui/conftest.py` — backs up the user's real `AgentRedactor` data, creates a clean test profile, and restores the original data after the test.
- `tests/gui/test_gui_keyword_redaction.py` — focused keyword scenarios: case-insensitive/case-sensitive matching, deletion, toggling case sensitivity, modifying keyword text, statistics/session redactions, and log output.
- `tests/gui/test_gui_regex_redaction.py` — focused regex scenarios: adding, deleting, modifying, enabling/disabling, statistics/session redactions, and log output.
- `tests/gui/test_gui_pii_controls.py` — toggles PII types through the Home page grid and asserts person/email/disabled/toggle behaviour.
- `tests/gui/test_gui_statistics.py` — verifies request counts and per-session redaction labels are surfaced in the UI.
- `tests/gui/test_gui_protocol_modes.py` — **removed/deprecated**: protocol-mode translation is no longer available.
- `tests/gui/test_gui_profiles.py` — adds a second profile through the UI.
- `tests/gui/test_gui_verbose_logging.py` — toggles verbose logging through the UI.
- `tests/gui/test_gui_master_password.py` — the Windows-Hello lock scenarios
  (enable direct, startup lock padlock overlay, CLI disable rejected while
  locked — the engine runs the consent inside the disable call, so without a
  real verification the protection stays on). These tests set
  `AGENTREDACTOR_HELLO_SUPPRESS_PROMPT=1` (plus
  `AGENTREDACTOR_HELLO_TIMEOUT_MS=1500` as belt-and-braces) so the auto-run
  Hello prompt behaves as cancelled: no system "Windows Security" dialog ever
  appears, so the harness is never blocked by it on Hello-enabled machines
  and the lock flow is deterministic anywhere.

### Build the helper

```powershell
cd tests\gui\windows
.\build.ps1
```

This uses the existing `windows\build\tools\nuget.exe` to restore `FlaUI.Core`, `FlaUI.UIA3`, and `Microsoft.NETFramework.ReferenceAssemblies.net48`, then compiles with MSBuild.

### Run the GUI tests

```powershell
cd tests
pytest -v gui/
```

Each test:
1. Backs up `%APPDATA%\AgentRedactor` and `%LOCALAPPDATA%\AgentRedactor`.
2. Writes a clean test `settings.json` into `%APPDATA%\AgentRedactor`.
3. Starts the normal `AgentRedactorUI.exe` window.
4. Uses the FlaUI helper to drive the UI (add keywords/regex/PII toggles/profiles).
5. Sends OpenAI and/or Anthropic requests through the proxy and asserts redaction and statistics.
6. Stops the app and restores the original user data.

### Current status

- Twenty-four GUI end-to-end tests are implemented and pass reliably with the normal Release binary.
- The test-only `--data-dir` option and `AGENTREDACTOR_ENABLE_TEST_COMMANDS` build flag have been removed; the GUI suite uses the real `%APPDATA%` / `%LOCALAPPDATA%` paths and backs them up during each test.
- PII checkboxes are toggled via the UIA `TogglePattern` instead of mouse clicks, avoiding `NoClickablePointException` for virtualized grid items.
- A small app-side fix in `HomePage::ShowHttpWarningAsync()` guards against showing a second HTTP warning `ContentDialog` while one is already open, which previously caused a catastrophic failure when saving an HTTP-backed profile multiple times.
- The FlaUI helper supports keyword-management commands (`get-keywords`, `toggle-keyword`, `delete-keyword`, `set-keyword-text`, `set-keyword-case`). Keyword list rows expose stable `AutomationId` values (`KeywordCheckBox_*`, `KeywordCaseButton_*`, `KeywordTextBox_*`, `KeywordDeleteButton_*`) so the helper can read and manipulate them without relying on the non-exposed `KeywordListPanel` container.

## Notes

- The "Fatal error occurred. See debug.log for details." dialog is
  `MyExceptionFilter` in `App.cpp` (an SEH crash in the GUI). `debug.log`
  (next to the exe) is **rotated, not deleted**, at every startup — the
  previous run's crash frames land in `debug.prev.log`, so a crash report
  must be read from BOTH files before the next launch overwrites the
  rotation. A crash with 0xc0000409 in ucrtbase usually means an unhandled
  C++ exception escaped a `fire_and_forget` coroutine; 0xc000027b is a
  stowed WinUI XAML exception.
- The WinUI 3 project defines `DisableXamlGeneratedMain=true` and uses a custom `wWinMain` in `App.cpp`.
- The old Win32 UI in `src/app.cpp` is **not** compiled by `AgentRedactor.vcxproj`; it is left in the repo for reference.
- When changing XAML, MSBuild will regenerate the `.xaml.g.hpp` files automatically.
- Localization uses `.resw` files under `Strings\`. `EnablePriGenTooling` and `EnableCoreMrtTooling` are disabled in the `.vcxproj` because the BuildTools edition does not include the AppxPackage MSBuild targets; `build.ps1` and `buildquick.ps1` generate the PRI files manually with `makepri.exe`.
- The build scripts configure `makepri.exe` with default qualifiers for all supported
  languages so every translation is included in the generated `resources.pri`.
- At runtime the app applies the saved language by setting the MRT `ResourceContext` `Language` qualifier (`Windows.ApplicationModel.Resources.Core.ResourceManager.Current.DefaultContext().QualifierValues()["Language"]`); this is the supported mechanism for unpackaged desktop apps. `PrimaryLanguageOverride` is also attempted but may be ignored on unpackaged apps.
- Supported languages are declared once in `../core/include/constants.h` (`SUPPORTED_LANGUAGES`).
  See `docs/languages.md` for the full list, RTL/LTR direction, and script families.
  The Settings language `ComboBox` and the tray Language submenu are built dynamically
  from this list, so adding a new language only requires a new `Strings/<tag>/Resources.resw`
  file, a matching `packaging/AgentRedactor.<tag>.wxl`, and an entry in `SUPPORTED_LANGUAGES`.
- The tray Language submenu shows a checkmark next to the active language and automatically restarts the app when a different language is selected.
- In-session language changes run through `AppState::SetLanguage` -> `MainWindow::ReloadLocalization` (posted at `DispatcherQueuePriority::Low` with a `try/catch` guard). `SettingsPage`'s `ComboLanguage.Items` are built once and must never be cleared/replaced during localization: native names are locale-invariant, `LocalizeStaticUI` only updates item 0's text and leaves `SelectedItem` untouched (`Items().Clear()` during dropdown close/selection commit throws a stowed `0xc000027b` / `0x8000ffff` inside `Microsoft.UI.Xaml.dll` after `ReloadLocalization` returns).
- Right-to-left (RTL) layout is supported for Arabic (`ar-SA`), Hebrew (`he-IL`), and Urdu (`ur-PK`). The app sets `FlowDirection="RightToLeft"` on the main window frame and on each page when the current language is RTL.
- To regenerate all `.resw` and `.wxl` files (including the existing German file), run:
  ```powershell
  python windows/generate_localizations.py
  ```
- A helper script, `windows/generate_new_languages.py`, can translate the English `.resw` strings into new languages using Google Translate via `deep-translator`. It is intended for bootstrapping translations and should be reviewed by native speakers before release.
