# Settings migration & self-release upgrade tests

Headless tests for the settings schema and the Velopack self-release update
channel. Unlike `tests/gui/`, these do **not** need an interactive desktop —
they drive the exe's `--selftest-migrate-settings` hook (and, for the upgrade
E2E, the update-manager test hooks), which runs before any WinUI startup.

## What each test covers

### `test_settings_migration.py`

Runs `<exe> --selftest-migrate-settings` with `AGENTREDACTOR_CONFIG_DIR`
pointing at a temp dir seeded with a fixture `settings.json`, then asserts on
exit code, the `SETTINGS_MIGRATION_OK` stdout marker, and the resulting file:

- **v1 fixtures** (`fixtures/settings/v1_*.json` + matching `.expected.json`):
  an unversioned (schema v1) file is migrated to the current schema —
  `settings_version == 3`, `verbose_logging` renamed to `logging_enabled`,
  every other key preserved. Compared against the fixture's `.expected.json`.
- **v2 fixtures** (`fixtures/settings/v2_*.json` + matching `.expected.json`): a v2 file
  is migrated to schema v3 (`settings_version == 3` and `prompt_enabled` added to
  profiles that lacked it).
- **v3 fixture** (`fixtures/settings/v3_defaults.json`): a current-schema file
  (a snapshot of the defaults exactly as the app writes them) must be left
  **byte-identical** — the app must not rewrite it.
- **Corrupt JSON**: a truncated file is backed up to
  `settings.json.corrupt-<timestamp>.bak` (content verified) and replaced with
  fresh, valid, schema-current default settings; exit code stays 0.
- **Wrong types**: valid JSON with wrong-typed values
  (`"start_on_boot": "yes"`) must not crash the process. Note the app only
  fills in *missing* keys — it does not re-type existing ones — so the bogus
  value is preserved; the test asserts exit 0, valid JSON, stamped
  `settings_version`, and defaults applied for missing keys.
- **Locked settings**: `--selftest-locked-settings` creates a profile with an
  API key, keywords, and regexes; enables protection; locks; saves global
  settings; unlocks; and restarts. It verifies the protected on-disk fields
  remain non-empty and every value and entry flag survives.

The exe is resolved from `AGENTREDACTOR_EXE`, falling back to
`windows/build/x64/Release/AgentRedactorUI.exe`. The module skips with a
clear message when no exe is found. Run it with:

```powershell
cd tests
pytest -v migration/test_settings_migration.py
# or against a specific build:
$env:AGENTREDACTOR_EXE = "C:\path\to\AgentRedactorUI.exe"
pytest -v migration/test_settings_migration.py
```

### `test_selfrelease_install.py` (marker: `install`)

The fresh-install E2E for the self-release channel:

1. Silent-installs the build under test (`*-Setup.exe --silent`).
2. Verifies the Velopack layout under `%LOCALAPPDATA%\AgentRedactor\`
   (`Update.exe` at the root, app under `current\`).
3. Asserts the installed exe's file version (`AGENTREDACTOR_EXPECT_VERSION`)
   and PE machine type (`AGENTREDACTOR_EXPECT_MACHINE`: `AMD64` / `ARM64`) —
   the latter guards against packing the wrong arch into a channel.
4. Runs `--selftest-migrate-settings` on the *installed* exe against an
   isolated config dir.
5. With `AGENTREDACTOR_FEED_DIR` pointing at this build's vpk output (set in
   CI, together with `AGENTREDACTOR_CHANNEL`): serves that feed over localhost
   HTTP, launches the installed app with `AGENTREDACTOR_UPDATE_FEED` pointed
   at it, and requires the lifecycle log to show `[UpdateManager] Up to date`
   (same version, so nothing downloads). This exercises the NEW build's own
   fetch/parse/compare path — the upgrade E2E cannot, since there the
   *previous* release's updater does all the work, so a broken updater in a
   new build would otherwise only surface at the next release.
6. With `AGENTREDACTOR_MODEL_SMOKE=1` (set in CI): launches the installed app
   and asserts the first-run model download really starts fetching from R2 —
   `.partial`/`.partN` files must appear and grow under
   `<install root>\models\` within 3 minutes. The app is then killed; the
   full 1.6 GB download is NOT completed in CI.
7. Uninstalls again (`Update.exe uninstall`) unless
   `AGENTREDACTOR_KEEP_INSTALL=1`.

It is **opt-in** and skipped unless `AGENTREDACTOR_INSTALL_TEST=1`:

```powershell
$env:AGENTREDACTOR_INSTALL_TEST = "1"
$env:AGENTREDACTOR_SETUP = "...\windows\build\velopack\AgentRedactor-win-Setup.exe"
$env:AGENTREDACTOR_EXPECT_VERSION = "1.1.0"   # optional
$env:AGENTREDACTOR_EXPECT_MACHINE = "AMD64"   # optional; ARM64 for the arm64 build
cd tests
pytest -v migration/test_selfrelease_install.py
```

### `test_selfrelease_upgrade.py` (marker: `upgrade`)

The full self-release upgrade E2E:

1. Silent-installs the **previous** release (`*-Setup.exe --silent`) and
   verifies the Velopack layout under `%LOCALAPPDATA%\AgentRedactor\`
   (`Update.exe` at the root, app under `current\`).
2. Seeds a profile with an API key, multiple keywords and regexes (including
   entry flags), statistics, and global settings in a temp config dir. Runs the
   upgrade once without protection and once with password protection enabled.
3. Serves `AGENTREDACTOR_FEED_DIR` (the vNext `vpk pack` output:
   `releases.<channel>.json` + `*-full.nupkg`) over `python -m http.server` on an
   ephemeral localhost port — the feed override requires HTTP/HTTPS. The
   channel is `win` (x64) by default; set `AGENTREDACTOR_CHANNEL=win-arm64`
   for the ARM64 leg (feed file `releases.win-arm64.json`, vpk output in
   `build/velopack-arm64`).
4. Launches the installed app with `AGENTREDACTOR_UPDATE_FEED=http://127.0.0.1:<port>`
   and `AGENTREDACTOR_UPDATE_AUTOAPPLY=1` (apply + restart without prompting).
5. Polls (up to 5 min) until `current\AgentRedactorUI.exe`'s file version
   equals the expected vNext version.
6. Uses the control API to verify the profile, sensitive values, entry flags,
   and statistics. The protected case also unlocks, locks, saves a global
   setting while locked, and unlocks again before checking all fields.
7. Runs `--selftest-migrate-settings` on the upgraded install and asserts the
   seeded settings survived (`settings_version == 3`, values preserved, no
   `verbose_logging`).

It is **opt-in** and skipped unless `AGENTREDACTOR_UPGRADE_TEST=1`:

```powershell
$env:AGENTREDACTOR_UPGRADE_TEST = "1"
$env:AGENTREDACTOR_PREV_SETUP = "C:\dl\AgentRedactor-win-Setup.exe"     # previous release
$env:AGENTREDACTOR_FEED_DIR = "...\windows\build\velopack"        # vNext vpk output
$env:AGENTREDACTOR_CHANNEL = "win"          # optional; win-arm64 for the ARM64 leg
$env:AGENTREDACTOR_EXPECT_VERSION = "1.1.0"   # optional; default = newest in feed
cd tests
pytest -v migration/test_selfrelease_upgrade.py
```

Caveats for local runs:

- The test installs into `%LOCALAPPDATA%\AgentRedactor` and kills app
  processes running from there — don't run it on a machine where you use the
  self-release install for real. It does not uninstall afterwards.
- The env-var contract (`PREV_SETUP` path + `FEED_DIR` folder) is deliberately
  source-agnostic, so CI can point it at artifacts downloaded from GitHub
  releases just as well as at local build output.
- The previous version's app may start its first-run model download in the
  background (~1.6 GB); it does not block the update path, but on a metered
  connection cancel the test after the upgrade completes.

## Adding a settings fixture when the schema changes

Follow `windows/AGENTS.md`, section **"Changing the settings schema"**:

1. Bump `SETTINGS_SCHEMA_VERSION` and add the `MigrateNToN+1` step.
2. Add a pre-migration `settings.json` fixture here as
   `fixtures/settings/v<N>_<short_description>.json`, plus its expected
   post-migration form as `v<N>_<short_description>.expected.json`. The
   parametrized test in `test_settings_migration.py` picks up every
   `v1_*`/`v<N>_*` pair automatically.
3. Refresh the current-defaults snapshot (`v3_defaults.json`, renamed to the
   new schema version) — `scripts/new-release.ps1` regenerates a per-version
   snapshot (`v<Version>.json`) automatically when a Release exe is present.

Fixtures are plain JSON; comparisons are semantic (parsed), except the
current-schema fixture which is also compared byte-for-byte.

## CI wiring

- `release-selfrelease.yml` builds and tests final-version candidates on
  `main`, runs dry-runs on PRs and manual dispatches, and promotes an existing
  successful candidate on version tags or when `publish` is checked. Per arch,
  the `build` job runs `test_settings_migration.py` against the just-built
  self-release exe, then the fresh-install E2E (`test_selfrelease_install.py`
  on this build's Setup.exe, including the first-run model-download smoke
  test), then both upgrade E2E cases — the previous Setup.exe comes from the
  **live R2 channel** (`/updates/<channel>/*-Setup.exe`), not from GitHub
  releases. On `main` candidates and dry-run dispatches, the FlaUI GUI suite
  (`tests-gui.yml`, shared with `tests.yml`) also runs against the SelfRelease
  binaries on both arches. A candidate is promotable only after the entire
  run succeeds. The upgrade E2E skips with a warning when the channel has no
  live release yet. On PRs the build is stamped one patch above the live
  version (synthetic, never published) so the upgrade E2E runs there too;
  when version.txt in the PR is already ahead of live, that version is used
  as-is.
- After a real publish, the `verify-live` job runs the public one-line
  installer (`irm .../install.ps1 | iex`) on fresh x64 and ARM64 runners and
  asserts the installed app matches the live feed. On PRs it runs against the
  currently-live release (canary for `install.ps1` itself).
- `tests.yml` runs `test_settings_migration.py` against the
  `AgentRedactor-release-bin` (Store-channel) artifact, since the migration
  hook exists in both channels.
