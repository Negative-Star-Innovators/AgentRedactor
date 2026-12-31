# Agent Redactor CLI

The Agent Redactor engine binary doubles as a command-line interface. On
Windows it ships as `agentredactor.exe` next to the GUI (the Microsoft Store
package also registers an `agentredactor` AppExecutionAlias); on Linux the
installer symlinks `agentredactor` into `~/.local/bin`, and AppImage
invocations are forwarded to the same binary; on macOS it ships inside
`AgentRedactor.app` at `Contents/Resources/agentredactor`.

Every command talks to the *running* engine over its localhost control API, so
the CLI and the GUI always agree on state — use either, interchangeably.

- Output goes to the console, or UTF-8 to stdout when piped (script-friendly).
- Exit codes: `0` success, `1` runtime error, `2` usage error.
- `agentredactor help` prints the built-in reference; it is always in sync
  with the binary you have installed.
- Quote regex patterns containing `{ } [ ]` etc. so the shell does not expand
  them — bash: single quotes, PowerShell/cmd: double quotes, e.g.
  `agentredactor rules add "Custom rules" regex 'sk-[a-zA-Z0-9]{20,}'`.

## Commands

### Overview

```text
agentredactor status            engine + profile overview (ungated)
agentredactor languages         list supported UI language codes (ungated)
agentredactor download-model    download the AI model weights (first run; shows progress)
```

On Linux, `status` additionally checks the update feed and prints an
"update available" line when a newer release exists.

### Settings and profiles

```text
agentredactor get <key> [--profile P]          read a setting
agentredactor set <key> <value> [--profile P]  change a setting
agentredactor profiles list                    list profiles (with request/redaction stats)
agentredactor profiles add <alias> [--port N] [--upstream-url U] [--api-key K]
agentredactor profiles delete <id>
```

- `--profile P` selects a profile by list number, id, or alias (optional when
  only one profile exists).
- Without `--port`, `profiles add` picks the first free port from 8080 and
  prints the created profile's id.
- `profiles delete` accepts only the profile id (never an alias or list
  number) and refuses to delete the last profile.

Global keys: `start-on-boot`, `logging`, `show-sensitive`, `app-language`.

Profile keys: `alias`, `upstream-url`, `api-key`, `port`,
`confidence-threshold` (0..1), `use-ai-model`.

`app-language` must be an exact supported BCP-47 tag — the values are what
`agentredactor languages` prints (`en`, `de`, `zh-CN`, …); a partial tag like
`zh` is rejected.

### Rule packages and allowlist

Rules live in **packages** in one shared library. Package **enable/disable**
and individual rule **enable/disable** are **per-profile** (for the profile
you pass with `--profile` or the single selected profile). Rule text,
pattern, label (`name`), and flags belong to the package definition and are
shared by every profile using that package.

Official (built-in) packages are bundled with the app and **read-only**:
their names, descriptions, and rule values/names/flags/validators cannot be
edited, added to, removed from, or renamed. Their rules can still be toggled
per profile, whole packages can be enabled/disabled per profile, and official
packages can be **deleted from your library** and later **restored locally**
(no network needed). App updates refresh official rules from the app binary
and never re-create official packages you deleted.

The four bundled official packages (all four are added to the library on a
fresh install):

- `Cloud, AI & Developer Keys` (17 API-key/token rules) and
  `Private Keys, Credentials & Connections` (8 rules) and
  `Financial Cards & IBAN` (4 rules): enabled by default on **new** profiles
  and fresh installs (note `password-token-assignment` inside the Private Keys
  pack is itself disabled by default and can be enabled per profile).
- `Government & National IDs` (8 national-ID rules): disabled by default on
  profiles — turn on the package and the specific country rules you need.

`Custom rules` is a custom package: blank and enabled on new installs. When
upgrading from an older version, existing regexes and keywords move into
`Custom rules` (deduplicated into single rows), and each upgraded profile
keeps its previous enabled/disabled rules — rules from another profile start
off for this profile and can be enabled individually. Custom packages are
fully editable, exportable/importable, and never modified by app updates.

```text
agentredactor packages list [--profile P]
agentredactor packages show <package> [--profile P]
agentredactor packages create <name> [--description D] [--profile P] [--no-enable]
agentredactor packages rename <package> <newName>          # custom only
agentredactor packages delete <package>                    # custom or official
agentredactor packages enable | disable <package> [--profile P]
agentredactor packages builtin                             # official catalog (added/available)
agentredactor packages restore <package> [--profile P] [--no-enable]
agentredactor packages export <package> <file.arpkg.json> [--force]
agentredactor packages import <file.arpkg.json> [--profile P] [--no-enable]
                      [--on-conflict rename|replace|skip]

agentredactor rules list <package> [--profile P]
agentredactor rules add <package> <regex|keyword> <value>   # custom packages only
                    [--name N] [--ignore-case] [--case-sensitive] [--whole-word]
                    [--group N] [--validator NAME] [--disabled]
agentredactor rules remove <package> <ruleId|name|value>    # custom only
agentredactor rules enable | disable <package> <ruleId|name|value> [--profile P]

agentredactor pii-types list [--profile P]
agentredactor pii-types enable | disable <type> [--profile P]
```

- `<package>` selector: package `id` (preferred for scripts) or its unique
  name. Custom package names are unique across the library.
- `<ruleId|name|value>` selector: rule `id`, else unique `name` in the package,
  else unique `value`. Ambiguous names print the matching rule IDs to use.
- **Rule `enable`/`disable`:** always sets the rule's enabled state for the
  selected profile (`--profile P`, or the only profile). It works on both
  official and custom packages and does not change official rule defaults.
- **Deleting and restoring official packages:** `packages delete <pkg>` removes
  an official package from your library and from every profile's
  `enabled_package_ids`; it stays deleted across restarts and app updates.
  `packages builtin` lists all four bundled official packages and whether each
  is `added` or `available` (bundled in the app but deleted from your library).
  `packages restore <pkg>` adds a deleted official package back to the library
  without enabling it on any profile; adding `--profile P` also enables it on
  that profile (unless `--no-enable` is passed). GUI has the matching
  **Add built-in packages** button with preview and an *Enable for current
  profile* option.
- **Editing read-only official content:** attempts to rename an official
  package, edit its description, or add/edit/delete rules inside one fail with
  `official package is read-only — duplicate as custom package to edit`. Use
  **Duplicate as custom package** (`packages create` / GUI Duplicate button)
  to make a fully editable copy, or export and edit/import it. Importing an
  exported official `.arpkg.json` creates a new editable **custom** package
  (with a fresh UUID and plain root labels), never modifies the official pack,
  and `--on-conflict replace` is rejected for official IDs.
- **Case in regexes:** new regexes are case-sensitive by default. Start a regex
  with `(?i)` — or pass `--ignore-case` to `rules add` — to make it
  case-insensitive (e.g. `'(?i)sk-[a-z0-9]{20,}'`). Only a leading `(?i)` is
  supported. Legacy regexes migrated from older versions get `(?i)` so their
  matching does not change. Keyword rules use `case_sensitive` (default on
  unless `--ignore-case`) and optional `--whole-word`.
- **Capture groups and validators (advanced):** `--group N` redacts only the
  Nth `( )` capture group (`0` = whole match, default) so surrounding labels
  like `api_key=` stay visible. `--validator NAME` adds a checksum check on
  regex matches (`--group 1` recommended). Valid names: `luhn` (payment
  cards), `iban` (IBAN mod-97), `br-cpf` (Brazil CPF), `fr-nir` (France
  NIR/INSEE), `it-codice-fiscale` (Italy Codice Fiscale), `kr-rrn` (South
  Korea RRN), `cn-resident-id` (China resident ID), and `de-svnr` (Germany
  SVNR, per §2(6) VKVV). Validators apply only to `regex` rules and are not
  editable in GUI forms. Both `--group` and `--validator` round-trip in
  `.arpkg.json` files. Regexes that can match an empty string are rejected.
- **Duplicates:** exact duplicate rules within one package (same type, value,
  and flags) are rejected on add/import. Different packages may contain the
  same rule — the engine deduplicates matches so a value is redacted once.
- **Package export/import format:** `.arpkg.json` is plain JSON with
  `format: "agent-redactor-ruleset"`, `format_version: 1`, package metadata,
  and `rules`. Official packages use an `i18n` map of locale labels
  (`{"name": ..., "description": ..., "default": true}` on the fallback
  `en` entry; non-default entries omit `default` or have no `default` flag,
  and root `name`/`description` are omitted). Simple custom packages omit
  `i18n` and use root `name`/`description`. Import is atomic (nothing imported
  if validation fails) and always creates an editable **custom** package.
  On custom-ID conflict `rename` (default) imports a new copy with a new ID
  and deduplicated name, `replace` replaces an existing custom package with
  that ID, and `skip` does nothing. `export` refuses to overwrite an existing
  file unless `--force` is passed.

```text
agentredactor allowlist list [--profile P]
agentredactor allowlist add <text> [--regex] [--ignore-case] [--case-sensitive]
                    [--whole-word] [--substring] [--name N] [--yes] [--profile P]
agentredactor allowlist remove <id|n|value> [--ignore-case] [--profile P]
agentredactor allowlist enable | disable [--profile P]
```

- Allowlist is **per-profile**: matching values are **not redacted**, even
  when the AI model or a rule matches them. `allowlist enable|disable` toggles
  the profile's master allowlist switch without deleting entries.
- Allowlist entries have their own `enabled` flag, editable in the GUI.
  Keyword allow entries default to `case_sensitive: false` and
  `whole_word: true`; regex allow entries use leading `(?i)` for case-insensitive
  matching and match whole regex spans.
- An allowlist match suppresses any overlapping redaction candidate span —
  e.g. allowlisting `mycompany.com` also spares `name@mycompany.com` inside it.
- Very broad allow entries (like single-character keywords) require `--yes`
  to confirm non-interactively. Allow regexes that match empty strings are
  rejected.

`pii-types` deals in single PII types only (no categories): `account_number`,
`private_address`, `private_date`, `private_email`, `private_person`,
`private_phone`, `private_url`, `secret`.

**Legacy CLI commands removed:** `agentredactor regex ...` and
`agentredactor keywords ...` are retired. Running them changes nothing and
exits with code `2`, printing the replacement `rules`/`packages` syntax.

### Prompt notice (profile-scoped)

```text
agentredactor prompt enable | disable [--profile P | --all]
agentredactor prompt get [--profile P]
agentredactor prompt set (<text> | --file <path>) [--profile P | --all]
agentredactor prompt reset [--profile P | --all]
```

- Enabled by default on every profile (including existing profiles after upgrade).
- The proxy appends the prompt to the system field **after** redaction, so
  keywords/regex/PII rules never mask words inside the notice. It is appended
  at the end (preserving the client's original system prefix and cache
  blocks). Supported targets: OpenAI Chat Completions (`system` or
  `developer` message), Anthropic Messages (`system` string or text
  blocks), OpenAI Responses (`instructions`).
- Built-in default explains placeholders, tells the model to copy them
  exactly in text and tool/function arguments, warns that tool outputs are
  masked the same way, and tells it how to report a task genuinely blocked
  by masking. It only mentions the masking/instructions if the user asks
  or when blocked. The injected prompt text is always English.
- `prompt get` prints the **effective** prompt (your custom prompt, or the
  built-in default when no custom prompt is stored).
- `prompt set` stores the exact text you give it as a full replacement
  (including any header/label, which you can keep, change, or remove).
  Inline `<text>` and `--file <path>` are mutually exclusive; `--file -`
  reads UTF-8 from stdin, and a leading UTF-8 BOM is stripped. Prompt text
  must be non-empty (max 64 KiB). Saving the prompt-only update applies on
  the next request without restarting proxy listeners.
- `prompt reset` clears the custom text so the profile follows the built-in
  default (useful after default updates, and `prompt enable` turns it on
  again without touching custom text).
- `--all` applies `enable`, `disable`, `set`, or `reset` to every profile in
  one command (one password/Hello consent per CLI invocation). `--all` and
  `--profile` are mutually exclusive. **`set --all` and `reset --all`
  overwrite custom prompts on every profile** — use per-profile `--profile`
  when you only mean one profile.

### Security

```text
agentredactor password enable
agentredactor password disable
```

- **Windows:** enables/disables Windows Hello protection. With protection on,
  every read/write command demands a fresh Hello consent (`status` and `help`
  stay open).
- **Linux:** enables/disables a typed master password. With protection on,
  every read/write command prompts for it (`status` and `help` stay open).

### Maintenance (Linux only)

```text
agentredactor update             check for and install AppImage updates
agentredactor uninstall [--yes]  remove Agent Redactor, settings, icons, and the AppImage
```

`update` swaps the AppImage for the latest release on its update channel;
restart to apply (`systemctl --user restart agentredactor` on headless
installs). `uninstall` asks for confirmation unless `--yes` is given.

## Scripting examples

```bash
# Is the engine up? (on Linux this also reports when an update is available)
agentredactor status

# Add a keyword to Custom rules (enabled on the default profile) from a script
agentredactor rules add "Custom rules" keyword "internal-codename" --ignore-case

# Or create a named package and enable it for a profile
agentredactor packages create "Acme project" --profile 1
agentredactor rules add "Acme project" keyword "Project Nightingale" --whole-word

# Turn off phone-number redaction on the default profile
agentredactor pii-types disable private_phone

# Headless server: point a new agent profile at OpenRouter
agentredactor profiles add openrouter \
  --upstream-url https://openrouter.ai/api/v1 --api-key sk-or-...

# Review the result
agentredactor profiles list

# Edit a profile's prompt notice from a UTF-8 file and later reset to default
agentredactor prompt set --file my_notice.txt --profile openrouter
agentredactor prompt reset --profile openrouter
```

## Notes

- There is deliberately no `engine run` / `engine stop`: engine lifecycle
  belongs to the GUI (or the systemd user service on headless Linux).
- On Linux the model weights download automatically on first engine start;
  `download-model` exists so a fresh headless install can bootstrap without
  waiting (`install.sh` already runs it for you).
