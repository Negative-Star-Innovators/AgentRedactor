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
  dual-mode). Owns settings (schema v5: rule packages + allowlist), PII detection, the proxy data plane, and a localhost
  control API (127.0.0.1 only, bearer token in `<configDir>/control.json`).
  Run the engine bare (`agentredactor.exe` with no args) or with `--console`
  for a foreground debug run; there is NO `engine run` / `engine stop` CLI
  command — engine lifecycle belongs to the GUI (spawn on startup, stop/lock
  on quit; the engine also launches directly without a console when the GUI
  CreateProcesses it).
  The same binary is also the CLI: `agentredactor <subcommand>` (status,
  get/set, profiles, packages, rules, allowlist, prompt, password) talks to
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
- `HomePage.xaml` / `HomePage.cpp` / `HomePage.h` — persistent top-tab shell + Proxy, AI Detection, Activity panels.
- `RulesPage.xaml` / `RulesPage.cpp` / `RulesPage.h` / `RulesPage.idl` — `RulesPage` `UserControl` embedded in `HomePage`'s Rules tab: Packages/Allowlist sub-tabs, package master-detail, rule rows (read-only on official packages), add forms (custom packages only), local `Add built-in packages` dialog (`AddBuiltinPackagesBtn`). Dry-run lives on `HomePage`'s top-level Test tab. Legacy `RegexPage.*` / `KeywordsPage.*` remain in the project file unused.
- `SettingsPage.xaml` / `SettingsPage.cpp` — global Settings cards; shown inside `HomePage`'s `SettingsInnerFrame` (`BtnBack` collapsed).
- `MainWindow.xaml` — window host + lock overlay (`frame_` hosts `HomePage`).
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
agentredactor packages list|show|create|rename|delete|enable|disable|builtin|restore|export|import ...
agentredactor rules list <package> [--profile P]
agentredactor rules add <package> <regex|keyword> <value> [--name N] [--ignore-case] [--group N] [--validator NAME] ... (custom packages only)
agentredactor rules remove|enable|disable <package> <ruleId|name|value> ...
agentredactor allowlist list|add|remove|enable|disable ...
agentredactor regex ... | keywords ...        RETIRED non-mutating stubs (exit code 2)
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
enforces it, mirroring the GUI checkbox). `rules add` validates pattern syntax,
zero-length-match probes, type-specific fields, and regex `group` locally
before gating (exit 2 on invalid usage/pattern) as well as engine-side on POST.
Every command takes a fixed number of positional arguments — extra words are rejected as
`unexpected argument` (usage, exit 2) instead of being silently ignored; on
Linux shells, unquoted brace expansion (`{,20}`) otherwise splits a pattern
into two arguments, so the help text tells Linux users to quote patterns.
Duplicate rule definitions inside the SAME package (same canonical pattern
after `{,N}` normalization + case/word flags, or same keyword value + case/word
flags) are rejected on add (`duplicate_rule`); duplicates across DIFFERENT
packages are allowed and expected. Legacy `regex` and `keywords` subcommands
are retired non-mutating stubs that print a migration hint to `rules`/`packages`
and return exit code 2 without password gating. The CLI deals only in **single PII types** (e.g.
`secret`, `private_email`) — there are no PII categories on the CLI, matching
the GUI; a category name like `CONTACT` is rejected as an unknown type.

`profiles add` prints the created profile's id on success
("created profile <id> (<alias>)") or a failure message; without `--port` it
picks the first free port from 8080 like the GUI. `profiles delete` accepts
ONLY the profile id (never an alias or list number — those could point at a
different profile later) and refuses to delete the last profile.

Password model: with no master password everything is open. With Windows
Hello enabled there is **no `unlock` command and no session-wide unlock
step**: every gated command (get/set/profiles/packages/rules/allowlist/pii-types)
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
  the Windows Hello prompt runs immediately on every appearance when the
  engine session is locked: first start, and close-to-tray → tray Open re-open.
  `EnsureLockState` queries live `GET /status` (not the cached snapshot) and
  never calls `LockSession()` when `/status` reports `unlocked: true` (so an
  external unlock via API/CLI is not overwritten by a window show/retry timer).
  The engine is locked on window hide
  and after **10 minutes without input** (any keyboard/mouse/touch activity
  resets the timer), at which point the overlay + prompt re-appear. A failed
  or cancelled prompt simply stays on the padlock overlay (no retry/exit
  dialog); `AppState::Shutdown`
  locks the engine (`PUT /settings/lock`) when it is left running so the next
  open must authenticate again. The overlay lives in MainWindow (covers all
  pages); `HomePage` no longer runs any startup lock flow. The overlay is
  ALSO shown for the duration of the disable-protection consent
  (`AppState::SetSessionLockOverlay`), so the
  app content is never visible behind the Windows Security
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
| Top-tab shell + Proxy/AI/Activity tabs | `HomePage.xaml`, `HomePage.cpp` (persistent top bar `TopTab_Proxy`/`TopTab_Rules`/`TopTab_AIDetection`/`TopTab_Test`/`TopTab_Activity` left, `SettingsButton` + `ReportProblemButton` right; left `ProfileList` rail always visible below top bar; 6 kept-alive panels (`PanelProxy`, `PanelRules`, `PanelAI`, `PanelTest` at index 3, `PanelActivity` at index 4, `PanelSettings` at index 5)). Proxy tab order: collapsible QuickStart (persisted in global `ui.quickstart_expanded`), Proxy card, Prompt card; all tab cards stretch full pane width with uniform 22px horizontal padding (no MaxWidth centering), Settings shares same padding/left edge. AI Detection tab holds AI card; Activity tab holds Statistics + Session Redactions. Lock overlay in `MainWindow` collapses `frame_` (covers top bar + rail). |
| Rules tab (Packages / Allowlist) | `RulesPage.xaml`, `RulesPage.cpp` (embedded `UserControl`; top row has only `PackagesSubTabBtn`/`AllowlistSubTabBtn` left and right-aligned single-line `ScopeText` (`Rules_ProfileScopeFormat` = `Profile: {0}`) on the right; package detail header banner (`PkgDetailHeaderCard`) spans full width above both columns, with 280px left package card and `*` rule list below, `PkgRow_<id>` Button rows with full-name wrap and `PkgEnable_<id>` toggles; package action buttons live in a pinned 2x2 `PackageActionFooter` at the bottom of the Packages card below `ScrollViewer`: row 1 `NewPackageBtn` + `AddBuiltinPackagesBtn` (short labels `New` / `Built-in` (`Rules_BuiltinBadge`) / `Import` / `Export` via `Rules_NewShortBtn`/`Rules_ImportShortBtn`/`Rules_ExportShortBtn`, with full tooltips and AutomationProperties Name, tooltip full `Rules_AddBuiltinPackagesBtn`), row 2 `ImportPackageBtn` + `ExportPackageBtn`, hiding with Packages sub-tab; `AddBuiltinPackagesBtn` opens local `ShowAddBuiltinPackagesDialogAsync` (`/builtin-packages/catalog` + `POST /builtin-packages/install`) whose PrimaryButtonText uses slash subkey `LS(L"HomePage_Regex_AddButton/Content")`; official packages show read-only rule name/value boxes, hide rule options/Add-rule bar, and still allow Delete + per-profile toggles; custom packages have collapsible `AddRuleToggleBtn`/`AddRuleCard` add-rule bar above rule rows; `Keyword*`/`Regex*`/`Rule*` UUID-keyed AutomationIds on flat divider-separated rows; `PackageDisplayName`/`RuleDisplayName` resolve `i18n` by current MRT tag -> base tag -> `default:true` entry -> root fallback, `user.custom.default` label localized via `Rules_CustomRulesName`; package disable does not emit status text). |
| Test tab | `HomePage.xaml`, `HomePage.cpp` (top-level `TopTab_Test` between AI Detection and Activity; shared `TestInputBox`/`TestOutputBox` and 3-mode buttons `TestMode_Rules`/`TestMode_Model`/`TestMode_All` (`testMode_` 0 Rules only / 1 Model only / 2 Rules + Model, default 0) sending `includeRules`/`includeAiModel` to `POST /profiles/<id>/test-redaction`; `TestRunBtn`/`TestCopyBtn`/`TestClearBtn`/`TestSummaryText`; mode switch clears output+summary keeping input, profile switch clears results, Clear button wipes input+output+summary; scope label `TestScopeText` uses profile `currentProfileId_` (`Rules_ScopeFormat`)). Profile rail column width is 195px. |
| Global Settings page | `SettingsPage.xaml`, `SettingsPage.cpp` (rendered inside `HomePage`'s `SettingsInnerFrame` on tab index 4; `BtnBack` collapsed because Settings is now a top-right tab. Contains Language, Start on Boot, Windows Hello password, Logs, Updates; `SettingsInnerFrame` navigated once). Tray menu Language/Start-on-Boot remain. |
| Proxy engine | `../core/src/proxy_engine.cpp`, `../core/src/http_server.cpp` |
| Settings persistence | `../core/src/settings_manager.cpp`, `../core/src/migrations/settings_migrator.cpp` |
| Per-user config dir | `%APPDATA%\AgentRedactor` — `settings.json` plus per-user state files such as `redaction_state.json` (placeholder label counters, no PII). Report-a-problem logs come from `agent_redactor.log` records tagged `[standard]` (current session) and the newest archived `sessions/*.log` (previous session), taking the last 100 records; `WriteLogLine` indents continuation lines so record headers are unambiguous. Tag rules (`core/include/logging.h`): `LOG`/`LOGF` write `[standard]` when `logging_enabled` is on (default for normal/redacted lines — headers via `MaskHeadersForLog`, URL query values via `MaskUrlQueryValues`); `LOG_SENSITIVE`/`LOG_SENSITIVEF` write `[sensitive]` ONLY when both `logging_enabled` and Show sensitive are on (hard-gated in `Utils::LogSensitiveMessage`; never in reports — used for raw keys, raw client bodies, raw matched PII, stage texts before full redaction, and setting string values other than `appLanguage`/`onnxProvider`, alongside a standard twin); `LOG_LOCAL` and `LOG_LIFECYCLE` write `[local-only]` (excluded from reports — lifecycle lines and per-chunk/label-ID debug spam). Only the engine rotates `agent_redactor.log` into `sessions/` at startup (GUI calls `InitializeLogging(..., false)`). Delete-all-logs (`DELETE /logs` -> `ClearLogs` -> `Utils::ClearLogFiles`) deletes `agent_redactor.log` and `sessions/*.log`; report preview uses `GET /support/diagnostics`. Keep any new per-user state file in this dir so clean/uninstall flows and the GUI-test `%APPDATA%` backup cover it automatically. |


## Rule packages, allowlist, and scoped profile endpoints (settings schema v5)

- Engine owns truth; GUIs and CLI only render state and send mutations over the
  loopback control API. GUIs never compute effective rule sets locally for the proxy.
- Settings schema is **5** (`SETTINGS_SCHEMA_VERSION`). `Migrate3To4` and
  `Migrate4To5` are marker steps in `settings_migrator.cpp`; actual rule extraction
  and official-library seeding run post-decrypt in
  `SettingsManager::PostDecryptMaintenanceLocked` so locked `_enc` fields are never
  rewritten as plaintext. Seeding saves once via `SaveSettings` only when state
  changed (so an untouched migrated/selftest profile stays byte-identical).
- Storage and official vs custom model:
  - Root `installed_official_package_ids` is the library membership list of
    official package IDs AND the seed-once marker. `EnsureOfficialLibrarySeededLocked`
    seeds it once from official packs with `default_installed: true` (all 4 ship
    `default_installed: true` and `default_enabled: true` except Government IDs
    which is `default_enabled: false`). Official packs are NEVER auto-resurrected
    once deleted (`DeletePackage` removes from `installed_official_package_ids`,
    all profiles' `enabled_package_ids`, `rule_overrides`, and `package_order`).
  - Official (built-in) package definitions live in `rules/builtin/*.arpkg.json`
    and are embedded into `core/include/builtin_rules_data.h` by
    `python scripts/embed_builtin_rules.py` (verify with `--check`; also checked
    by the `rule-package-precheck` job in `.github/workflows/build-linux.yml`).
    App updates load official rules/translations straight from the binary.
    **Official packages are read-only**: `UpdatePackage`, `AddPackageRule`,
    `UpdatePackageRule`, `DeletePackageRule`, and base-rule `SetPackageRuleEnabled`
    (without `profileId`) return `400 {"error":"official_readonly","message":"official package is read-only — duplicate as custom package to edit"}`.
    Allowed on official: package enable per profile, rule enable per profile
    (`rule_overrides` with `profileId`), export, delete from library, duplicate
    as custom, and install/restore via `POST /builtin-packages/install`.
  - File format (`.arpkg.json`): `format: "agent-redactor-ruleset"`, `format_version: 1`,
    `id`, `version`, `regex_dialect: "ecmascript"`, `default_enabled` (package default
    for NEW profiles), optional `default_installed` (library seed default, default
    `true`), and `rules[]`. Labels are EITHER root `name` (+ optional `description`)
    for plain custom packages OR an `i18n` object (mutually exclusive — root
    `name`/`description` must be omitted when `i18n` is present). Each `i18n` locale
    entry has non-empty `name` (<=100 pkg / <=120 rule chars), optional `description`
    (<=2000 pkg / <=500 rule chars), and `"default": true` on EXACTLY ONE fallback
    locale entry (English for built-ins; never duplicate `name`/`value` inside `i18n`).
    Export writes `i18n` only for `i18n` packages; import always strips `i18n` into
    plain root labels on the stored custom package.
  - Rule fields: `id` (unique within package), `type` (`regex`|`keyword`), `value`,
    optional `name`/`description` (or `i18n`), `enabled` (base default), keywords
    `case_sensitive` and `whole_word`, regex optional `group` (capture index,
    default 0) and `validator` — one of 8 fixed checksum names: `luhn`, `iban`,
    `br-cpf`, `fr-nir`, `it-codice-fiscale`, `kr-rrn`, `cn-resident-id`, `de-svnr`
    (implemented in `core/src/rule_core.cpp`; `luhn`/`iban`/`cpf` reject repeated-digit
    or known invalid forms). `case_sensitive`/`whole_word`/`group`/`validator` are
    NOT interchangeable between types. Keyword limits: <=1024 chars; regex <=4096;
    regex must compile under ECMAScript (leading `(?i)` = ignore case; bare regex
    is case-sensitive) and must not match zero-length strings on probes.
  - Custom packages in root `custom_packages` (encrypted `_enc` envelope when
    non-empty) are fully editable (rename/describe/add/edit/remove rules, reorder,
    duplicate, export/import) and untouched by app updates. `user.custom.default`
    (`Custom rules`) is created on fresh installs and after migration; deleting
    it sets `custom_default_deleted: true` (explicit creation in `custom_packages`
    vs implicit empty shell); `AddPackageRule` on missing `user.custom.default`
    recreates it. Legacy per-profile `keywords`/`regex_patterns` migrate into
    `user.custom.default` with per-profile `rule_overrides`, and each migrated
    profile's `enabled_package_ids` keeps only `user.custom.default` (so upgraded
    profiles redact EXACTLY what they redacted before). NEW profiles get
    installed library packages with `defaultEnabled == true` (via
    `DefaultEnabledIdsForSettings`) plus `user.custom.default`.
  - Per-profile state in `profiles[]`:
    - `enabled_package_ids` (array of package IDs enabled for that profile),
      `rule_overrides` (`"<pkgId>/<ruleId>": bool` per-profile rule enable overrides),
      `allowlist` (encrypted `_enc` array envelope when non-empty) and
      `allowlist_enabled` (default true), `rule_packages_migrated` flag.
    - `Profile` JSON still emits `keywords`/`regex_patterns` (empty `[]` post-migration)
      for legacy decoder compatibility, but `PUT /profiles/<id>` ignores incoming
      rule arrays and preserves package/allowlist fields. `SaveSettings` refuses to
      write plaintext sensitive fields while password-locked and refreshes
      `proxyRuntimeProfiles_` snapshot after decrypt guard; while locked,
      `GetProxyProfileByPort` serves that snapshot so proxies keep redacting without
      exposing encrypted secrets to the proxy data plane via disk re-reads.
  - Package/rule `i18n` localization in GUIs: resolve current tag -> base tag
    (e.g. `zh-CN` -> `zh`) -> entry with `default: true` -> root fallback.
    Official packages/rules apply localized labels; custom packages always show
    literal stored `name`/`description`. Official export uses `PackageToFileJson`
    preserving `i18n` without root labels; import strips `i18n` and gives official
    `com.agentredactor.*` IDs a fresh UUID (except `--on-conflict replace` on an
    already-installed official ID which returns 409 `builtin_package_replace`).
  - Translations handoff: `python scripts/i18n_export_templates.py --out <folder>`
    writes 52 `<tag>.json` files (only untranslated `gui` + `linux_tr` strings plus
    all package/rule English labels) plus `_en_reference.json` and `_README.txt`.
    `python scripts/i18n_merge_translations.py --in <folder>` validates all inputs
    (non-empty strings, `{0}`/`%1` placeholder parity, i18n field whitelist and
    length limits) BEFORE writing anything, then merges `.resw`, `.ts` (via
    `sync_ts.py` then `linux_tr` overrides), `.arpkg.json` `i18n` entries, regenerates
    `builtin_rules_data.h`, and surgically updates macOS `strings-manifest.json` +
    `Localizable.xcstrings`. Round-trip tests live in `tests/cli/test_i18n_handoff.py`.
- Redaction matching (`core/src/rule_core.cpp`, `proxy_engine.cpp`):
  - `CompiledRuleSet::Build` dedupes canonical rules and precompiles ECMAScript regexes
    (`ECMAScript|optimize` + `icase` only for `(?i)` patterns). Cached per session on
    `SessionState.compiledRules`, invalidated by `ComputeConfigHash` changes (resolved
    rules, allowlist, AI fields — NOT prompt fields or connection fields).
  - `FindRedactionSpans` selects non-overlapping spans by deterministic priority
    (length desc, fresh/forward tier, kind PII/Regex/Keyword, start, rule order).
    Allowlist match intervals form a union veto: any candidate span overlapping an
    active allowlist match is suppressed (vetoing overlaps intentionally so partial
    matches of an allowlisted token are not left half-redacted).
  - Placeholders/labels unchanged: `<<REDACTED_PII_N>>`, `<<REDACTED_REGEX_N>>`,
    `<<REDACTED_KEYWORD_N>>`. Session keyword label maps key by canonical rule value
    and unredact restores canonical keyword text (case-insensitive keyword matches
    restore original keyword casing, matching legacy `KeywordEngine`); regex and PII
    labels map to matched surface text so unredact restores exact original characters.
    `PreviewRedactText` (`POST /profiles/<id>/test-redaction`) runs in isolated local
    session state (never mints session counters/labels) and returns `redactedText`,
    `redactions[]` (label, matchedText, source, ruleId/packageId/ruleName/piiType) and
    `allowlisted[]` (text, entryId, entryName, suppressedCount).
- Control API (all package/allowlist/scoped mutations return HTTP 200 on success via
  `RuleResult`, or their 4xx/409 code with `{"error","message",...}` JSON; all return
  `403 {"error":"locked"}` while master-password locked):
  - `GET /packages?profile=<id>` (`packages` + `packageOrder`; `enabledForProfile` on each),
    `GET /packages/<id>?profile=<id>` (`{"package": meta, "rules": [...]}` with
    `enabledForProfile`/`overriddenForProfile`),
    `POST /packages` (create or `duplicateFromPackageId` — official duplicate source allowed),
    `PUT`/`DELETE /packages/<id>` (`PUT` official -> 400 `official_readonly`; `DELETE` works on both),
    `GET /builtin-packages/catalog[?profile=<id>]` (all 4 official packs + `installed` flag + `rules` preview),
    `POST /builtin-packages/install` (`{"packageIds":[...],"profileId":...,"enableOnProfile":bool}`),
    `POST /packages/reorder` (`{"order":[ids]}`),
    `GET /packages/<id>/export` (top-level `.arpkg.json` document), `POST /packages/import`
    (body `document` object or `documentText`, `onConflict` `rename`|`replace`|`skip`,
    `dryRun` returns `conflict`/`ruleCount` etc. without mutating).
  - Rules: `POST /packages/<pkg>/rules` (custom only), `GET /packages/<pkg>/rules?profile=...`,
    `PUT`/`DELETE /packages/<pkg>/rules/<rid>` (custom only), `POST /packages/<pkg>/rules/<rid>/enabled`
    (`{"enabled":bool,"profileId":...}` for official per-profile override; omitting `profileId`
    sets custom base default and returns `official_readonly` on official packs),
    `POST /packages/<pkg>/rules/bulk-enabled` (`{"profileId":...,"enabled":bool}`).
  - Per-profile package/allowlist: `PUT /profiles/<id>/packages/<pkgId>` `{"enabled":bool}`,
    `PUT /profiles/<id>/allowlist-enabled`, `GET`/`POST /profiles/<id>/allowlist`,
    `PUT`/`DELETE /profiles/<id>/allowlist/<entryId>` (broad allowlist entries return
    `broad_allow_entry` 400 unless `confirmBroad:true`).
  - Scoped profile fields (atomic narrow saves — GUIs use these instead of full-profile
    `PUT /profiles/<id>` for narrow edits): `PUT /profiles/<id>/connection` (`alias`,
    `port`, `upstreamUrl`, `apiKey` — restarts listeners ONLY if `port` changed),
    `PUT /profiles/<id>/ai` (`useOpenAIModel`, `piiConfidenceThreshold`, `enabledPIITypes`),
    `PUT /profiles/<id>/prompt` (`promptEnabled`, `promptCustom`; `promptCustom:""` clears
    custom prompt back to default), `POST /profiles/<id>/clear-stats`,
    `PUT /settings/ui` (`quickstart_expanded`, `disabled_packages_expanded`; `/settings/ui`
    changes do NOT bump `profilesRevision`). `GET /settings` includes `"ui"`.
    All rule/package/allowlist mutations apply live to subsequent proxy requests
    WITHOUT restarting proxy listeners (`profilesRevision_` bumps so GUIs poll-refresh).
- GUI autosave/scoped-save contract (Windows):
  - Package/rule/allowlist toggles and edits persist only their own scope immediately.
    Add-rule form sends `(?i)` prefix for regex when Ignore case checked (default off);
    keyword add form sends `case_sensitive` and `whole_word`. Row `LostFocus` value/name
    edits validate server-side and revert + show validation dialog on rejection.
  - Proxy card Save uses `/connection` only; Prompt enable saves `promptEnabled`
    immediately on click, Save prompt uses `/prompt` with `promptCustom` (never forces
    prompt enabled), Prompt Reset sends `promptCustom:""`. Drafts stay in memory
    across tab switches (`HomePage` panels kept alive, dirty dot on Proxy tab), and
    profile switch while dirty asks Save / Discard / Cancel (`ConfirmSwitchProfileAsync`).
    App Quit / close-to-tray does not show a draft confirm dialog (unsaved in-memory
    drafts are dropped on Quit, kept on tab switches and tray hide). AI toggle,
    threshold (`LostFocus`/Enter), and PII checkboxes save only via `/ai`.
- Windows GUI AutomationIds (`FlaUIHelper` auto-navigation maps them):
  - Top bar: `TopTab_Proxy`, `TopTab_Rules`, `TopTab_AIDetection`, `TopTab_Activity`,
    `SettingsButton`, `ReportProblemButton`. Rule rows keyed by rule UUID:
    `KeywordCheckBox_<id>`/`RegexCheckBox_<id>`, `KeywordTextBox_<id>`/`RegexTextBox_<id>`,
    `RuleName_<id>`, `KeywordCaseButton_<id>` (content `Yes`/`No`), `KeywordWholeWord_<id>`,
    `RuleIgnoreCase_<id>`, `KeywordDeleteButton_<id>`/`RegexDeleteButton_<id>`
    (official rows show only `KeywordCheckBox_<id>`/`RegexCheckBox_<id>` and read-only text boxes).
    Rules toolbar/dialog: `AddBuiltinPackagesBtn` (`NewPackageBtn`, `ImportPackageBtn`,
    `ExportPackageBtn`), dialog `BuiltinAddFilterAvailable`, `BuiltinAddFilterAll`,
    `BuiltinAddSearchBox`, `BuiltinAddCheck_<pkgId>`, `BuiltinPreviewToggle_<pkgId>`,
    `BuiltinAddEnableProfileCheck`.
    Allowlist: `AllowlistMasterToggle`, `AllowlistNewValueBox`, `AllowlistAddBtn`,
    `AllowEnabled_<id>` etc.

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
load and saves when anything changed. Migrations that must transform encrypted
fields (like v4 rule-package extraction) must run after decrypt via
`PostDecryptMaintenanceLocked` instead of inside `MigrateNToN+1` — never touch `_enc`
blobs from the plaintext migrator. On a JSON parse failure the corrupt file
is first backed up to `<name>.corrupt-<timestamp>.bak` and only then reset.

## Build Requirements

- Windows 10/11
- Visual Studio 2022 Build Tools (or higher) with the **Desktop development with C++** workload
- Windows SDK 10.0.17763.0 or later (the SDK's `makepri.exe`, `MakeAppx.exe`, `wilangid.vbs`, and `MsiTran.exe` are used for packaging)
- NuGet packages are already checked in under `packages\`; MSBuild will use them directly
- Rust/Cargo via rustup (pinned by `third_party/hf_tokenizer/rust-toolchain.toml`) for the default Hugging Face tokenizer build; no Rust runtime is needed on end-user machines

## End-to-End Tests

GUI tests normally run on GitHub-hosted Windows runners (and can be run locally, which
opens real windows and kills/replaces running Agent Redactor processes — the harness
backs up and restores `%APPDATA%`/`%LOCALAPPDATA%` and kills existing
`AgentRedactorUI.exe`/`agentredactor.exe`). Windows UIA only sees windows on the
interactive input desktop, so separate Windows virtual desktops do NOT isolate GUI
tests from a user's screen (use GitHub CI, a VM, or Windows Sandbox instead). Env
overrides: `AGENTREDACTOR_GUI_EXE` (GUI exe path), `AGENTREDACTOR_FLAUI_HELPER`
(helper exe path — run helper from a normal Medium-integrity folder, not a
low-integrity-labelled build dir), and `AGENTREDACTOR_GUI_NO_FOREGROUND=1` (makes
FlaUI `PrepareWindow`/`BringToForeground`/`MaximizeWindow` skip foreground
activation/maximization). New feature E2E tests live in
`tests/gui/test_gui_rule_packages_ui.py`.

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
- `tests/gui/test_gui_rule_packages_ui.py` — top-tab shell navigation incl. Settings without Back, built-in package toggle + local dry-run Test rules panel, allowlist add + dry-run suppression.
- `tests/gui/test_gui_pii_controls.py` — toggles PII types through the AI Detection tab grid and asserts person/email/disabled/toggle behaviour.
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
- Localization uses `.resw` files under `Strings\`. In MRT PRI files, dotted `.resw` names like `Foo.Content` become a subtree `Foo` with child `Content`; `LocString` (`ResourceLoader.GetString`) needs the SLASH path (`LS(L"Foo/Content")`, `LS(L"HomePage_Regex_Placeholder/PlaceholderText")`). Passing the dotted form (`Foo.Content`) resolves empty and hides `ContentDialog` primary buttons (or blanks labels/placeholders). Plain non-dotted keys (`Rules_*`) work directly. `EnablePriGenTooling` and `EnableCoreMrtTooling` are disabled in the `.vcxproj` because the BuildTools edition does not include the AppxPackage MSBuild targets; `build.ps1` and `buildquick.ps1` generate the PRI files manually with `makepri.exe`.
- The build scripts configure `makepri.exe` with default qualifiers for all supported
  languages so every translation is included in the generated `resources.pri`.
- At runtime the app applies the saved language by setting the MRT `ResourceContext` `Language` qualifier (`Windows.ApplicationModel.Resources.Core.ResourceManager.Current.DefaultContext().QualifierValues()["Language"]`); this is the supported mechanism for unpackaged desktop apps. `PrimaryLanguageOverride` is also attempted but may be ignored on unpackaged apps.
- Supported languages are declared once in `../core/include/constants.h` (`SUPPORTED_LANGUAGES`).
  See `docs/languages.md` for the full list, RTL/LTR direction, and script families.
  The Settings language `ComboBox` and the tray Language submenu are built dynamically
  from this list, so adding a new language only requires a new `Strings/<tag>/Resources.resw`
  file, a matching `packaging/AgentRedactor.<tag>.wxl`, and an entry in `SUPPORTED_LANGUAGES`.
- The tray Language submenu shows a checkmark next to the active language and automatically restarts the app when a different language is selected.
- In-session language changes run through `AppState::SetLanguage` -> `MainWindow::ReloadLocalization` (posted at `DispatcherQueuePriority::Low` with a `try/catch` guard). `LocString` resolves via `ResourceManager::Current().MainResourceMap.GetValue(key, freshResourceContext)` on a fresh `ResourceContext` with `Language` explicitly set to `GetCurrentLanguage()`, and `GetCurrentLanguage()` returns `PrimaryLanguageOverride()` first — do NOT revert to `ResourceLoader::GetForViewIndependentUse()` (its internal cached context lags `SetGlobalQualifierValue` and causes partially stale labels until tab switch) or to `DefaultContext` language tag alone (which also lags for `i18n` label lookup). `RulesPage::LocalizeStaticUI()` must call BOTH `RenderPackageList()` and `LoadPackageDetail()` so package detail headers and rule rows (`RenderRuleRows` labels/placeholders/options) re-localize immediately on in-session language switch — without the `LoadPackageDetail()` call only the left list and static labels updated, leaving detail labels in the previous language until tab switch. `SettingsPage`'s `ComboLanguage.Items` are built once and must never be cleared/replaced during localization: native names are locale-invariant, `LocalizeStaticUI` only updates item 0's text and leaves `SelectedItem` untouched (`Items().Clear()` during dropdown close/selection commit throws a stowed `0xc000027b` / `0x8000ffff` inside `Microsoft.UI.Xaml.dll` after `ReloadLocalization` returns).
- Right-to-left (RTL) layout is supported for Arabic (`ar-SA`), Hebrew (`he-IL`), and Urdu (`ur-PK`). RTL is applied via `ApplyCurrentFlowDirection` (driven by `IsCurrentLanguageRtl()` / `GetCurrentLanguage()`), which sets `FlowDirection="RightToLeft"` on `MainWindow` `RootGrid()`, `frame_`, the active page, and `HomePage` shell containers. Every page's `LocalizeStaticUI()` (including embedded `RulesPage` and `SettingsPage` hosted inside `HomePage`) must call `ApplyCurrentFlowDirection(*this)` at its start: `RulesPage` and `SettingsPage` set a local `FlowDirection` in their constructors, so without refreshing it in `LocalizeStaticUI()` in-session LTR↔RTL switches leave embedded pages in the old direction while the outer shell flips. Use `Grid.ColumnSpacing`/`RowSpacing` rather than asymmetric left/right `Margin`s on multi-column cards (physical margins do not mirror — e.g. the package list card and `PackageActionFooter` 2×2 grid), apply `ApplyCurrentFlowDirection(dlg)` to every `ContentDialog` (and keep it on `RootGrid` so popups/tooltips inherit it), and pin LTR-only inputs (`RegexTextBox_*`, non-keyword `NewRuleValueBox`/`AllowNewValueBox`/`AllowValue_*` via `FlowDirection(LeftToRight)` + `TextAlignment(Left)`, and Proxy `PortBox`/URL stack/`UrlBox` in XAML) to LeftToRight so bidi reordering does not scramble regex syntax. Collapsed disclosure text arrows must use `\u25C0` (`◀`) instead of `\u25B6` (`▶`) when `IsCurrentLanguageRtl()` is true. `Tab_Test`/`Test_ModeRules`/`Test_ModeModel`/`Test_ModeAll`, `Common_Saved`, `Rules_CopySuffix`, and `Rules_PackageDescriptionLabel` are real `.resw` keys — do not hardcode English `Test`/`Rules only`/`Saved` strings.
- To regenerate all `.resw` and `.wxl` files (including the existing German file), run:
  ```powershell
  python windows/generate_localizations.py
  ```
- A helper script, `windows/generate_new_languages.py`, can translate the English `.resw` strings into new languages using Google Translate via `deep-translator`. It is intended for bootstrapping translations and should be reviewed by native speakers before release.
