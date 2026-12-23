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
  `agentredactor regex add 'sk-[a-zA-Z0-9]{20,}'`.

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

### Redaction lists (profile-scoped)

```text
agentredactor regex list [--profile P]
agentredactor regex add <pattern> [--profile P]
agentredactor regex remove <n|pattern> [--profile P]
agentredactor keywords list [--profile P]
agentredactor keywords add <text> [--ignore-case] [--profile P]
agentredactor keywords remove <n|text> [--ignore-case] [--profile P]
agentredactor pii-types list [--profile P]
agentredactor pii-types enable | disable <type> [--profile P]
```

- `pii-types` deals in single PII types only (no categories): `account_number`,
  `private_address`, `private_date`, `private_email`, `private_person`,
  `private_phone`, `private_url`, `secret`.
- Duplicates are rejected on add: a keyword is a duplicate when both text and
  case-sensitivity match; a regex when the normalized pattern matches
  (`{,5}` == `{0,5}`).
- `keywords remove <text>` selects a case-insensitive entry with
  `--ignore-case`; without it, the first case-sensitive match, falling back to
  an ignore-case entry.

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

# Add a keyword from a script; a duplicate is rejected with a clear message
agentredactor keywords add "internal-codename" --ignore-case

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
