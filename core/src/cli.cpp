// OS-agnostic CLI command implementation. See cli.h for the design notes.
#include "cli.h"
#include "utils.h"
#include "constants.h"
#include "api_key_profile.h"

#include <chrono>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <iomanip>
#include <thread>

#if defined(__linux__)
#include <sys/stat.h>
#include <sys/utsname.h>
#endif

using namespace AgentRedactor;

namespace {

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

std::wstring WideLower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring Trim(const std::wstring& s) {
    size_t b = s.find_first_not_of(L" \t\r\n");
    if (b == std::wstring::npos) return L"";
    size_t e = s.find_last_not_of(L" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::wstring JStr(const json& j, const char* key) {
    if (j.contains(key) && j.at(key).is_string()) return Utils::Utf8ToWide(j.at(key).get<std::string>());
    return L"";
}

std::wstring BoolStr(bool b) { return b ? L"true" : L"false"; }

bool ParseBool(const std::wstring& s, bool& out) {
    std::wstring v = WideLower(Trim(s));
    if (v == L"true" || v == L"1" || v == L"on" || v == L"yes") { out = true; return true; }
    if (v == L"false" || v == L"0" || v == L"off" || v == L"no") { out = false; return true; }
    return false;
}

bool IsInteger(const std::wstring& s) {
    if (s.empty()) return false;
    for (wchar_t c : s) if (!std::iswdigit(c)) return false;
    return true;
}

std::wstring FormatFloat(float f) {
    std::wostringstream oss;
    oss << f;
    return oss.str();
}

// Mirrors the GUI's upstream URL validation: non-empty, http(s) scheme, and a
// real host. Returns the error message (labelled for the input's name), or an
// empty string when valid.
std::wstring ValidateUpstreamUrl(const std::wstring& raw, const std::wstring& label) {
    std::wstring url = Trim(raw);
    if (url.empty()) return label + L" must not be empty";
    std::wstring lowerUrl = WideLower(url);
    if (!Utils::StartsWith(lowerUrl, L"http://") && !Utils::StartsWith(lowerUrl, L"https://")) {
        return label + L" must start with http:// or https://";
    }
    size_t schemeEnd = lowerUrl.find(L"://");
    size_t hostStart = schemeEnd + 3;
    size_t hostEnd = lowerUrl.find_first_of(L"/?", hostStart);
    if (hostEnd == std::wstring::npos) hostEnd = lowerUrl.size();
    if (lowerUrl.substr(hostStart, hostEnd - hostStart).empty()) {
        return label + L" has no host";
    }
    return L"";
}

// ---------------------------------------------------------------------------
// Version + update-feed helpers (used by `status` and `update`)
// ---------------------------------------------------------------------------

#if defined(__linux__)
// "1.2.13" -> {1,2,13}; anything unparsable -> valid=false.
struct SemVersion { int parts[3] = {0, 0, 0}; bool valid = false; };

SemVersion ParseSemVersion(const std::wstring& text) {
    SemVersion v;
    std::wistringstream ss(text);
    std::wstring part;
    int i = 0;
    while (i < 3 && std::getline(ss, part, L'.') && IsInteger(part)) {
        v.parts[i++] = std::stoi(part);
    }
    v.valid = (i == 3);
    return v;
}

std::wstring SemVersionStr(const SemVersion& v) {
    return std::to_wstring(v.parts[0]) + L"." + std::to_wstring(v.parts[1]) + L"." + std::to_wstring(v.parts[2]);
}

int CompareSemVersion(const SemVersion& a, const SemVersion& b) {
    for (int i = 0; i < 3; ++i) {
        if (a.parts[i] != b.parts[i]) return a.parts[i] < b.parts[i] ? -1 : 1;
    }
    return 0;
}

// Latest version advertised by a Velopack channel feed; valid=false on any
// failure (offline, unreadable feed, no parseable asset versions). One-shot
// fetch, no caching - `status` calls this on demand.
SemVersion FeedLatestVersion(const std::wstring& channel) {
    SemVersion latest;
    std::string body;
    const std::wstring url = L"https://api.agentredactor.negativestarinnovators.com/updates/"
        + channel + L"/releases." + channel + L".json";
    if (!Utils::HttpGetString(url, body)) return latest;
    try {
        const json feed = json::parse(body);
        for (const auto& asset : feed.at("Assets")) {
            SemVersion v = ParseSemVersion(Utils::Utf8ToWide(asset.value("Version", std::string())));
            if (v.valid && (!latest.valid || CompareSemVersion(v, latest) > 0)) latest = v;
        }
    } catch (...) {
    }
    return latest;
}

// Velopack channel + fixed AppImage file name for the running CPU; empty
// channel = unsupported architecture.
std::wstring AppImageChannel(std::wstring& fileNameOut) {
    struct utsname uts {};
    if (uname(&uts) != 0) return L"";
    const std::string machine = uts.machine;
    if (machine == "x86_64" || machine == "amd64") {
        fileNameOut = L"AgentRedactor.AppImage";
        return L"linux";
    }
    if (machine == "aarch64" || machine == "arm64") {
        fileNameOut = L"AgentRedactor-linux-arm64.AppImage";
        return L"linux-arm64";
    }
    return L"";
}
#endif // _WIN32

// ---------------------------------------------------------------------------
// Invocation context
// ---------------------------------------------------------------------------

struct CliOptions {
    std::vector<std::wstring> positional;
    std::optional<std::wstring> profile;
    std::optional<std::wstring> port;        // profiles add --port
    std::optional<std::wstring> upstreamUrl; // profiles add --upstream-url
    std::optional<std::wstring> apiKey;      // profiles add --api-key
    std::optional<std::wstring> file;        // prompt set --file
    bool ignoreCase = false;
    bool all = false;                        // prompt ... --all
    std::optional<std::wstring> name;
    std::optional<std::wstring> description;
    std::optional<std::wstring> onConflict;
    std::optional<std::wstring> group;
    std::optional<std::wstring> validator;
    bool caseSensitive = false;
    bool wholeWord = false;
    bool substring = false;
    bool regexFlag = false;
    bool disabled = false;
    bool noEnable = false;
    bool force = false;
    bool yes = false;
};

bool ParseOptions(const std::vector<std::wstring>& args, CliOptions& opts, std::wstring& error) {
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        auto flagged = [&](const std::wstring& name, std::optional<std::wstring>& out) -> int {
            // 0 = not this flag, 1 = consumed, -1 = error
            if (a == name) {
                if (i + 1 >= args.size()) { error = name + L" requires a value"; return -1; }
                out = args[++i];
                return 1;
            }
            if (a.size() > name.size() + 1 && a.compare(0, name.size() + 1, name + L"=") == 0) {
                out = a.substr(name.size() + 1);
                return 1;
            }
            return 0;
        };
        int r = flagged(L"--profile", opts.profile);
        if (r < 0) return false;
        if (r > 0) continue;
        r = flagged(L"--port", opts.port);
        if (r < 0) return false;
        if (r > 0) continue;
        r = flagged(L"--upstream-url", opts.upstreamUrl);
        if (r < 0) return false;
        if (r > 0) continue;
        r = flagged(L"--api-key", opts.apiKey);
        if (r < 0) return false;
        if (r > 0) continue;
        r = flagged(L"--file", opts.file);
        if (r < 0) return false;
        if (r > 0) continue;
        r = flagged(L"--name", opts.name);
        if (r < 0) return false;
        if (r > 0) continue;
        r = flagged(L"--description", opts.description);
        if (r < 0) return false;
        if (r > 0) continue;
        r = flagged(L"--on-conflict", opts.onConflict);
        if (r < 0) return false;
        if (r > 0) continue;
        r = flagged(L"--group", opts.group);
        if (r < 0) return false;
        if (r > 0) continue;
        r = flagged(L"--validator", opts.validator);
        if (r < 0) return false;
        if (r > 0) continue;
        if (a == L"--all") { opts.all = true; continue; }
        if (a == L"--ignore-case") { opts.ignoreCase = true; continue; }
        if (a == L"--case-sensitive") { opts.caseSensitive = true; continue; }
        if (a == L"--whole-word") { opts.wholeWord = true; continue; }
        if (a == L"--substring") { opts.substring = true; continue; }
        if (a == L"--regex") { opts.regexFlag = true; continue; }
        if (a == L"--disabled") { opts.disabled = true; continue; }
        if (a == L"--no-enable") { opts.noEnable = true; continue; }
        if (a == L"--force") { opts.force = true; continue; }
        if (a == L"--yes") { opts.yes = true; continue; }
        if (!a.empty() && a[0] == L'-' && a != L"-") {
            error = L"unknown option: " + a;
            return false;
        }
        opts.positional.push_back(a);
    }
    return true;
}

struct Ctx {
    const CliTransport& t;
    const CliConsole& c;
    CliOptions opts;

    void Print(const std::wstring& line) const { c.print(line); }
    void Error(const std::wstring& msg) const { c.print(L"error: " + msg); }

    // Every command takes a fixed number of positional arguments. Extra words
    // used to be silently ignored, which turned typos into wrong state (a
    // missing space in `profiles add meow--port 8080` swallowed the port, and
    // unquoted shell brace expansion split a regex into two arguments, storing
    // only the first). Reject extras instead. Checked before Gate() so a usage
    // error never triggers a password/Hello prompt.
    bool NoExtraArgs(size_t expected) const {
        if (opts.positional.size() <= expected) return true;
        Error(L"unexpected argument: '" + opts.positional[expected] + L"'");
        return false;
    }

    // Fetches /status; false means the engine is unreachable.
    bool EngineStatus(json& status) const {
        if (t.get(L"/status", status)) return true;
        Error(L"engine is not running (launch the Agent Redactor app to start it)");
        return false;
    }

    // Protection gate for every settings/profile command. Open when no
    // protection is enabled. With Windows Hello enabled, EVERY gated command
    // demands a fresh consent prompt right there (there is no `unlock`
    // command anymore). The consent runs IN-PROCESS via the transport (the
    // client is the active application, so the Windows dialog comes to the
    // foreground) and on success unlocks the engine session (POST /unlock),
    // exactly like the GUI after its in-process prompt. On Linux the same
    // gate is a typed master password prompt (no echo) verified through
    // POST /unlock. On macOS (interactive terminals) `consent` is wired to
    // the native Touch ID / Mac password verification over the Keychain-
    // stored secret (supportsNativeConsent). `status`/`help` stay open so
    // the CLI remains introspectable.
    bool EnsureConsent(const json& status) const {
        if (!status.value("masterPasswordEnabled", false)) return true;
        if (t.unlockWithPassword) {
            // Typed-master-password mode (Linux; macOS piped sessions).
            if (!c.readSecret) {
                Error(L"master password required (no interactive prompt available)");
                return false;
            }
            const std::wstring password = c.readSecret(L"master password: ");
            if (password.empty()) {
                Error(L"master password required");
                return false;
            }
            if (t.unlockWithPassword(password)) return true;
            Error(L"wrong master password");
            return false;
        }
        if (!status.value("helloEnabled", false) && !t.supportsNativeConsent) {
            Error(t.nativeConsentName + L" is not configured on this device");
            return false;
        }
        if (!t.consent) {
            Error(t.nativeConsentName + L" is not available on this device");
            return false;
        }
        switch (t.consent()) {
        case HelloConsentOutcome::Granted:
            return true;
        case HelloConsentOutcome::Canceled:
            Error(t.nativeConsentName + L" consent canceled");
            return false;
        case HelloConsentOutcome::RetriesExhausted:
            Error(L"too many " + t.nativeConsentName + L" attempts");
            return false;
        case HelloConsentOutcome::TimedOut:
            Error(t.nativeConsentName + L" consent timed out (no answer)");
            return false;
        case HelloConsentOutcome::Unavailable:
            Error(t.nativeConsentName + L" is not available on this device");
            return false;
        default:
            Error(t.nativeConsentName + L" consent required");
            return false;
        }
    }

    // Combined precondition used by all gated commands.
    bool Gate(json& status) const {
        if (!EngineStatus(status)) return false;
        return EnsureConsent(status);
    }

    // Resolves --profile against GET /profiles. Without --profile a single
    // configured profile is implied. On success `profile` holds the full
    // profile JSON (api_key masked - it round-trips as "unchanged" on PUT).
    bool SelectProfile(json& profile) const {
        json profiles;
        if (!t.get(L"/profiles", profiles) || !profiles.is_array()) {
            Error(L"could not read profiles from the engine");
            return false;
        }
        if (profiles.empty()) {
            Error(L"no profiles configured (create one in the GUI first)");
            return false;
        }
        if (!opts.profile) {
            if (profiles.size() == 1) { profile = profiles[0]; return true; }
            Error(L"multiple profiles configured; pass --profile <n|id|alias>");
            return false;
        }
        const std::wstring sel = *opts.profile;
        if (IsInteger(sel)) {
            size_t n = 0;
            try { n = static_cast<size_t>(std::stoul(sel)); } catch (...) { n = 0; }
            if (n >= 1 && n <= profiles.size()) { profile = profiles[n - 1]; return true; }
            Error(L"profile number out of range: " + sel);
            return false;
        }
        const std::wstring selLower = WideLower(sel);
        for (const auto& p : profiles) {
            if (WideLower(JStr(p, "id")) == selLower || WideLower(JStr(p, "alias")) == selLower) {
                profile = p;
                return true;
            }
        }
        Error(L"profile not found: " + sel);
        return false;
    }

    bool PutProfile(const json& profile) const {
        json out;
        if (t.put(L"/profiles/" + JStr(profile, "id"), profile, &out)) return true;
        Error(L"failed to update the profile");
        return false;
    }
};

// ---------------------------------------------------------------------------
// status / password / languages
// ---------------------------------------------------------------------------

int CmdStatus(const Ctx& ctx) {
    if (!ctx.NoExtraArgs(1)) return 2;
    json status;
    if (!ctx.EngineStatus(status)) return 1;

    ctx.Print(L"engine:          " + Utils::Utf8ToWide(status.value("engineVersion", std::string("?"))));
    ctx.Print(L"password enabled: " + BoolStr(status.value("masterPasswordEnabled", false) || status.value("helloEnabled", false)));
    if (status.value("modelDownloadInProgress", false)) {
        ctx.Print(L"model download:  in progress (" + std::to_wstring(status.value("modelDownloadPercent", 0)) + L"%)");
    } else if (status.value("modelDownloadFailed", false)) {
        ctx.Print(L"model download:  failed - " + Utils::Utf8ToWide(status.value("modelDownloadStatus", std::string(""))));
    } else if (status.value("modelDownloadRequired", false)) {
        ctx.Print(L"model download:  required");
    }

    // /status profiles carry only id/port/running; merge alias + stats from
    // GET /profiles when available (ungated endpoint, may still fail offline).
    json profiles;
    const bool haveProfiles = ctx.t.get(L"/profiles", profiles) && profiles.is_array();
    if (status.contains("profiles") && status["profiles"].is_array()) {
        ctx.Print(L"profiles:");
        int i = 0;
        for (const auto& sp : status["profiles"]) {
            ++i;
            const std::wstring id = JStr(sp, "id");
            std::wstring alias;
            uint64_t requests = 0, redactions = 0;
            if (haveProfiles) {
                for (const auto& p : profiles) {
                    if (JStr(p, "id") == id) {
                        alias = JStr(p, "alias");
                        if (p.contains("stats")) {
                            const auto& st = p["stats"];
                            requests = st.value("total_requests", 0ULL);
                            redactions = st.value("total_pii_detected", 0ULL)
                                       + st.value("total_regex_matches", 0ULL)
                                       + st.value("total_keyword_matches", 0ULL);
                        }
                        break;
                    }
                }
            }
            std::wstring line = L"  " + std::to_wstring(i) + L"  " + (alias.empty() ? id : alias)
                + L"  port " + std::to_wstring(sp.value("port", 0))
                + (sp.value("proxyRunning", false) ? L"  proxy running" : L"  proxy stopped")
                + L"  requests=" + std::to_wstring(requests)
                + L"  redactions=" + std::to_wstring(redactions);
            ctx.Print(line);
        }
    }
#if defined(__linux__)
    // On-demand update check (Linux): one feed fetch per `status` call, silent
    // when offline or the feed is unreadable. Windows self-updates through the
    // GUI's Velopack flow instead; the macOS engine has no updater yet.
    {
        std::wstring fileName;
        const std::wstring channel = AppImageChannel(fileName);
        if (!channel.empty()) {
            const SemVersion latest = FeedLatestVersion(channel);
            const SemVersion current = ParseSemVersion(APP_VERSION);
            if (latest.valid && current.valid && CompareSemVersion(latest, current) > 0) {
                ctx.Print(L"update available: " + SemVersionStr(latest) + L" (current "
                          + SemVersionStr(current) + L") - run 'agentredactor update'");
            }
        }
    }
#endif
    return 0;
}

int CmdLanguages(const Ctx& ctx) {
    if (!ctx.NoExtraArgs(1)) return 2;
    // One code per line, nothing else: the same list the Settings page and
    // tray menu are built from (core/include/constants.h SUPPORTED_LANGUAGES).
    for (const auto& lang : ::AgentRedactor::SUPPORTED_LANGUAGES) {
        ctx.Print(lang.tag);
    }
    return 0;
}

int CmdPassword(const Ctx& ctx) {
    if (ctx.opts.positional.size() < 2) {
        ctx.Error(L"usage: agentredactor password enable | disable");
        return 2;
    }
    const std::wstring action = WideLower(ctx.opts.positional[1]);
    if ((action == L"enable" || action == L"disable") && !ctx.NoExtraArgs(2)) return 2;
    json status;
    if (!ctx.EngineStatus(status)) return 1;

    if (action == L"enable") {
        if (status.value("masterPasswordEnabled", false)) {
            ctx.Error(ctx.t.unlockWithPassword
                ? L"master password protection is already enabled"
                : ctx.t.nativeConsentName + L" protection is already enabled");
            return 1;
        }
        if (ctx.t.unlockWithPassword) {
            // Linux: typed master password (no Windows Hello). Prompt twice.
            if (!ctx.c.readSecret) {
                ctx.Error(L"no interactive prompt available");
                return 1;
            }
            const std::wstring pw1 = ctx.c.readSecret(L"new master password: ");
            if (pw1.empty()) {
                ctx.Error(L"password must not be empty");
                return 1;
            }
            const std::wstring pw2 = ctx.c.readSecret(L"confirm master password: ");
            if (pw1 != pw2) {
                ctx.Error(L"passwords do not match");
                return 1;
            }
            if (!ctx.t.put(L"/settings/enableMasterPassword", json{{"password", Utils::WideToUtf8(pw1)}}, nullptr)) {
                ctx.Error(L"failed to enable master password protection");
                return 1;
            }
            ctx.Print(L"master password protection enabled");
            return 0;
        }
        if (ctx.t.createNativeSecret) {
            // macOS native protection: no typed password exists. A random
            // secret is generated and stored in the OS key store (Keychain,
            // gated by Touch ID / Mac password) - the same item the GUI
            // uses, so either surface can unlock what the other enabled.
            std::wstring secret, nativeError;
            if (!ctx.t.createNativeSecret(secret, nativeError)) {
                ctx.Error(nativeError);
                return 1;
            }
            if (!ctx.t.put(L"/settings/enableMasterPassword", json{{"password", Utils::WideToUtf8(secret)}}, nullptr)) {
                ctx.Error(L"failed to enable " + ctx.t.nativeConsentName + L" protection");
                return 1;
            }
            ctx.Print(ctx.t.nativeConsentName + L" protection enabled");
            return 0;
        }
        // Windows-Hello-only protection: no typed password exists. The GUI
        // asks for the consent prompt before enabling; the CLI (a headless
        // tool) enables directly - the locked session still demands the Hello
        // prompt before anything sensitive is readable.
        if (!ctx.t.put(L"/settings/enableMasterPassword", json{{"value", ""}, {"hello", true}}, nullptr)) {
            ctx.Error(L"failed to enable windows hello protection");
            return 1;
        }
        ctx.Print(L"windows hello protection enabled");
        return 0;
    }

    if (action == L"disable") {
        const std::wstring protection = ctx.t.unlockWithPassword
            ? L"master password"
            : ctx.t.nativeConsentName;
        if (!status.value("masterPasswordEnabled", false)) {
            ctx.Print(protection + L" protection is not enabled");
            return 0;
        }
        // Disabling strips ALL protection, so it demands the same fresh
        // native consent as every other gated command; the engine's disable
        // endpoint only accepts an unlocked session, and the consent above
        // unlocked it. A raw API caller cannot disable without either a
        // consent or the trusted /unlock path.
        if (!ctx.EnsureConsent(status)) return 1;
        json out;
        if (!ctx.t.put(L"/settings/disableMasterPassword", json{{"value", true}}, &out) || !out.value("ok", false)) {
            ctx.Error(L"failed to disable " + protection + L" protection");
            return 1;
        }
        if (ctx.t.deleteNativeSecret) ctx.t.deleteNativeSecret();
        ctx.Print(protection + L" protection disabled");
        return 0;
    }

    ctx.Error(L"unknown password action: " + action + L" (enable|disable)");
    return 2;
}

// ---------------------------------------------------------------------------
// get / set
// ---------------------------------------------------------------------------

struct GlobalKey {
    const wchar_t* cliName;
    const char* apiName;
    char type; // 'b' bool, 's' string, 'r' read-only bool
};

constexpr GlobalKey kGlobalKeys[] = {
    {L"start-on-boot", "startOnBoot", 'b'},
    {L"logging", "loggingEnabled", 'b'},
    {L"show-sensitive", "showSensitive", 'b'},
    {L"app-language", "appLanguage", 's'},
};

struct ProfileKey {
    const wchar_t* cliName;
    const char* jsonName;
    char type; // 'b' bool, 's' string, 'i' int, 'f' float
};

constexpr ProfileKey kProfileKeys[] = {
    {L"alias", "alias", 's'},
    {L"upstream-url", "upstream_url", 's'},
    {L"port", "port", 'i'},
    {L"confidence-threshold", "pii_confidence_threshold", 'f'},
    {L"use-ai-model", "use_openai_model", 'b'},
};

const GlobalKey* FindGlobalKey(const std::wstring& name) {
    for (const auto& k : kGlobalKeys) if (name == k.cliName) return &k;
    return nullptr;
}

const ProfileKey* FindProfileKey(const std::wstring& name) {
    for (const auto& k : kProfileKeys) if (name == k.cliName) return &k;
    return nullptr;
}

void PrintValidKeys(const Ctx& ctx) {
    ctx.Print(L"global keys:  start-on-boot, logging, show-sensitive, app-language,");
    ctx.Print(L"profile keys: alias, upstream-url, api-key, port,");
    ctx.Print(L"              confidence-threshold, use-ai-model");
}

int CmdGet(const Ctx& ctx) {
    if (ctx.opts.positional.size() < 2) {
        ctx.Error(L"usage: agentredactor get <key> [--profile <n|id|alias>]");
        return 2;
    }
    if (!ctx.NoExtraArgs(2)) return 2;
    const std::wstring key = WideLower(ctx.opts.positional[1]);

    // Every read is gated when a master password is set (the engine lock is
    // UX-level, mirroring the GUI); only status and help stay open.
    json status;
    if (!ctx.Gate(status)) return 1;

    if (key == L"api-key") {
        // Gate() above already demanded a fresh Windows Hello consent on
        // protected sessions (verifying when unlocked, unlocking + verifying
        // when locked); the engine's apikey endpoint then serves the key.
        json profile;
        if (!ctx.SelectProfile(profile)) return 1;
        json out;
        if (!ctx.t.get(L"/profiles/" + JStr(profile, "id") + L"/apikey", out)) {
            ctx.Error(L"failed to read the API key");
            return 1;
        }
        ctx.Print(Utils::Utf8ToWide(out.value("apiKey", std::string(""))));
        return 0;
    }

    if (const GlobalKey* gk = FindGlobalKey(key)) {
        json settings;
        if (!ctx.t.get(L"/settings", settings)) {
            ctx.Error(L"engine is not running (launch the Agent Redactor app to start it)");
            return 1;
        }
        const json& v = settings[gk->apiName];
        if (v.is_boolean()) ctx.Print(BoolStr(v.get<bool>()));
        else if (v.is_string()) ctx.Print(Utils::Utf8ToWide(v.get<std::string>()));
        else ctx.Print(Utils::Utf8ToWide(v.dump()));
        return 0;
    }

    if (const ProfileKey* pk = FindProfileKey(key)) {
        json profile;
        if (!ctx.SelectProfile(profile)) return 1;
        const json& v = profile[pk->jsonName];
        switch (pk->type) {
        case 'b': ctx.Print(BoolStr(v.is_boolean() && v.get<bool>())); return 0;
        case 'i': ctx.Print(std::to_wstring(v.get<int>())); return 0;
        case 'f': ctx.Print(FormatFloat(v.get<float>())); return 0;
        default: ctx.Print(JStr(profile, pk->jsonName)); return 0;
        }
    }

    ctx.Error(L"unknown key: " + key);
    PrintValidKeys(ctx);
    return 2;
}

int CmdSet(const Ctx& ctx) {
    if (ctx.opts.positional.size() < 3) {
        ctx.Error(L"usage: agentredactor set <key> <value> [--profile <n|id|alias>]");
        return 2;
    }
    if (!ctx.NoExtraArgs(3)) return 2;
    const std::wstring key = WideLower(ctx.opts.positional[1]);
    const std::wstring& value = ctx.opts.positional[2];

    json status;
    if (!ctx.Gate(status)) return 1;

    if (const GlobalKey* gk = FindGlobalKey(key)) {
        json body;
        if (gk->type == 'b') {
            bool b;
            if (!ParseBool(value, b)) { ctx.Error(L"expected a boolean (true/false), got: " + value); return 2; }
            body["value"] = b;
        } else {
            if (key == L"app-language") {
                // Only exact supported BCP-47 tags work: MRT matches exact
                // candidates, so a partial tag like "zh" selects nothing
                // (silently staying on the OS language) and an unknown tag is
                // never applied. Canonicalize the case from the supported list.
                bool found = false;
                const std::wstring want = WideLower(value);
                for (const auto& lang : ::AgentRedactor::SUPPORTED_LANGUAGES) {
                    if (WideLower(lang.tag) == want) {
                        body["value"] = Utils::WideToUtf8(lang.tag);
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    ctx.Error(L"unsupported language: " + value
                        + L" (run 'agentredactor languages' for the supported codes)");
                    return 2;
                }
            } else {
                body["value"] = Utils::WideToUtf8(value);
            }
        }
        if (!ctx.t.put(L"/settings/" + Utils::Utf8ToWide(gk->apiName), body, nullptr)) {
            ctx.Error(L"failed to update setting: " + key);
            return 1;
        }
        ctx.Print(L"ok");
        return 0;
    }

    json profile;
    if (key == L"api-key") {
        if (!ctx.SelectProfile(profile)) return 1;
        profile["api_key"] = Utils::WideToUtf8(value);
        if (!ctx.PutProfile(profile)) return 1;
        ctx.Print(L"ok");
        return 0;
    }

    const ProfileKey* pk = FindProfileKey(key);
    if (!pk) {
        ctx.Error(L"unknown key: " + key);
        PrintValidKeys(ctx);
        return 2;
    }
    if (!ctx.SelectProfile(profile)) return 1;

    // Mirror the GUI's upstream URL validation (non-empty, http/https, and a
    // real host). Kept OS-agnostic (no WinHTTP) but covers the same inputs.
    if (key == L"upstream-url") {
        std::wstring urlErr = ValidateUpstreamUrl(value, L"upstream-url");
        if (!urlErr.empty()) { ctx.Error(urlErr); return 2; }
        profile["upstream_url"] = Utils::WideToUtf8(Trim(value));
        if (!ctx.PutProfile(profile)) return 1;
        ctx.Print(L"ok");
        return 0;
    }

    switch (pk->type) {
    case 'b': {
        bool b;
        if (!ParseBool(value, b)) { ctx.Error(L"expected a boolean (true/false), got: " + value); return 2; }
        profile[pk->jsonName] = b;
        break;
    }
    case 'i': {
        if (!IsInteger(value)) { ctx.Error(L"expected an integer, got: " + value); return 2; }
        int port = 0;
        try { port = std::stoi(value); }
        catch (...) { ctx.Error(L"port out of range: " + value); return 2; }
        if (port < 1024 || port > 65535) {
            ctx.Error(L"port must be between 1024 and 65535");
            return 2;
        }
        // Mirror the GUI: a proxy port must not be shared with another profile.
        std::wstring myId = JStr(profile, "id");
        json allProfiles;
        if (ctx.t.get(L"/profiles", allProfiles) && allProfiles.is_array()) {
            for (const auto& o : allProfiles) {
                if (o.contains("port") && o.value("port", 0) == port && JStr(o, "id") != myId) {
                    ctx.Error(L"port " + value + L" is already used by profile '" + JStr(o, "alias") + L"'");
                    return 2;
                }
            }
        }
        profile[pk->jsonName] = port;
        break;
    }
    case 'f': {
        float f;
        try { f = std::stof(value); } catch (...) { ctx.Error(L"expected a number, got: " + value); return 2; }
        if (f < 0.0f || f > 1.0f) { ctx.Error(L"confidence-threshold must be between 0 and 1"); return 2; }
        profile[pk->jsonName] = f;
        break;
    }
    default:
        profile[pk->jsonName] = Utils::WideToUtf8(value);
        break;
    }
    if (!ctx.PutProfile(profile)) return 1;
    ctx.Print(L"ok");
    return 0;
}

// ---------------------------------------------------------------------------
// profiles list
// ---------------------------------------------------------------------------

int CmdProfilesList(const Ctx& ctx);
int CmdProfilesAdd(const Ctx& ctx);
int CmdProfilesDelete(const Ctx& ctx);

int CmdProfiles(const Ctx& ctx) {
    if (ctx.opts.positional.size() < 2) {
        ctx.Error(L"usage: agentredactor profiles list|add <alias>|delete <id>");
        return 2;
    }
    const std::wstring action = WideLower(ctx.opts.positional[1]);
    if (action == L"list") return CmdProfilesList(ctx);
    if (action == L"add") return CmdProfilesAdd(ctx);
    if (action == L"delete") return CmdProfilesDelete(ctx);
    ctx.Error(L"unknown profiles action: " + action + L" (list|add|delete)");
    return 2;
}

int CmdProfilesList(const Ctx& ctx) {
    if (!ctx.NoExtraArgs(2)) return 2;
    json status;
    if (!ctx.Gate(status)) return 1;
    json profiles;
    if (!ctx.t.get(L"/profiles", profiles) || !profiles.is_array()) {
        ctx.Error(L"could not read profiles from the engine");
        return 1;
    }
    if (profiles.empty()) {
        ctx.Print(L"no profiles configured");
        return 0;
    }

    std::vector<std::vector<std::wstring>> rows;
    rows.push_back({L"#", L"alias", L"id", L"port", L"running", L"requests", L"redactions"});
    int i = 0;
    for (const auto& p : profiles) {
        uint64_t requests = 0, redactions = 0;
        if (p.contains("stats")) {
            const auto& st = p["stats"];
            requests = st.value("total_requests", 0ULL);
            redactions = st.value("total_pii_detected", 0ULL)
                       + st.value("total_regex_matches", 0ULL)
                       + st.value("total_keyword_matches", 0ULL);
        }
        rows.push_back({
            std::to_wstring(++i),
            JStr(p, "alias"),
            JStr(p, "id"),
            std::to_wstring(p.value("port", 0)),
            BoolStr(p.value("proxyRunning", false)),
            std::to_wstring(requests),
            std::to_wstring(redactions),
        });
    }
    std::vector<size_t> widths(rows[0].size(), 0);
    for (const auto& row : rows)
        for (size_t c = 0; c < row.size(); ++c)
            widths[c] = std::max(widths[c], row[c].size());
    for (const auto& row : rows) {
        std::wstring line;
        for (size_t c = 0; c < row.size(); ++c) {
            if (c) line += L"  ";
            line += row[c];
            if (c + 1 < row.size()) line += std::wstring(widths[c] - row[c].size(), L' ');
        }
        ctx.Print(line);
    }
    return 0;
}

int CmdProfilesAdd(const Ctx& ctx) {
    if (ctx.opts.positional.size() < 3) {
        ctx.Error(L"usage: agentredactor profiles add <alias> [--port N] [--upstream-url U] [--api-key K]");
        return 2;
    }
    if (!ctx.NoExtraArgs(3)) return 2;
    const std::wstring alias = Trim(ctx.opts.positional[2]);
    if (alias.empty()) {
        ctx.Error(L"profile alias must not be empty");
        return 2;
    }

    json status;
    if (!ctx.Gate(status)) return 1;
    json profiles;
    if (!ctx.t.get(L"/profiles", profiles) || !profiles.is_array()) {
        ctx.Error(L"could not read profiles from the engine");
        return 1;
    }

    // Port: explicit --port (validated, incl. the GUI's "used by another
    // profile" check) or the first free port from 8080, like the GUI.
    int port = 0;
    if (ctx.opts.port) {
        const std::wstring v = *ctx.opts.port;
        if (!IsInteger(v)) { ctx.Error(L"expected an integer for --port, got: " + v); return 2; }
        try { port = std::stoi(v); }
        catch (...) { ctx.Error(L"port out of range: " + v); return 2; }
        if (port < 1024 || port > 65535) { ctx.Error(L"port must be between 1024 and 65535"); return 2; }
        for (const auto& o : profiles) {
            if (o.value("port", 0) == port) {
                ctx.Error(L"port " + v + L" is already used by profile '" + JStr(o, "alias") + L"'");
                return 2;
            }
        }
    } else {
        for (int candidate = 8080; candidate <= 65535; ++candidate) {
            bool used = false;
            for (const auto& o : profiles) {
                if (o.value("port", 0) == candidate) { used = true; break; }
            }
            if (!used) { port = candidate; break; }
        }
        if (port == 0) {
            ctx.Error(L"no free proxy port available");
            return 1;
        }
    }

    json body{
        {"alias", Utils::WideToUtf8(alias)},
        {"port", port},
    };
    if (ctx.opts.upstreamUrl) {
        std::wstring urlErr = ValidateUpstreamUrl(*ctx.opts.upstreamUrl, L"--upstream-url");
        if (!urlErr.empty()) { ctx.Error(urlErr); return 2; }
        body["upstream_url"] = Utils::WideToUtf8(Trim(*ctx.opts.upstreamUrl));
    }
    if (ctx.opts.apiKey) {
        body["api_key"] = Utils::WideToUtf8(*ctx.opts.apiKey);
    }
    json out;
    if (!ctx.t.post(L"/profiles", body, &out) || !out.value("ok", false)) {
        ctx.Error(L"failed to create the profile");
        return 1;
    }
    ctx.Print(L"created profile " + Utils::Utf8ToWide(out.value("id", std::string("")))
        + L" (" + alias + L")");
    return 0;
}

int CmdProfilesDelete(const Ctx& ctx) {
    if (ctx.opts.positional.size() < 3) {
        ctx.Error(L"usage: agentredactor profiles delete <id>");
        return 2;
    }
    if (!ctx.NoExtraArgs(3)) return 2;
    json status;
    if (!ctx.Gate(status)) return 1;
    json profiles;
    if (!ctx.t.get(L"/profiles", profiles) || !profiles.is_array()) {
        ctx.Error(L"could not read profiles from the engine");
        return 1;
    }
    if (profiles.empty()) {
        ctx.Error(L"no profiles configured");
        return 1;
    }
    // Deletion is deliberately strict: only the profile id is accepted (an
    // alias or list number could point at a different profile later).
    const std::wstring sel = ctx.opts.positional[2];
    const std::wstring selLower = WideLower(sel);
    json target;
    bool found = false;
    for (const auto& p : profiles) {
        if (WideLower(JStr(p, "id")) == selLower) {
            target = p;
            found = true;
            break;
        }
    }
    if (!found) {
        ctx.Error(L"profile not found: " + sel);
        return 1;
    }
    if (profiles.size() <= 1) {
        ctx.Error(L"cannot delete the last profile");
        return 2;
    }
    if (!ctx.t.del(L"/profiles/" + JStr(target, "id"), nullptr)) {
        ctx.Error(L"failed to delete the profile");
        return 1;
    }
    ctx.Print(L"deleted profile " + JStr(target, "id") + L" (" + JStr(target, "alias") + L")");
    return 0;
}

// ---------------------------------------------------------------------------
// pii-types list / enable / disable (per profile, single PII type only)
// ---------------------------------------------------------------------------

// Resolves a PII type id (e.g. secret, private_email) to a one-element list.
// Empty = unknown. The GUI only deals with individual types (no categories),
// so the CLI does too.
std::vector<std::wstring> ResolvePiiTypes(const std::wstring& sel) {
    const std::wstring s = WideLower(sel);
    for (const auto& t : DEFAULT_PII_TYPES) {
        if (WideLower(t) == s) return {t};
    }
    return {};
}

std::vector<std::wstring> EnabledPiiTypes(const json& profile) {
    std::vector<std::wstring> out;
    if (profile.contains("enabled_pii_types") && profile["enabled_pii_types"].is_array()) {
        for (const auto& v : profile["enabled_pii_types"]) {
            if (v.is_string()) out.push_back(Utils::Utf8ToWide(v.get<std::string>()));
        }
    }
    return out;
}

bool HasPiiType(const std::vector<std::wstring>& list, const std::wstring& type) {
    const std::wstring t = WideLower(type);
    for (const auto& e : list) if (WideLower(e) == t) return true;
    return false;
}

int CmdPiiTypes(const Ctx& ctx) {
    if (ctx.opts.positional.size() < 2) {
        ctx.Error(L"usage: agentredactor pii-types list|enable|disable <type> [--profile P]");
        return 2;
    }
    const std::wstring action = WideLower(ctx.opts.positional[1]);
    if (action != L"list" && action != L"enable" && action != L"disable") {
        ctx.Error(L"unknown pii-types action: " + action + L" (list|enable|disable)");
        return 2;
    }
    if (!ctx.NoExtraArgs(action == L"list" ? 2 : 3)) return 2;

    json status;
    if (!ctx.Gate(status)) return 1;
    json profile;
    if (!ctx.SelectProfile(profile)) return 1;
    std::vector<std::wstring> enabled = EnabledPiiTypes(profile);

    if (action == L"list") {
        if (enabled.empty()) {
            ctx.Print(L"(all PII types disabled for this profile)");
        }
        // Types not in our known list are listed as "other".
        std::vector<std::wstring> shown;
        for (const auto& t : DEFAULT_PII_TYPES) {
            ctx.Print(std::wstring(HasPiiType(enabled, t) ? L"[x] " : L"[ ] ") + t);
            shown.push_back(t);
        }
        for (const auto& t : enabled) {
            if (std::find(shown.begin(), shown.end(), t) == shown.end()) {
                ctx.Print(L"  OTHER: [x] " + t);
                shown.push_back(t);
            }
        }
        return 0;
    }

    const bool wantEnabled = (action == L"enable");
    const std::wstring sel = ctx.opts.positional.size() >= 3 ? ctx.opts.positional[2] : L"";
    if (sel.empty()) {
        ctx.Error(L"pii-types " + action + L" requires a PII type name");
        return 2;
    }
    std::vector<std::wstring> targets = ResolvePiiTypes(sel);
    if (targets.empty()) {
        ctx.Error(L"unknown PII type: " + sel);
        return 2;
    }

    bool changed = false;
    for (const auto& t : targets) {
        bool on = HasPiiType(enabled, t);
        if (wantEnabled && !on) {
            enabled.push_back(t);
            changed = true;
        } else if (!wantEnabled && on) {
            enabled.erase(std::remove_if(enabled.begin(), enabled.end(),
                [&t](const std::wstring& e) { return WideLower(e) == WideLower(t); }), enabled.end());
            changed = true;
        }
    }
    if (changed) {
        json arr = json::array();
        for (const auto& t : enabled) arr.push_back(Utils::WideToUtf8(t));
        json out;
        if (!ctx.t.put(L"/profiles/" + JStr(profile, "id") + L"/ai", json{{"enabledPIITypes", arr}}, &out)) {
            ctx.Error(L"failed to update PII types");
            return 1;
        }
    }
    ctx.Print(L"ok");
    return 0;
}


// ---------------------------------------------------------------------------
// Packages / rules / allowlist (package-native rule management)
// ---------------------------------------------------------------------------

int PrintTransportError(const Ctx& ctx, const json& out, const std::wstring& fallback) {
    if (out.is_object()) {
        if (out.contains("errors") && out["errors"].is_array()) {
            ctx.Error(JStr(out, "message").empty() ? L"invalid package" : JStr(out, "message"));
            for (const auto& e : out["errors"]) {
                std::wstring line = L"  rule #" + std::to_wstring(e.value("index", 0) + 1) + L": " + JStr(e, "reason");
                ctx.Print(line);
            }
            return 1;
        }
        std::wstring msg = JStr(out, "message");
        if (!msg.empty()) { ctx.Error(msg); return 1; }
        std::wstring code = JStr(out, "error");
        if (!code.empty()) { ctx.Error(code); return 1; }
    }
    ctx.Error(fallback);
    return 1;
}

bool SelectPackageJson(const Ctx& ctx, const std::wstring& sel, json& pkgOut) {
    json overview;
    if (!ctx.t.get(L"/packages", overview)) {
        ctx.Error(L"could not read packages from the engine");
        return false;
    }
    json arr = overview.is_array() ? overview : overview.value("packages", json::array());
    std::wstring selLower = WideLower(sel);
    for (const auto& p : arr) {
        if (JStr(p, "id") == sel) { pkgOut = p; return true; }
    }
    for (const auto& p : arr) {
        if (WideLower(JStr(p, "name")) == selLower) { pkgOut = p; return true; }
    }
    ctx.Error(L"package not found: " + sel);
    return false;
}

bool FetchPackageDetail(const Ctx& ctx, const std::wstring& pkgId, const std::optional<std::wstring>& profileId, json& out) {
    std::wstring path = L"/packages/" + pkgId;
    if (profileId) path += L"?profile=" + *profileId;
    if (!ctx.t.get(path, out)) {
        ctx.Error(L"could not load package details");
        return false;
    }
    return true;
}

bool SelectRuleInDetail(const Ctx& ctx, const json& detail, const std::wstring& sel, json& ruleOut) {
    json rules = detail.value("rules", json::array());
    for (const auto& r : rules) {
        if (JStr(r, "id") == sel) { ruleOut = r; return true; }
    }
    std::vector<json> byName;
    for (const auto& r : rules) if (JStr(r, "name") == sel && !sel.empty()) byName.push_back(r);
    if (byName.size() == 1) { ruleOut = byName[0]; return true; }
    if (byName.size() > 1) {
        std::wstring msg = L"rule name is ambiguous ('" + sel + L"'); use rule id: ";
        for (size_t i = 0; i < byName.size(); ++i) {
            if (i) msg += L", ";
            msg += JStr(byName[i], "id");
        }
        ctx.Error(msg);
        return false;
    }
    for (const auto& r : rules) if (JStr(r, "value") == sel) byName.push_back(r);
    if (byName.size() == 1) { ruleOut = byName[0]; return true; }
    ctx.Error(L"rule not found in package: " + sel);
    return false;
}

std::wstring PackageKindLabel(const json& p) {
    return p.value("origin", std::string("custom")) == "builtin" ? L"builtin" : L"custom";
}

int CmdPackages(const Ctx& ctx) {
    if (ctx.opts.positional.size() < 2) {
        ctx.Error(L"usage: agentredactor packages list|show|create|rename|delete|enable|disable|export|import|builtin|restore ...");
        return 2;
    }
    const std::wstring action = WideLower(ctx.opts.positional[1]);

    if (action == L"export" && !ctx.opts.force && ctx.opts.positional.size() >= 4) {
        std::wstring path = ctx.opts.positional[3];
        if (std::filesystem::exists(std::filesystem::path(path))) {
            ctx.Error(L"file already exists (pass --force to overwrite): " + path);
            return 1;
        }
    }

    json status;
    if (!ctx.Gate(status)) return 1;

    if (action == L"list") {
        if (!ctx.NoExtraArgs(2)) return 2;
        json profile;
        std::wstring query = L"/packages";
        bool hasProf = false;
        if (ctx.opts.profile) {
            if (!ctx.SelectProfile(profile)) return 1;
            query += L"?profile=" + JStr(profile, "id");
            hasProf = true;
        }
        json out;
        if (!ctx.t.get(query, out)) return PrintTransportError(ctx, out, L"failed to list packages");
        json arr = out.value("packages", json::array());
        for (const auto& p : arr) {
            bool en = hasProf ? p.value("enabledForProfile", false) : p.value("defaultEnabled", true);
            std::wstring line = JStr(p, "id") + L"  " + JStr(p, "name") + L"  " + PackageKindLabel(p) +
                L"  " + (en ? L"enabled" : L"disabled") + L"  rules=" + std::to_wstring(p.value("ruleCount", 0)) +
                L"  v" + JStr(p, "version");
            ctx.Print(line);
        }
        return 0;
    }

    if (action == L"builtin") {
        if (!ctx.NoExtraArgs(2)) return 2;
        if (!ctx.Gate(status)) return 1;
        std::wstring path = L"/builtin-packages/catalog";
        if (ctx.opts.profile) {
            json profile;
            if (!ctx.SelectProfile(profile)) return 1;
            path += L"?profile=" + JStr(profile, "id");
        }
        json out;
        if (!ctx.t.get(path, out)) return PrintTransportError(ctx, out, L"failed to list built-in packages");
        for (const auto& p : out.value("packages", json::array())) {
            std::wstring line = JStr(p, "id") + L"  " + JStr(p, "name") + L"  " +
                (p.value("installed", false) ? L"added" : L"available") +
                L"  rules=" + std::to_wstring(p.value("ruleCount", 0)) + L"  v" + JStr(p, "version");
            ctx.Print(line);
        }
        return 0;
    }

    if (action == L"restore") {
        if (ctx.opts.positional.size() != 3 || !ctx.NoExtraArgs(3)) {
            ctx.Error(L"usage: agentredactor packages restore <package> [--profile P] [--no-enable]");
            return 2;
        }
        if (!ctx.Gate(status)) return 1;
        json cat;
        if (!ctx.t.get(L"/builtin-packages/catalog", cat)) {
            return PrintTransportError(ctx, cat, L"failed to read built-in catalog");
        }
        std::wstring sel = ctx.opts.positional[2];
        std::wstring selLower = WideLower(sel);
        json found;
        for (const auto& p : cat.value("packages", json::array())) {
            if (JStr(p, "id") == sel || WideLower(JStr(p, "name")) == selLower) { found = p; break; }
        }
        if (found.is_null() || found.empty()) { ctx.Error(L"built-in package not found: " + sel); return 1; }
        json body = {{"packageIds", json::array({Utils::WideToUtf8(JStr(found, "id"))})}, {"enableOnProfile", false}};
        if (ctx.opts.profile) {
            json profile;
            if (!ctx.SelectProfile(profile)) return 1;
            body["profileId"] = Utils::WideToUtf8(JStr(profile, "id"));
            body["enableOnProfile"] = !ctx.opts.noEnable;
        }
        json out;
        if (!ctx.t.post(L"/builtin-packages/install", body, &out)) {
            return PrintTransportError(ctx, out, L"failed to restore built-in package");
        }
        ctx.Print(L"added built-in package " + JStr(found, "id") + L" (" + JStr(found, "name") + L")");
        return 0;
    }

    if (action == L"create") {
        if (ctx.opts.positional.size() < 3 || !ctx.NoExtraArgs(3)) {
            if (ctx.opts.positional.size() < 3) ctx.Error(L"usage: agentredactor packages create <name> [--description D] [--profile P] [--no-enable]");
            return 2;
        }
        json body = {{"name", Utils::WideToUtf8(ctx.opts.positional[2])}};
        if (ctx.opts.description) body["description"] = Utils::WideToUtf8(*ctx.opts.description);
        if (ctx.opts.profile) {
            json profile;
            if (!ctx.SelectProfile(profile)) return 1;
            body["profileId"] = Utils::WideToUtf8(JStr(profile, "id"));
            body["enableOnProfile"] = !ctx.opts.noEnable;
        }
        json out;
        if (!ctx.t.post(L"/packages", body, &out)) return PrintTransportError(ctx, out, L"failed to create package");
        json p = out.value("package", json::object());
        ctx.Print(L"created package " + JStr(p, "id") + L" (" + JStr(p, "name") + L")");
        return 0;
    }

    if (action == L"import") {
        if (ctx.opts.positional.size() < 3 || !ctx.NoExtraArgs(3)) {
            if (ctx.opts.positional.size() < 3) ctx.Error(L"usage: agentredactor packages import <file> [--profile P] [--no-enable] [--on-conflict rename|replace|skip]");
            return 2;
        }
        std::wstring onConflict = ctx.opts.onConflict ? WideLower(*ctx.opts.onConflict) : L"rename";
        if (onConflict != L"rename" && onConflict != L"replace" && onConflict != L"skip") {
            ctx.Error(L"--on-conflict must be rename, replace, or skip");
            return 2;
        }
        std::filesystem::path fpath = std::filesystem::path(ctx.opts.positional[2]);
        std::error_code ec;
        auto fsize = std::filesystem::file_size(fpath, ec);
        if (ec || fsize > 5 * 1024 * 1024) {
            ctx.Error(L"package file missing or exceeds 5 MiB limit");
            return 1;
        }
        std::ifstream in(fpath, std::ios::binary);
        std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        json doc;
        try { doc = json::parse(raw); }
        catch (const std::exception& e) {
            ctx.Error(std::wstring(L"invalid JSON in package file: ") + Utils::Utf8ToWide(e.what()));
            return 1;
        }
        json body = {{"document", doc}, {"onConflict", Utils::WideToUtf8(onConflict)}};
        if (ctx.opts.profile) {
            json profile;
            if (!ctx.SelectProfile(profile)) return 1;
            body["enableOnProfileId"] = Utils::WideToUtf8(JStr(profile, "id"));
            body["enableOnProfile"] = !ctx.opts.noEnable;
        } else {
            body["enableOnProfile"] = false;
        }
        json out;
        if (!ctx.t.post(L"/packages/import", body, &out)) return PrintTransportError(ctx, out, L"package import failed");
        std::wstring st = JStr(out, "status");
        if (st == L"skipped") {
            ctx.Print(L"skipped: package already exists");
            return 0;
        }
        json p = out.value("package", json::object());
        ctx.Print(L"imported package " + JStr(p, "id") + L" (" + JStr(p, "name") + L")");
        return 0;
    }

    // Remaining actions take <package> at positional[2]
    size_t expectedArgs = 3;
    if (action == L"rename" || action == L"export") expectedArgs = 4;
    if (action != L"list" && action != L"show" && action != L"create" && action != L"rename" &&
        action != L"delete" && action != L"enable" && action != L"disable" &&
        action != L"export" && action != L"import") {
        ctx.Error(L"unknown packages action: " + action + L" (list|show|create|rename|delete|enable|disable|export|import|builtin|restore)");
        return 2;
    }
    if (ctx.opts.positional.size() < expectedArgs || !ctx.NoExtraArgs(expectedArgs)) {
        if (ctx.opts.positional.size() < expectedArgs) ctx.Error(L"missing argument for packages " + action);
        return 2;
    }

    json pkg;
    if (!SelectPackageJson(ctx, ctx.opts.positional[2], pkg)) return 1;
    const std::wstring pkgId = JStr(pkg, "id");
    const std::wstring pkgPath = L"/packages/" + pkgId;

    if (action == L"show") {
        json detail;
        std::optional<std::wstring> profId;
        if (ctx.opts.profile) {
            json profile;
            if (!ctx.SelectProfile(profile)) return 1;
            profId = JStr(profile, "id");
        }
        if (!FetchPackageDetail(ctx, pkgId, profId, detail)) return 1;
        json meta = detail.value("package", json::object());
        ctx.Print(L"package: " + JStr(meta, "name") + L" (" + pkgId + L", " + PackageKindLabel(meta) + L")");
        for (const auto& r : detail.value("rules", json::array())) {
            bool en = profId ? r.value("enabledForProfile", r.value("enabled", true)) : r.value("enabled", true);
            std::wstring line = JStr(r, "id") + L"\t" + JStr(r, "type") + L"\t" + (en ? L"enabled" : L"disabled") +
                L"\t" + JStr(r, "name") + L"\t" + JStr(r, "value");
            if (JStr(r, "type") == L"keyword") line += r.value("case_sensitive", true) ? L"  (case-sensitive)" : L"  (ignore case)";
            if (r.value("whole_word", false)) line += L"  (whole word)";
            if (r.contains("group") && r.value("group", 0) > 0) line += L"  (group=" + std::to_wstring(r.value("group", 0)) + L")";
            std::wstring val = JStr(r, "validator");
            if (!val.empty()) line += L"  (validator=" + val + L")";
            ctx.Print(line);
        }
        return 0;
    }
    if (action == L"rename") {
        json out;
        json body = {{"name", Utils::WideToUtf8(ctx.opts.positional[3])}};
        if (!ctx.t.put(pkgPath, body, &out)) return PrintTransportError(ctx, out, L"rename failed");
        ctx.Print(L"ok");
        return 0;
    }
    if (action == L"delete") {
        json out;
        if (!ctx.t.del(pkgPath, &out)) return PrintTransportError(ctx, out, L"delete failed");
        ctx.Print(L"deleted package " + pkgId);
        return 0;
    }
    if (action == L"enable" || action == L"disable") {
        json profile;
        if (!ctx.SelectProfile(profile)) return 1;
        bool on = (action == L"enable");
        json out;
        json body = {{"enabled", on}};
        if (!ctx.t.put(L"/profiles/" + JStr(profile, "id") + L"/packages/" + pkgId, body, &out)) {
            return PrintTransportError(ctx, out, L"failed to change package state");
        }
        ctx.Print(L"ok");
        return 0;
    }
    if (action == L"export") {
        std::wstring path = pkgPath + L"/export";
        json out;
        if (!ctx.t.get(path, out)) return PrintTransportError(ctx, out, L"export failed");
        std::filesystem::path fpath = std::filesystem::path(ctx.opts.positional[3]);
        std::ofstream f(fpath, std::ios::binary | std::ios::trunc);
        if (!f) { ctx.Error(L"cannot write file: " + ctx.opts.positional[3]); return 1; }
        std::string dump = out.dump(2);
        f.write(dump.data(), static_cast<std::streamsize>(dump.size()));
        f.close();
        if (!f) { ctx.Error(L"file write failed"); return 1; }
        ctx.Print(L"exported package to " + ctx.opts.positional[3]);
        return 0;
    }
    return 2;
}

int CmdRules(const Ctx& ctx) {
    if (ctx.opts.positional.size() < 2) {
        ctx.Error(L"usage: agentredactor rules list|add|remove|enable|disable ...");
        return 2;
    }
    const std::wstring action = WideLower(ctx.opts.positional[1]);

    if (action == L"add") {
        if (!ctx.NoExtraArgs(5)) return 2;
        if (ctx.opts.positional.size() != 5) {
            ctx.Error(L"usage: agentredactor rules add <package> <regex|keyword> <value> [--name N] [--ignore-case] [--whole-word] [--group N] [--validator NAME] [--disabled]");
            return 2;
        }
        std::wstring kind = WideLower(ctx.opts.positional[3]);
        if (kind != L"regex" && kind != L"keyword") { ctx.Error(L"rule kind must be regex or keyword"); return 2; }
        if (ctx.opts.ignoreCase && ctx.opts.caseSensitive) { ctx.Error(L"--ignore-case and --case-sensitive cannot be combined"); return 2; }
        if (kind == L"keyword" && (ctx.opts.group || ctx.opts.validator)) { ctx.Error(L"--group/--validator apply only to regex rules"); return 2; }
        if (kind == L"regex" && ctx.opts.wholeWord) { ctx.Error(L"--whole-word applies only to keyword rules"); return 2; }
        int group = 0;
        if (ctx.opts.group) {
            if (!IsInteger(*ctx.opts.group)) { ctx.Error(L"--group must be a non-negative integer"); return 2; }
            try { group = std::stoi(*ctx.opts.group); } catch (...) { ctx.Error(L"invalid --group value"); return 2; }
        }
        if (ctx.opts.validator) {
            std::wstring v = WideLower(*ctx.opts.validator);
            if (!IsSupportedRuleValidator(v)) {
                ctx.Error(L"--validator must be one of: luhn, iban, br-cpf, fr-nir, it-codice-fiscale, kr-rrn, cn-resident-id, de-svnr");
                return 2;
            }
        }

        std::wstring value = ctx.opts.positional[4];
        if (kind == L"regex") {
            std::wstring checkVal = value;
            if (ctx.opts.ignoreCase && checkVal.compare(0, 4, L"(?i)") != 0) checkVal = L"(?i)" + checkVal;
            PackRule prCheck;
            prCheck.type = L"regex";
            prCheck.value = checkVal;
            prCheck.group = group;
            if (ctx.opts.validator) prCheck.validator = WideLower(*ctx.opts.validator);
            std::string verr;
            if (!ValidatePackRuleFields(prCheck, verr, true)) {
                ctx.Error(L"invalid regex: " + Utils::Utf8ToWide(verr));
                return 2;
            }
        }

        json status;
        if (!ctx.Gate(status)) return 1;
        json pkg;
        if (!SelectPackageJson(ctx, ctx.opts.positional[2], pkg)) return 1;
        std::wstring pkgId = JStr(pkg, "id");
        json body = {{"type", Utils::WideToUtf8(kind)}, {"enabled", !ctx.opts.disabled}};
        if (kind == L"keyword") {
            bool csFlag = true;
            if (ctx.opts.ignoreCase) csFlag = false;
            else if (ctx.opts.caseSensitive) csFlag = true;
            body["case_sensitive"] = csFlag;
            body["whole_word"] = ctx.opts.wholeWord;
            body["value"] = Utils::WideToUtf8(value);
        } else {
            if (ctx.opts.ignoreCase && value.compare(0, 4, L"(?i)") != 0) value = L"(?i)" + value;
            body["value"] = Utils::WideToUtf8(value);
            body["group"] = group;
            if (ctx.opts.validator) body["validator"] = Utils::WideToUtf8(WideLower(*ctx.opts.validator));
        }
        if (ctx.opts.name) body["name"] = Utils::WideToUtf8(*ctx.opts.name);

        json out;
        if (!ctx.t.post(L"/packages/" + pkgId + L"/rules", body, &out)) {
            return PrintTransportError(ctx, out, L"failed to add rule");
        }
        ctx.Print(L"added rule " + JStr(out.value("rule", json::object()), "id") + L" to package " + pkgId);
        return 0;
    }

    size_t expected = 4;
    if (action == L"list") expected = 3;
    else if (action != L"remove" && action != L"enable" && action != L"disable") {
        ctx.Error(L"unknown rules action: " + action + L" (list|add|remove|enable|disable)");
        return 2;
    }
    if (ctx.opts.positional.size() < expected || !ctx.NoExtraArgs(expected)) {
        if (ctx.opts.positional.size() < expected) ctx.Error(L"missing argument for rules " + action);
        return 2;
    }

    json status;
    if (!ctx.Gate(status)) return 1;
    json pkg;
    if (!SelectPackageJson(ctx, ctx.opts.positional[2], pkg)) return 1;
    std::wstring pkgId = JStr(pkg, "id");

    if (action == L"list") {
        json detail;
        std::optional<std::wstring> profId;
        if (ctx.opts.profile) {
            json profile;
            if (!ctx.SelectProfile(profile)) return 1;
            profId = JStr(profile, "id");
        }
        if (!FetchPackageDetail(ctx, pkgId, profId, detail)) return 1;
        for (const auto& r : detail.value("rules", json::array())) {
            bool en = profId ? r.value("enabledForProfile", true) : r.value("enabled", true);
            std::wstring line = JStr(r, "id") + L"\t" + JStr(r, "type") + L"\t" + (en ? L"enabled" : L"disabled") +
                L"\t" + JStr(r, "name") + L"\t" + JStr(r, "value");
            if (JStr(r, "type") == L"keyword") line += r.value("case_sensitive", true) ? L"  (case-sensitive)" : L"  (ignore case)";
            if (r.value("whole_word", false)) line += L"  (whole word)";
            std::wstring val = JStr(r, "validator");
            if (!val.empty()) line += L"  (validator=" + val + L")";
            ctx.Print(line);
        }
        return 0;
    }

    json detail;
    if (!FetchPackageDetail(ctx, pkgId, std::nullopt, detail)) return 1;
    json rule;
    if (!SelectRuleInDetail(ctx, detail, ctx.opts.positional[3], rule)) return 1;
    std::wstring ruleId = JStr(rule, "id");

    json out;
    if (action == L"remove") {
        if (!ctx.t.del(L"/packages/" + pkgId + L"/rules/" + ruleId, &out)) {
            return PrintTransportError(ctx, out, L"failed to remove rule");
        }
        ctx.Print(L"removed rule " + ruleId);
        return 0;
    }

    bool on = (action == L"enable");
    json body = {{"enabled", on}};
    json profile;
    if (!ctx.SelectProfile(profile)) return 1;
    body["profileId"] = Utils::WideToUtf8(JStr(profile, "id"));
    if (!ctx.t.post(L"/packages/" + pkgId + L"/rules/" + ruleId + L"/enabled", body, &out)) {
        return PrintTransportError(ctx, out, L"failed to change rule state");
    }
    ctx.Print(L"ok");
    return 0;
}

int CmdAllowlist(const Ctx& ctx) {
    if (ctx.opts.positional.size() < 2) {
        ctx.Error(L"usage: agentredactor allowlist list|add|remove|enable|disable ...");
        return 2;
    }
    const std::wstring action = WideLower(ctx.opts.positional[1]);

    if (action == L"add") {
        if (!ctx.NoExtraArgs(3)) return 2;
        if (ctx.opts.positional.size() != 3) {
            ctx.Error(L"usage: agentredactor allowlist add <text> [--regex] [--ignore-case] [--case-sensitive] [--whole-word] [--substring] [--name N] [--yes] [--profile P]");
            return 2;
        }
        if (ctx.opts.ignoreCase && ctx.opts.caseSensitive) { ctx.Error(L"--ignore-case and --case-sensitive cannot be combined"); return 2; }
        if (ctx.opts.wholeWord && ctx.opts.substring) { ctx.Error(L"--whole-word and --substring cannot be combined"); return 2; }
        if (ctx.opts.regexFlag && (ctx.opts.wholeWord || ctx.opts.substring || ctx.opts.caseSensitive)) {
            ctx.Error(L"case/word boundary flags for allowlist apply to keywords; regex case uses --ignore-case"); return 2;
        }

        json status;
        if (!ctx.Gate(status)) return 1;
        json profile;
        if (!ctx.SelectProfile(profile)) return 1;

        json body;
        if (ctx.opts.regexFlag) {
            std::wstring value = ctx.opts.positional[2];
            if (ctx.opts.ignoreCase && value.compare(0, 4, L"(?i)") != 0) value = L"(?i)" + value;
            body = {{"type", "regex"}, {"value", Utils::WideToUtf8(value)}};
        } else {
            body = {{"type", "keyword"}, {"value", Utils::WideToUtf8(ctx.opts.positional[2])},
                    {"case_sensitive", ctx.opts.caseSensitive && !ctx.opts.ignoreCase},
                    {"whole_word", !ctx.opts.substring}};
        }
        if (ctx.opts.name) body["name"] = Utils::WideToUtf8(*ctx.opts.name);
        if (ctx.opts.yes) body["confirmBroad"] = true;

        json out;
        if (!ctx.t.post(L"/profiles/" + JStr(profile, "id") + L"/allowlist", body, &out)) {
            if (JStr(out, "error") == L"broad_allow_entry" && !ctx.opts.yes) {
                ctx.Error(L"broad allowlist entry - re-run with --yes to confirm");
                return 1;
            }
            return PrintTransportError(ctx, out, L"failed to add allowlist entry");
        }
        ctx.Print(L"added allowlist entry " + JStr(out.value("entry", json::object()), "id"));
        return 0;
    }

    size_t expected = 2;
    if (action == L"remove") expected = 3;
    else if (action != L"list" && action != L"enable" && action != L"disable") {
        ctx.Error(L"unknown allowlist action: " + action + L" (list|add|remove|enable|disable)");
        return 2;
    }
    if (ctx.opts.positional.size() < expected || !ctx.NoExtraArgs(expected)) {
        if (ctx.opts.positional.size() < expected) ctx.Error(L"missing argument for allowlist " + action);
        return 2;
    }

    json status;
    if (!ctx.Gate(status)) return 1;
    json profile;
    if (!ctx.SelectProfile(profile)) return 1;
    const std::wstring pid = JStr(profile, "id");

    if (action == L"enable" || action == L"disable") {
        json out;
        json body = {{"enabled", action == L"enable"}};
        if (!ctx.t.put(L"/profiles/" + pid + L"/allowlist-enabled", body, &out)) {
            return PrintTransportError(ctx, out, L"failed to change allowlist state");
        }
        ctx.Print(L"ok");
        return 0;
    }

    json listOut;
    if (!ctx.t.get(L"/profiles/" + pid + L"/allowlist", listOut)) {
        return PrintTransportError(ctx, listOut, L"failed to read allowlist");
    }
    json entries = listOut.value("entries", json::array());

    if (action == L"list") {
        ctx.Print(std::wstring(L"enabled: ") + BoolStr(listOut.value("enabled", true)));
        int i = 0;
        for (const auto& e : entries) {
            ++i;
            std::wstring line = std::to_wstring(i) + L"\t" + JStr(e, "id") + L"\t" + JStr(e, "type") +
                L"\t" + (e.value("enabled", true) ? L"enabled" : L"disabled") + L"\t" + JStr(e, "value");
            if (JStr(e, "type") == L"keyword") line += e.value("case_sensitive", false) ? L"  (case-sensitive)" : L"  (ignore case)";
            std::wstring nm = JStr(e, "name");
            if (!nm.empty()) line += L"\t" + nm;
            ctx.Print(line);
        }
        return 0;
    }

    std::wstring sel = ctx.opts.positional[2];
    json chosen;
    for (const auto& e : entries) if (JStr(e, "id") == sel) { chosen = e; break; }
    if (chosen.is_null() || chosen.empty()) {
        if (IsInteger(sel)) {
            size_t n = static_cast<size_t>(std::stoul(sel));
            if (n >= 1 && n <= entries.size()) chosen = entries[n - 1];
        }
    }
    if (chosen.is_null() || chosen.empty()) {
        std::vector<json> exact;
        for (const auto& e : entries) if (JStr(e, "value") == sel) exact.push_back(e);
        if (ctx.opts.ignoreCase) {
            for (const auto& e : exact) {
                if (JStr(e, "type") == L"keyword" && !e.value("case_sensitive", true)) { chosen = e; break; }
            }
        } else {
            for (const auto& e : exact) {
                if (JStr(e, "type") != L"keyword" || e.value("case_sensitive", true)) { chosen = e; break; }
            }
            if (chosen.empty() && !exact.empty()) chosen = exact[0];
        }
        if ((chosen.is_null() || chosen.empty()) && !exact.empty()) chosen = exact[0];
    }
    if (chosen.is_null() || chosen.empty()) {
        ctx.Error(L"allowlist entry not found: " + sel);
        return 1;
    }
    json out;
    if (!ctx.t.del(L"/profiles/" + pid + L"/allowlist/" + JStr(chosen, "id"), &out)) {
        return PrintTransportError(ctx, out, L"failed to remove allowlist entry");
    }
    ctx.Print(L"ok");
    return 0;
}



// ---------------------------------------------------------------------------
// prompt
// ---------------------------------------------------------------------------

int CmdPrompt(const Ctx& ctx) {
    constexpr size_t kMaxPromptBytes = 64 * 1024;
    if (ctx.opts.positional.size() < 2) {
        ctx.Error(L"usage: agentredactor prompt enable|disable|get|set|reset ... [--profile P | --all]");
        return 2;
    }
    const std::wstring action = WideLower(ctx.opts.positional[1]);

    if (ctx.opts.all && ctx.opts.profile) {
        ctx.Error(L"--all cannot be combined with --profile");
        return 2;
    }

    if (action == L"get") {
        if (ctx.opts.all) {
            ctx.Error(L"--all is only supported for prompt enable, disable, set, and reset");
            return 2;
        }
        if (ctx.opts.file) {
            ctx.Error(L"--file is only valid for prompt set");
            return 2;
        }
        if (!ctx.NoExtraArgs(2)) return 2;
        json status;
        if (!ctx.Gate(status)) return 1;
        json profile;
        if (!ctx.SelectProfile(profile)) return 1;
        std::wstring text = JStr(profile, "effective_prompt");
        if (text.empty()) {
            const std::wstring custom = JStr(profile, "prompt_custom");
            text = custom.empty() ? ApiKeyProfile::DefaultPrompt() : custom;
        }
        ctx.Print(text);
        return 0;
    }

    if (action == L"enable" || action == L"disable" || action == L"reset") {
        if (ctx.opts.file) {
            ctx.Error(L"--file is only valid for prompt set");
            return 2;
        }
        if (!ctx.NoExtraArgs(2)) return 2;
    } else if (action == L"set") {
        if (ctx.opts.file) {
            if (ctx.opts.positional.size() > 2) {
                ctx.Error(L"--file cannot be combined with inline prompt text");
                return 2;
            }
        } else {
            if (ctx.opts.positional.size() < 3) {
                ctx.Error(L"usage: agentredactor prompt set (<text> | --file <path>) [--profile P | --all]");
                return 2;
            }
            if (!ctx.NoExtraArgs(3)) return 2;
        }
    } else {
        ctx.Error(L"unknown prompt action: " + action + L" (enable|disable|get|set|reset)");
        return 2;
    }

    // Resolve set text before Gate() so bad input never triggers a consent prompt.
    std::string setTextUtf8;
    if (action == L"set") {
        std::string raw;
        if (ctx.opts.file) {
            const std::wstring& path = *ctx.opts.file;
            if (path == L"-") {
                std::ostringstream ss;
                ss << std::cin.rdbuf();
                raw = ss.str();
            } else {
                std::ifstream in(std::filesystem::path(path), std::ios::binary);
                if (!in) {
                    ctx.Error(L"cannot read prompt file: " + path);
                    return 1;
                }
                std::ostringstream ss;
                ss << in.rdbuf();
                raw = ss.str();
            }
        } else {
            raw = Utils::WideToUtf8(ctx.opts.positional[2]);
        }
        if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
            static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF) {
            raw.erase(0, 3);
        }
        if (raw.size() > kMaxPromptBytes) {
            ctx.Error(L"prompt exceeds maximum size of 64 KiB");
            return 2;
        }
        if (Trim(Utils::Utf8ToWide(raw)).empty()) {
            ctx.Error(L"prompt text must not be empty (use prompt reset to restore the default or prompt disable to turn it off)");
            return 2;
        }
        setTextUtf8 = Utils::WideToUtf8(Utils::Utf8ToWide(raw));
    }

    json status;
    if (!ctx.Gate(status)) return 1;

    json targets = json::array();
    if (ctx.opts.all) {
        json allProfiles;
        if (!ctx.t.get(L"/profiles", allProfiles) || !allProfiles.is_array()) {
            ctx.Error(L"could not read profiles from the engine");
            return 1;
        }
        if (allProfiles.empty()) {
            ctx.Error(L"no profiles configured (create one in the GUI first)");
            return 1;
        }
        targets = allProfiles;
    } else {
        json profile;
        if (!ctx.SelectProfile(profile)) return 1;
        targets.push_back(std::move(profile));
    }

    const bool enableValue = (action == L"enable");
    for (auto& profile : targets) {
        if (action == L"enable" || action == L"disable") {
            profile["prompt_enabled"] = enableValue;
        } else if (action == L"set") {
            profile["prompt_custom"] = setTextUtf8;
        } else if (action == L"reset") {
            profile["prompt_custom"] = std::string();
        }
        if (!ctx.PutProfile(profile)) return 1;
    }
    ctx.Print(L"ok");
    return 0;
}

// ---------------------------------------------------------------------------
// usage
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// download-model / update
// ---------------------------------------------------------------------------

// Triggers the engine's first-run download of the model weights and follows
// it to completion via /status polling. Ungated (like status): on a fresh
// install the proxies are blocked until the weights land, and a headless
// engine with a master password must still be able to bootstrap itself.
int CmdDownloadModel(const Ctx& ctx) {
    if (!ctx.NoExtraArgs(1)) return 2;
    json status;
    if (!ctx.EngineStatus(status)) return 1;
    if (!status.value("modelDownloadRequired", false) && !status.value("modelDownloadInProgress", false)) {
        ctx.Print(L"model weights already present");
        return 0;
    }
    json out;
    if (!ctx.t.post(L"/engine/download-model", json::object(), &out)) {
        ctx.Error(L"failed to start the model download");
        return 1;
    }
    ctx.Print(L"downloading model weights (~1.6 GB, resumable)...");
    int lastPct = -1;
    for (int waitedSec = 0; waitedSec < 60 * 60; ++waitedSec) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        json s;
        if (!ctx.t.get(L"/status", s)) {
            ctx.Error(L"engine became unreachable during the download");
            return 1;
        }
        if (s.value("modelDownloadInProgress", false)) {
            const int pct = s.value("modelDownloadPercent", -1);
            if (pct >= 0 && pct != lastPct) {
                lastPct = pct;
                ctx.Print(std::to_wstring(pct) + L"%");
            }
            continue;
        }
        if (s.value("modelDownloadFailed", false)) {
            ctx.Error(L"model download failed: "
                      + Utils::Utf8ToWide(s.value("modelDownloadStatus", std::string())));
            return 1;
        }
        if (s.value("modelDownloadRequired", false)) {
            // Waiting between automatic retries - keep polling silently.
            continue;
        }
        ctx.Print(L"model download complete");
        return 0;
    }
    ctx.Error(L"model download did not finish within 60 minutes");
    return 1;
}

#if defined(__linux__)
// Self-update for AppImage installs: compare the running binary's version
// against the Velopack channel feed and, when newer, download the fixed-name
// AppImage and atomically replace $APPIMAGE (rename over a running AppImage
// is allowed on Linux; the old process keeps the old inode until it exits).
int CmdUpdate(const Ctx& ctx) {
    if (!ctx.NoExtraArgs(1)) return 2;
    std::wstring fileName;
    const std::wstring channel = AppImageChannel(fileName);
    if (channel.empty()) {
        ctx.Error(L"unsupported CPU architecture for self-update");
        return 1;
    }
    ctx.Print(L"checking for updates (channel " + channel + L")...");
    const SemVersion latest = FeedLatestVersion(channel);
    if (!latest.valid) {
        ctx.Error(L"could not read the update feed (offline?)");
        return 1;
    }
    const SemVersion current = ParseSemVersion(APP_VERSION);
    if (current.valid && CompareSemVersion(latest, current) <= 0) {
        ctx.Print(L"up to date (" + SemVersionStr(current) + L")");
        return 0;
    }
    const char* appImageEnv = std::getenv("APPIMAGE");
    if (!appImageEnv || !*appImageEnv) {
        ctx.Error(L"version " + SemVersionStr(latest) + L" is available, but this engine is not running"
                  L" from an AppImage ($APPIMAGE is unset); re-run the install script to update");
        return 1;
    }
    const std::filesystem::path target{std::string(appImageEnv)};
    const std::filesystem::path tmp{target.native() + ".download"};
    ctx.Print(L"downloading " + fileName + L" ...");
    int lastPct = -1;
    const bool ok = Utils::HttpDownloadFileSegmented(
        L"https://api.agentredactor.negativestarinnovators.com/updates/" + channel + L"/" + fileName,
        tmp,
        [&](uint64_t downloaded, uint64_t total) {
            if (!total) return;
            const int pct = static_cast<int>(downloaded * 100 / total);
            if (pct != lastPct && pct % 10 == 0) {
                lastPct = pct;
                ctx.Print(std::to_wstring(pct) + L"%");
            }
        });
    if (!ok) {
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        ctx.Error(L"download failed");
        return 1;
    }
    ::chmod(tmp.c_str(), 0755);
    std::error_code ec;
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        ctx.Error(L"failed to replace the AppImage: " + Utils::Utf8ToWide(ec.message()));
        return 1;
    }
    ctx.Print(L"updated to " + SemVersionStr(latest) + L" - restart the app or engine to run the new version");
    return 0;
}
#endif // _WIN32

void PrintUsage(const Ctx& ctx) {
    ctx.Print(L"Agent Redactor CLI");
    ctx.Print(L"usage: agentredactor <command> [options]");
    ctx.Print(L"");
    ctx.Print(L"overview:");
    ctx.Print(L"  status                               engine + profile overview");
    ctx.Print(L"  languages                            list supported language codes");
    ctx.Print(L"  download-model                       download the AI model weights");
    ctx.Print(L"                                       (first run; shows progress)");
    ctx.Print(L"");
    ctx.Print(L"settings:");
    ctx.Print(L"  get <key> [--profile P]              read a setting");
    ctx.Print(L"  set <key> <value> [--profile P]      change a setting");
    ctx.Print(L"  profiles list                        list profiles");
    ctx.Print(L"  profiles add <alias> [--port N] [--upstream-url U] [--api-key K]");
    ctx.Print(L"  profiles delete <id>");
    ctx.Print(L"");
    PrintValidKeys(ctx);
    ctx.Print(L"");
    ctx.Print(L"rule packages (per-profile enable; package rules shared):");
    ctx.Print(L"  packages list [--profile P]");
    ctx.Print(L"  packages show <package> [--profile P]");
    ctx.Print(L"  packages create <name> [--description D] [--profile P] [--no-enable]");
    ctx.Print(L"  packages rename <package> <newName>");
    ctx.Print(L"  packages delete <package>             deletes custom or official package from library");
    ctx.Print(L"  packages enable | disable <package> [--profile P]");
    ctx.Print(L"  packages builtin                     list bundled official packages (added/available)");
    ctx.Print(L"  packages restore <package> [--profile P] [--no-enable]  restore bundled official package");
    ctx.Print(L"  packages export <package> <file.arpkg.json> [--force]");
    ctx.Print(L"  packages import <file.arpkg.json> [--profile P] [--no-enable]");
    ctx.Print(L"                    [--on-conflict rename|replace|skip]  imports as editable custom package");
    ctx.Print(L"  rules list <package> [--profile P]");
    ctx.Print(L"  rules add <package> <regex|keyword> <value> [--name N] [--ignore-case]");
    ctx.Print(L"                    [--whole-word] [--group N] [--validator NAME] [--disabled]");
    ctx.Print(L"                    custom packages only; --validator: luhn, iban, br-cpf, fr-nir,");
    ctx.Print(L"                    it-codice-fiscale, kr-rrn, cn-resident-id, de-svnr");
    ctx.Print(L"  rules remove <package> <ruleId|name|value>");
    ctx.Print(L"  rules enable | disable <package> <ruleId|name|value> [--profile P]");
    ctx.Print(L"  allowlist list [--profile P]");
    ctx.Print(L"  legacy regex and keywords subcommands are retired (exit 2); use rules/packages.");
    ctx.Print(L"  allowlist add <text> [--regex] [--ignore-case] [--case-sensitive]");
    ctx.Print(L"                    [--whole-word] [--substring] [--name N] [--yes] [--profile P]");
    ctx.Print(L"  allowlist remove <id|n|value> [--ignore-case] [--profile P]");
    ctx.Print(L"  allowlist enable | disable [--profile P]");
    ctx.Print(L"  pii-types list [--profile P]");
    ctx.Print(L"  pii-types enable | disable <type> [--profile P]");
    ctx.Print(L"              PII types (single type only): account_number,");
    ctx.Print(L"              private_address, private_date, private_email, private_person,");
    ctx.Print(L"              private_phone, private_url, secret");
    ctx.Print(L"");
    ctx.Print(L"prompt notice (profile-scoped, enabled by default):");
    ctx.Print(L"  prompt enable | disable [--profile P | --all]");
    ctx.Print(L"  prompt get [--profile P]            prints the effective prompt text");
    ctx.Print(L"  prompt set (<text> | --file <path>) [--profile P | --all]");
    ctx.Print(L"              --file - reads UTF-8 text from stdin");
    ctx.Print(L"  prompt reset [--profile P | --all]  restores the built-in default prompt");
    ctx.Print(L"              set --all / reset --all overwrite every profile's custom prompt");
    ctx.Print(L"");
    if (ctx.t.unlockWithPassword) {
        ctx.Print(L"security (typed master password):");
        ctx.Print(L"  password enable         enable master password protection");
        ctx.Print(L"  password disable        disable master password protection");
        ctx.Print(L"  With protection enabled every read/write command prompts for");
        ctx.Print(L"  the master password (status/help stay open).");
    } else if (ctx.t.supportsNativeConsent) {
        ctx.Print(L"security (Touch ID / Mac password, no typed password):");
        ctx.Print(L"  password enable         enable protection");
        ctx.Print(L"  password disable        disable protection");
        ctx.Print(L"  With protection enabled every read/write command asks for");
        ctx.Print(L"  Touch ID or your Mac password (status/help stay open).");
    } else {
        ctx.Print(L"security (Windows Hello only, no typed password):");
        ctx.Print(L"  password enable         enable Windows Hello protection");
        ctx.Print(L"  password disable        disable Windows Hello protection");
        ctx.Print(L"  With protection enabled every read/write command demands a");
        ctx.Print(L"  fresh Windows Hello consent prompt (status/help stay open).");
    }
    ctx.Print(L"");
    ctx.Print(L"options:");
    ctx.Print(L"  --profile P     profile selector: list number, id, or alias");
    ctx.Print(L"  --port N        profiles add: explicit proxy port");
    ctx.Print(L"  --upstream-url U profiles add: upstream endpoint");
    ctx.Print(L"  --api-key K     profiles add: API key");
    ctx.Print(L"  --ignore-case   rules add: case-insensitive keyword (or (?i) regex)");
    ctx.Print(L"  --name N        optional rule/allowlist display label");
    ctx.Print(L"  --whole-word    keyword matches whole words only");
    ctx.Print(L"  --force         overwrite existing file on packages export");
    ctx.Print(L"  --yes           confirm broad allowlist entries non-interactively");
    ctx.Print(L"  --all           prompt enable/disable/set/reset: apply to all profiles");
    ctx.Print(L"");
    ctx.Print(L"shell note: quote patterns containing { } [ ] etc. so the shell does not");
    ctx.Print(L"  expand or misinterpret them, e.g. agentredactor rules add 'Custom rules' regex 'sk-[a-zA-Z0-9]{20,}'");
    ctx.Print(L"  (PowerShell/cmd.exe: use double quotes: \"sk-[a-zA-Z0-9]{20,}\")");
#ifndef _WIN32
    ctx.Print(L"");
#if defined(__linux__)
    ctx.Print(L"maintenance (Linux only):");
    ctx.Print(L"  update                               check for and install AppImage");
    ctx.Print(L"                                       updates (restart to apply; 'status'");
    ctx.Print(L"                                       shows when one is available)");
    ctx.Print(L"  uninstall [--yes]                    remove Agent Redactor, settings,");
    ctx.Print(L"                                       icons, and the AppImage");
#else
    ctx.Print(L"maintenance:");
    ctx.Print(L"  uninstall [--yes]                    remove Agent Redactor and its");
    ctx.Print(L"                                       settings/logs");
#endif
#endif
}

} // namespace

int AgentRedactor::RunCli(const std::vector<std::wstring>& args,
                          const CliTransport& transport,
                          const CliConsole& console) {
    if (args.empty()) {
        Ctx ctx{transport, console, {}};
        PrintUsage(ctx);
        return 2;
    }

    Ctx ctx{transport, console, {}};
    std::wstring parseError;
    if (!ParseOptions(args, ctx.opts, parseError)) {
        ctx.Error(parseError);
        return 2;
    }
    if (ctx.opts.positional.empty()) {
        PrintUsage(ctx);
        return 2;
    }

    const std::wstring cmd = WideLower(ctx.opts.positional[0]);
    if (cmd == L"help" || cmd == L"--help" || cmd == L"-h" || cmd == L"/?") {
        PrintUsage(ctx);
        return 0;
    }
    if (ctx.opts.all || ctx.opts.file) {
        if (cmd != L"prompt") {
            ctx.Error(L"--all and --file are only valid for the prompt command");
            return 2;
        }
    }
    if (cmd == L"status") return CmdStatus(ctx);
    if (cmd == L"languages") return CmdLanguages(ctx);
    if (cmd == L"password") return CmdPassword(ctx);
    if (cmd == L"get") return CmdGet(ctx);
    if (cmd == L"set") return CmdSet(ctx);
    if (cmd == L"profiles") return CmdProfiles(ctx);
    if (cmd == L"regex") {
        ctx.Error(L"'regex' was replaced by 'agentredactor rules' and 'agentredactor packages' (e.g. rules add <package> regex <pattern>). Run 'agentredactor help' for usage.");
        return 2;
    }
    if (cmd == L"keywords") {
        ctx.Error(L"'keywords' was replaced by 'agentredactor rules' and 'agentredactor packages' (e.g. rules add <package> keyword <text>). Run 'agentredactor help' for usage.");
        return 2;
    }
    if (cmd == L"packages") return CmdPackages(ctx);
    if (cmd == L"rules") return CmdRules(ctx);
    if (cmd == L"allowlist") return CmdAllowlist(ctx);
    if (cmd == L"prompt") return CmdPrompt(ctx);
    if (cmd == L"pii-types") return CmdPiiTypes(ctx);
    if (cmd == L"download-model") return CmdDownloadModel(ctx);
#if defined(__linux__)
    if (cmd == L"update") return CmdUpdate(ctx);
#endif
    // `engine run` / `engine stop` were removed from the CLI surface entirely;
    // engine lifecycle belongs to the GUI (spawn on startup, stop/lock on quit).

    ctx.Error(L"unknown command: " + cmd);
    PrintUsage(ctx);
    return 2;
}
