#include <cstdio>
#include "settings_manager.h"
#include "constants.h"
#include "logging.h"
#include "migrations/settings_migrator.h"
#include <chrono>
#include <ctime>
#include <fstream>

namespace AgentRedactor {

namespace {
#ifdef AR_APPSTORE
constexpr bool DEFAULT_START_ON_BOOT = false;
#else
constexpr bool DEFAULT_START_ON_BOOT = true;
#endif

std::vector<std::wstring> DefaultEnabledIdsForSettings(const json& settings) {
    std::vector<std::wstring> ids;
    for (const auto& pkg : BuildLibraryPackages(settings)) {
        if (pkg.defaultEnabled) ids.push_back(pkg.id);
    }
    return ids;
}
}

SettingsManager::SettingsManager(const std::filesystem::path& configDir) {
    if (configDir.empty()) {
        configDir_ = Utils::GetAppDataPath();
    } else {
        configDir_ = configDir;
    }
    Utils::CreateDirectoryRecursive(configDir_);
    settingsFile_ = configDir_ / SETTINGS_FILE;
    LoadSettings();
    // Run schema migrations. A file reset after corruption is schema-current
    // (empty), so the migrator only stamps settings_version there.
    if (SettingsMigrator::MigrateInPlace(settings_, [](const std::wstring& msg) {
            LOG_LIFECYCLE(msg);
        })) {
        SaveSettings();
    }
    if (!settings_.contains("start_on_boot")) {
        settings_["start_on_boot"] = DEFAULT_START_ON_BOOT;
        SaveSettings();
    }
    // NOTE: the legacy verbose_logging -> logging_enabled rename lives in
    // migration 1 -> 2 (src/migrations/settings_migrator.cpp), not here.
    if (!settings_.contains("logging_enabled")) {
        settings_["logging_enabled"] = false;
        SaveSettings();
    }
    if (!settings_.contains("app_language")) {
        settings_["app_language"] = "";
        SaveSettings();
    }
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        PostDecryptMaintenanceLocked();
    }
}

bool SettingsManager::IsStartOnBoot() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (settings_.contains("start_on_boot")) return settings_["start_on_boot"].get<bool>();
    return DEFAULT_START_ON_BOOT;
}

void SettingsManager::SetStartOnBoot(bool enabled) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    settings_["start_on_boot"] = enabled;
    SaveSettings();
}

std::wstring SettingsManager::GetOnnxProvider() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (settings_.contains("onnx_provider")) return Utils::Utf8ToWide(settings_["onnx_provider"].get<std::string>());
    return L"auto";
}

void SettingsManager::SetOnnxProvider(const std::wstring& provider) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    settings_["onnx_provider"] = Utils::WideToUtf8(provider);
    SaveSettings();
}

bool SettingsManager::IsLoggingEnabled() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (settings_.contains("logging_enabled")) return settings_["logging_enabled"].get<bool>();
    return false;
}

void SettingsManager::SetLoggingEnabled(bool enabled) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    settings_["logging_enabled"] = enabled;
    SaveSettings();
}

std::wstring SettingsManager::GetAppLanguage() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (settings_.contains("app_language")) return Utils::Utf8ToWide(settings_["app_language"].get<std::string>());
    return L"";
}

void SettingsManager::SetAppLanguage(const std::wstring& language) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    settings_["app_language"] = Utils::WideToUtf8(language);
    SaveSettings();
}

std::vector<ApiKeyProfile> SettingsManager::GetProfiles() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::vector<ApiKeyProfile> profiles;
    if (settings_.contains("profiles")) {
        for (const auto& p : settings_["profiles"]) {
            profiles.push_back(ApiKeyProfile::FromJson(p));
        }
    }
    return profiles;
}

void SettingsManager::SetProfiles(const std::vector<ApiKeyProfile>& profiles) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    json oldProfiles = settings_.value("profiles", json::array());
    json arr = json::array();
    for (const auto& p : profiles) {
        json pj;
        p.ToJson(pj);
        // If decryption failed for a sensitive field, keep the existing encrypted
        // blob instead of replacing it with an encrypted empty string.
        if (p.apiKeyUnavailable || p.keywordsUnavailable || p.regexPatternsUnavailable || p.allowlistUnavailable) {
            const json* old = nullptr;
            for (const auto& o : oldProfiles) {
                if (o.value("id", std::string()) == Utils::WideToUtf8(p.id)) {
                    old = &o;
                    break;
                }
            }
            if (old) {
                if (p.apiKeyUnavailable && old->contains("api_key")) {
                    pj["api_key"] = (*old)["api_key"];
                }
                if (p.keywordsUnavailable && old->contains("keywords")) {
                    pj["keywords"] = (*old)["keywords"];
                }
                if (p.regexPatternsUnavailable && old->contains("regex_patterns")) {
                    pj["regex_patterns"] = (*old)["regex_patterns"];
                }
                if (p.allowlistUnavailable && old->contains("allowlist")) {
                    pj["allowlist"] = (*old)["allowlist"];
                }
            }
        }
        arr.push_back(std::move(pj));
    }
    settings_["profiles"] = arr;
    SaveSettings();
}

void SettingsManager::AddProfile(const ApiKeyProfile& profile) {
    ApiKeyProfile p = profile;
    p.rulePackagesMigrated = true;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        EnsureOfficialLibrarySeededLocked(true);
    }
    if (p.enabledPackageIds.empty()) {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        p.enabledPackageIds = DefaultEnabledIdsForSettings(settings_);
    }
    auto profiles = GetProfiles();
    profiles.push_back(p);
    SetProfiles(profiles);
}

void SettingsManager::UpdateProfile(const ApiKeyProfile& profile) {
    auto profiles = GetProfiles();
    for (auto& p : profiles) {
        if (p.id == profile.id) {
            p = profile;
            break;
        }
    }
    SetProfiles(profiles);
}

void SettingsManager::RemoveProfile(const std::wstring& id) {
    auto profiles = GetProfiles();
    profiles.erase(std::remove_if(profiles.begin(), profiles.end(),
        [&id](const ApiKeyProfile& p) { return p.id == id; }), profiles.end());
    SetProfiles(profiles);
}

std::optional<ApiKeyProfile> SettingsManager::GetProfileById(const std::wstring& id) const {
    auto profiles = GetProfiles();
    for (const auto& p : profiles) {
        if (p.id == id) return p;
    }
    return std::nullopt;
}

std::optional<ApiKeyProfile> SettingsManager::GetProfileByPort(int port) const {
    auto profiles = GetProfiles();
    for (const auto& p : profiles) {
        if (p.port == port) return p;
    }
    return std::nullopt;
}

std::optional<ApiKeyProfile> SettingsManager::GetProxyProfileByPort(int port) {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (secureStorage_.IsMasterPasswordEnabled() && !secureStorage_.IsInitialized()) {
        for (const auto& p : proxyRuntimeProfiles_) if (p.port == port) return p;
        return std::nullopt;
    }
    if (settings_.contains("profiles") && settings_["profiles"].is_array()) {
        for (const auto& pj : settings_["profiles"]) {
            if (!pj.is_object() || !pj.contains("port") || !pj["port"].is_number_integer()) continue;
            if (pj["port"].get<int>() != port) continue;
            ApiKeyProfile p = ApiKeyProfile::FromJson(pj);
            p.resolvedRules = ComputeEffectiveRulesLocked(pj);
            p.resolvedRulesSet = true;
            return p;
        }
    }
    return std::nullopt;
}

std::optional<ApiKeyProfile> SettingsManager::GetEffectiveProfileById(const std::wstring& id) {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (settings_.contains("profiles") && settings_["profiles"].is_array()) {
        for (const auto& pj : settings_["profiles"]) {
            if (!pj.is_object() || !pj.contains("id") || !pj["id"].is_string() ||
                pj["id"].get<std::string>() != Utils::WideToUtf8(id)) continue;
            ApiKeyProfile p = ApiKeyProfile::FromJson(pj);
            p.resolvedRules = ComputeEffectiveRulesLocked(pj);
            p.resolvedRulesSet = true;
            return p;
        }
    }
    return std::nullopt;
}

std::vector<PackRule> SettingsManager::ComputeEffectiveRulesLocked(const json& profileJson) const {
    auto packages = BuildLibraryPackages(settings_);
    std::set<std::wstring> enabledIds;
    if (profileJson.contains("enabled_package_ids") && profileJson["enabled_package_ids"].is_array()) {
        for (const auto& v : profileJson["enabled_package_ids"]) {
            if (v.is_string()) enabledIds.insert(Utils::Utf8ToWide(v.get<std::string>()));
        }
    } else {
        for (const auto& id : DefaultEnabledIdsForSettings(settings_)) enabledIds.insert(id);
    }
    RuleJson overrides = RuleJson::object();
    if (profileJson.contains("rule_overrides") && profileJson["rule_overrides"].is_object()) {
        overrides = profileJson["rule_overrides"];
    }
    std::vector<PackRule> out;
    for (const auto& pkg : packages) {
        if (!enabledIds.count(pkg.id)) continue;
        for (const auto& r : pkg.rules) {
            std::string key = Utils::WideToUtf8(pkg.id + L"/" + r.id);
            bool effEnabled = r.enabled;
            auto it = overrides.find(key);
            if (it != overrides.end() && it->is_boolean()) effEnabled = it->get<bool>();
            if (!effEnabled) continue;
            PackRule copy = r;
            copy.enabled = true; // resolvedRules holds active rules only
            copy.packageId = pkg.id;
            out.push_back(std::move(copy));
        }
    }
    return out;
}

void SettingsManager::RefreshProxySnapshotLocked() {
    proxyRuntimeProfiles_.clear();
    if (secureStorage_.IsMasterPasswordEnabled() && !secureStorage_.IsInitialized()) return;
    if (!settings_.contains("profiles") || !settings_["profiles"].is_array()) return;
    for (const auto& pj : settings_["profiles"]) {
        if (!pj.is_object()) continue;
        ApiKeyProfile p = ApiKeyProfile::FromJson(pj);
        p.resolvedRules = ComputeEffectiveRulesLocked(pj);
        p.resolvedRulesSet = true;
        proxyRuntimeProfiles_.push_back(std::move(p));
    }
}

bool SettingsManager::PostDecryptMaintenanceLocked() {
    bool changed = ExtractLegacyRulesAfterDecryptLocked();
    bool seeded = EnsureOfficialLibrarySeededLocked(false);
    if (changed || seeded) {
        SaveSettings();
    } else {
        RefreshProxySnapshotLocked();
    }
    return changed || seeded;
}

bool SettingsManager::EnsureOfficialLibrarySeededLocked(bool ensureCustomDefault) {
    bool changed = false;
    if (settings_.contains("builtin_customizations")) {
        settings_.erase("builtin_customizations");
        changed = true;
    }
    if (settings_.contains("hide_implicit_custom_rules")) {
        settings_.erase("hide_implicit_custom_rules");
        changed = true;
    }
    if (!settings_.contains("installed_official_package_ids") || !settings_["installed_official_package_ids"].is_array()) {
        json arr = json::array();
        for (const auto& b : GetBuiltinPackages()) {
            if (b.defaultInstalled) arr.push_back(RuleWideToUtf8(b.id));
        }
        settings_["installed_official_package_ids"] = arr;
        changed = true;
    }
    bool customDeleted = settings_.contains("custom_default_deleted") && settings_["custom_default_deleted"].is_boolean() &&
        settings_["custom_default_deleted"].get<bool>();
    if (!customDeleted) {
        bool cpPlain = !settings_.contains("custom_packages") || settings_["custom_packages"].is_array();
        bool hasProfiles = settings_.contains("profiles") && settings_["profiles"].is_array() && !settings_["profiles"].empty();
        if (cpPlain && (hasProfiles || ensureCustomDefault)) {
            json arr = settings_.contains("custom_packages") && settings_["custom_packages"].is_array()
                ? settings_["custom_packages"] : json::array();
            bool exists = false;
            for (const auto& c : arr) {
                if (c.is_object() && c.contains("id") && c["id"].is_string() &&
                    c["id"].get<std::string>() == "user.custom.default") { exists = true; break; }
            }
            if (!exists) {
                arr.push_back({
                    {"id", "user.custom.default"}, {"name", "Custom rules"},
                    {"version", "1.0.0"}, {"default_enabled", true}, {"rules", json::array()}
                });
                settings_["custom_packages"] = arr;
                changed = true;
            }
        }
    }
    return changed;
}

bool SettingsManager::ExtractLegacyRulesAfterDecryptLocked() {
    if (!settings_.contains("profiles") || !settings_["profiles"].is_array()) return false;
    bool changed = false;
    for (auto& pj : settings_["profiles"]) {
        if (!pj.is_object()) continue;
        if (pj.contains("rule_packages_migrated") && pj["rule_packages_migrated"].is_boolean() &&
            pj["rule_packages_migrated"].get<bool>()) continue;
        auto ready = [&](const char* k) { return !pj.contains(k) || pj[k].is_array(); };
        if (!ready("keywords") || !ready("regex_patterns")) continue; // still encrypted or decrypt failed

        struct LegacyItem { PackRule rule; bool enabled; };
        std::vector<LegacyItem> items;
        if (pj.contains("keywords") && pj["keywords"].is_array()) {
            for (const auto& k : pj["keywords"]) {
                if (!k.is_object() || !k.contains("text") || !k["text"].is_string()) continue;
                PackRule r;
                r.type = L"keyword";
                r.value = RuleTrim(RuleUtf8ToWide(k["text"].get<std::string>()));
                if (r.value.empty()) continue;
                r.caseSensitive = k.contains("case_sensitive") && k["case_sensitive"].is_boolean() ? k["case_sensitive"].get<bool>() : true;
                r.wholeWord = false;
                bool en = k.contains("enabled") && k["enabled"].is_boolean() ? k["enabled"].get<bool>() : true;
                items.push_back({r, en});
            }
        }
        if (pj.contains("regex_patterns") && pj["regex_patterns"].is_array()) {
            for (const auto& p : pj["regex_patterns"]) {
                if (!p.is_object() || !p.contains("pattern") || !p["pattern"].is_string()) continue;
                PackRule r;
                r.type = L"regex";
                std::wstring pat = RuleTrim(RuleUtf8ToWide(p["pattern"].get<std::string>()));
                if (pat.empty()) continue;
                ParsedRegex pr = ParseRegexPattern(pat);
                r.value = std::wstring(L"(?i)") + (pr.ok ? pr.body : RuleNormalizeBraces(pat));
                r.group = 0;
                bool en = p.contains("enabled") && p["enabled"].is_boolean() ? p["enabled"].get<bool>() : true;
                items.push_back({r, en});
            }
        }

        json* defPkg = nullptr;
        if (settings_.contains("custom_packages") && settings_["custom_packages"].is_array()) {
            for (auto& c : settings_["custom_packages"]) {
                if (c.is_object() && c.contains("id") && c["id"].is_string() &&
                    c["id"].get<std::string>() == "user.custom.default") { defPkg = &c; break; }
            }
        }
        if (!items.empty() && !defPkg) {
            if (!settings_.contains("custom_packages") || !settings_["custom_packages"].is_array()) {
                settings_["custom_packages"] = json::array();
            }
            json pkgj = {
                {"id", "user.custom.default"}, {"name", "Custom rules"},
                {"version", "1.0.0"}, {"default_enabled", true}, {"rules", json::array()}
            };
            settings_["custom_packages"].push_back(pkgj);
            defPkg = &settings_["custom_packages"].back();
        }

        std::map<std::wstring, std::wstring> existingIds;
        if (defPkg) {
            if (!defPkg->contains("rules") || !(*defPkg)["rules"].is_array()) (*defPkg)["rules"] = json::array();
            for (auto& rj : (*defPkg)["rules"]) {
                PackRule er;
                std::string eerr;
                if (PackRuleFromJson(rj, er, eerr, false)) {
                    if (er.id.empty()) { er.id = RuleGenerateUuid(); rj["id"] = RuleWideToUtf8(er.id); }
                    existingIds[CanonicalRuleKey(er)] = er.id;
                }
            }
        }

        json ovj = json::object();
        std::map<std::wstring, bool> recorded;
        for (auto& it : items) {
            std::wstring ck = CanonicalRuleKey(it.rule);
            std::wstring rid;
            auto found = existingIds.find(ck);
            if (found != existingIds.end()) rid = found->second;
            else {
                rid = RuleGenerateUuid();
                it.rule.id = rid;
                it.rule.enabled = false; // base off; each legacy profile carries explicit overrides
                if (defPkg) (*defPkg)["rules"].push_back(PackRuleToJson(it.rule, true));
                existingIds[ck] = rid;
            }
            if (!recorded.count(rid)) {
                recorded[rid] = it.enabled;
                ovj[Utils::WideToUtf8(std::wstring(CUSTOM_DEFAULT_PACKAGE_ID) + L"/" + rid)] = it.enabled;
            }
        }

        pj["keywords"] = json::array();
        pj["regex_patterns"] = json::array();
        pj["enabled_package_ids"] = json::array({RuleWideToUtf8(CUSTOM_DEFAULT_PACKAGE_ID)});
        pj["rule_overrides"] = ovj;
        pj["rule_packages_migrated"] = true;
        if (!pj.contains("allowlist_enabled") || !pj["allowlist_enabled"].is_boolean()) pj["allowlist_enabled"] = true;
        changed = true;
    }
    return changed;
}

// ============================================================================
// SecureStorage integration
// ============================================================================

bool SettingsManager::IsMasterPasswordEnabled() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return secureStorage_.IsMasterPasswordEnabled();
}

bool SettingsManager::IsUnlocked() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return secureStorage_.IsInitialized();
}

bool SettingsManager::IsHelloEnabled() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return secureStorage_.IsHelloEnabled();
}

#ifdef _WIN32
bool SettingsManager::EnableMasterPassword() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!secureStorage_.EnableMasterPassword()) return false;
    settings_["master_password"] = secureStorage_.GetConfig();
    SaveSettings();
    return true;
}
#else
bool SettingsManager::EnableMasterPassword(const std::wstring& password) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!secureStorage_.EnableMasterPassword(password)) return false;
    settings_["master_password"] = secureStorage_.GetConfig();
    SaveSettings();
    return true;
}
#endif

void SettingsManager::DisableMasterPassword() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    secureStorage_.DisableMasterPassword();
    settings_["master_password"] = secureStorage_.GetConfig();
    SaveSettings();
}

#ifdef _WIN32
bool SettingsManager::UnlockWithHello() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!secureStorage_.IsMasterPasswordEnabled()) return true;
    if (!secureStorage_.UnlockWithHello()) return false;
    DecryptSensitiveFields();
    PostDecryptMaintenanceLocked();
    return true;
}
#else
bool SettingsManager::UnlockWithPassword(const std::wstring& password) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!secureStorage_.IsMasterPasswordEnabled()) return true;
    if (!secureStorage_.UnlockWithPassword(password)) return false;
    DecryptSensitiveFields();
    PostDecryptMaintenanceLocked();
    return true;
}
#endif

void SettingsManager::Lock() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!secureStorage_.IsMasterPasswordEnabled()) return;
    RefreshProxySnapshotLocked();
    EncryptSensitiveFields();
    secureStorage_.Lock();
}

// ============================================================================
// Save / Load with encryption
// ============================================================================

void SettingsManager::EncryptSensitiveFields() {
    if (settings_.contains("custom_packages") && settings_["custom_packages"].is_array() && !settings_["custom_packages"].empty()) {
        auto& field = settings_["custom_packages"];
        field = secureStorage_.Encrypt(Utils::Utf8ToWide(field.dump()));
    }
    if (settings_.contains("profiles") && settings_["profiles"].is_array()) {
        for (auto& profile : settings_["profiles"]) {
            if (profile.contains("api_key") && profile["api_key"].is_string()) {
                auto& field = profile["api_key"];
                field = secureStorage_.Encrypt(Utils::Utf8ToWide(field.get<std::string>()));
            }
            if (profile.contains("keywords") && profile["keywords"].is_array() && !profile["keywords"].empty()) {
                auto& field = profile["keywords"];
                field = secureStorage_.Encrypt(Utils::Utf8ToWide(field.dump()));
            }
            if (profile.contains("regex_patterns") && profile["regex_patterns"].is_array() && !profile["regex_patterns"].empty()) {
                auto& field = profile["regex_patterns"];
                field = secureStorage_.Encrypt(Utils::Utf8ToWide(field.dump()));
            }
            if (profile.contains("allowlist") && profile["allowlist"].is_array() && !profile["allowlist"].empty()) {
                auto& field = profile["allowlist"];
                field = secureStorage_.Encrypt(Utils::Utf8ToWide(field.dump()));
            }
        }
    }
}

void SettingsManager::DecryptSensitiveFields() {
    auto decryptArrayOrObject = [&](json& field, bool wantObject) {
        if (!field.is_object() || !field.contains("_enc")) return;
        auto decrypted = secureStorage_.Decrypt(field);
        if (!decrypted) return;
        try {
            json parsed = json::parse(Utils::WideToUtf8(*decrypted));
            if ((wantObject && parsed.is_object()) || (!wantObject && parsed.is_array())) field = std::move(parsed);
        } catch (...) {}
    };

    if (settings_.contains("custom_packages")) decryptArrayOrObject(settings_["custom_packages"], false);

    if (settings_.contains("profiles") && settings_["profiles"].is_array()) {
        for (auto& profile : settings_["profiles"]) {
            if (profile.contains("api_key") && profile["api_key"].is_object() && profile["api_key"].contains("_enc")) {
                auto& field = profile["api_key"];
                auto decrypted = secureStorage_.Decrypt(field);
                if (decrypted) field = Utils::WideToUtf8(*decrypted);
            }
            if (profile.contains("keywords")) decryptArrayOrObject(profile["keywords"], false);
            if (profile.contains("regex_patterns")) decryptArrayOrObject(profile["regex_patterns"], false);
            if (profile.contains("allowlist")) decryptArrayOrObject(profile["allowlist"], false);
        }
    }
}

void SettingsManager::SaveSettings() {
    if (settings_.contains("custom_packages") && settings_["custom_packages"].is_array() && settings_["custom_packages"].empty()) {
        settings_.erase("custom_packages");
    }

    if (secureStorage_.IsMasterPasswordEnabled() && !secureStorage_.IsInitialized()) {
        bool plaintext = false;
        if (settings_.contains("custom_packages") && settings_["custom_packages"].is_array()) plaintext = true;
        if (settings_.contains("profiles") && settings_["profiles"].is_array()) {
            for (const auto& profile : settings_["profiles"]) {
                if ((profile.contains("api_key") && profile["api_key"].is_string()) ||
                    (profile.contains("keywords") && profile["keywords"].is_array() && !profile["keywords"].empty()) ||
                    (profile.contains("regex_patterns") && profile["regex_patterns"].is_array() && !profile["regex_patterns"].empty()) ||
                    (profile.contains("allowlist") && profile["allowlist"].is_array())) {
                    plaintext = true;
                    break;
                }
            }
        }
        if (plaintext) {
            LOG_LIFECYCLE(L"[SettingsManager] Refusing to save plaintext sensitive fields while locked");
            return;
        }
    }

    struct EncryptionGuard {
        SettingsManager* sm;
        EncryptionGuard(SettingsManager* s) : sm(s) { sm->EncryptSensitiveFields(); }
        ~EncryptionGuard() { sm->DecryptSensitiveFields(); }
    };

    try {
        {
            EncryptionGuard guard(this);
            std::ofstream file(settingsFile_);
            if (file) {
                file << settings_.dump(2);
            }
        }
    } catch (const std::exception& e) {
        LOGF_LIFECYCLE(L"[SettingsManager] Save error: %ls", Utils::Utf8ToWide(e.what()).c_str());
    }
    RefreshProxySnapshotLocked();
}

void SettingsManager::LoadSettings() {
    try {
        if (!Utils::FileExists(settingsFile_)) {
            settings_ = json::object();
            secureStorage_.Initialize(json::object());
            return;
        }
        std::ifstream file(settingsFile_);
        if (file) {
            file >> settings_;
        }

        // Initialize SecureStorage from master_password config
        json mpConfig;
        if (settings_.contains("master_password")) {
            mpConfig = settings_["master_password"];
        }
        secureStorage_.Initialize(mpConfig);

        // If protection is not enabled, decrypt immediately with DPAPI
        if (!secureStorage_.IsMasterPasswordEnabled()) {
            DecryptSensitiveFields();
        }
        // If protection is enabled, decryption is deferred until
        // UnlockWithHello is called (Windows Hello only).
    } catch (const std::exception& e) {
        LOGF_LIFECYCLE(L"[SettingsManager] Load error: %ls", Utils::Utf8ToWide(e.what()).c_str());
        BackupCorruptSettingsFile();
        settings_ = json::object();
        secureStorage_.Initialize(json::object());
    }
}

// Called before a corrupt settings file is reset to {}: copies the unreadable
// file to <name>.corrupt-<timestamp>.bak so user data is never silently
// destroyed. Never throws.
void SettingsManager::BackupCorruptSettingsFile() {
    try {
        if (settingsFile_.empty() || !Utils::FileExists(settingsFile_)) return;
        auto now = std::chrono::system_clock::now();
        std::time_t t = std::chrono::system_clock::to_time_t(now);
        std::tm tm{};
        localtime_s(&tm, &t);
        wchar_t stamp[32] = {};
        std::wcsftime(stamp, sizeof(stamp) / sizeof(stamp[0]), L"%Y%m%d-%H%M%S", &tm);
        auto backup = settingsFile_;
        backup += L".corrupt-";
        backup += stamp;
        backup += L".bak";
        std::error_code ec;
        std::filesystem::copy_file(settingsFile_, backup, ec);
        if (ec) {
            LOGF_LIFECYCLE(L"[SettingsManager] FAILED to back up corrupt settings file to %ls: %ls",
                backup.c_str(), Utils::Utf8ToWide(ec.message()).c_str());
        } else {
            LOGF_LIFECYCLE(L"[SettingsManager] Corrupt settings file backed up to %ls before reset",
                backup.c_str());
        }
    } catch (...) {
        LOG_LIFECYCLE(L"[SettingsManager] FAILED to back up corrupt settings file (unknown error)");
    }
}

bool RunLockedSettingsSelfTest() {
    try {
        SettingsManager settings({});
        ApiKeyProfile profile(L"locked-save");
        profile.id = L"locked-save";
        profile.port = 8080;
        profile.apiKey = L"sk-locked-save-selftest";
        profile.keywords = {{L"Locked keyword", false, true}};
        profile.regexPatterns = {{LR"(locked-\d+)", false, 0, L""}};
        settings.SetProfiles({profile});
#ifdef _WIN32
        if (!settings.EnableMasterPassword()) return false;
#else
        if (!settings.EnableMasterPassword(L"locked-save-selftest-password")) return false;
#endif
        settings.Lock();
        settings.SetStartOnBoot(false);
        settings.SetLoggingEnabled(true);
        settings.SetAppLanguage(L"en");

        auto readDisk = [&]() {
            json disk;
            std::ifstream f(settings.GetConfigDir() / SETTINGS_FILE);
            f >> disk;
            return disk;
        };
        json disk = readDisk();
        if (!disk.at("profiles").at(0).at("api_key").is_object() ||
            disk.at("profiles").at(0).at("api_key").value("_mode", "") != "aes") return false;
        if (!disk.at("profiles").at(0).at("keywords").is_object() ||
            !disk.at("profiles").at(0).at("keywords").contains("_enc")) return false;

#ifdef _WIN32
        if (!settings.UnlockWithHello()) return false;
#else
        if (!settings.UnlockWithPassword(L"locked-save-selftest-password")) return false;
#endif
        auto afterMig = settings.GetEffectiveProfileById(L"locked-save");
        if (!afterMig || afterMig->apiKey != L"sk-locked-save-selftest") return false;
        bool sawLegacyKw = false;
        for (const auto& r : afterMig->resolvedRules) if (r.value == L"Locked keyword" && r.caseSensitive == false) sawLegacyKw = true;
        if (!sawLegacyKw) return false;

        auto addRes = settings.AddPackageRule(CUSTOM_DEFAULT_PACKAGE_ID, {
            {"type", "keyword"}, {"value", "PackageSecret"}, {"enabled", true}, {"name", "Pkg rule"}
        });
        if (!addRes.Ok()) return false;
        auto allowRes = settings.AddAllowlistEntry(L"locked-save", {
            {"type", "keyword"}, {"value", "AllowMe"}, {"case_sensitive", false}, {"whole_word", true}
        });
        if (!allowRes.Ok()) return false;
        settings.Lock();

        auto lockedProxy = settings.GetProxyProfileByPort(8080);
        if (!lockedProxy || lockedProxy->apiKey != L"sk-locked-save-selftest") return false;
        bool lockedHasRule = false;
        for (const auto& r : lockedProxy->resolvedRules) if (r.value == L"PackageSecret") lockedHasRule = true;
        if (!lockedHasRule || lockedProxy->allowlist.size() != 1) return false;

        settings.SetStartOnBoot(true);
        settings.SetLoggingEnabled(false);
        disk = readDisk();
        for (const char* field : {"custom_packages"}) {
            if (!disk.contains(field) || !disk.at(field).is_object() ||
                disk.at(field).value("_mode", "") != "aes" || disk.at(field).value("_enc", "").empty()) return false;
        }
        const auto& allowSaved = disk.at("profiles").at(0).at("allowlist");
        if (!allowSaved.is_object() || allowSaved.value("_mode", "") != "aes") return false;
        if (!disk.at("profiles").at(0).at("api_key").is_object() ||
            disk.at("profiles").at(0).at("api_key").value("_mode", "") != "aes") return false;

#ifdef _WIN32
        if (!settings.UnlockWithHello()) return false;
#else
        if (!settings.UnlockWithPassword(L"locked-save-selftest-password")) return false;
#endif
        auto unlockedAgain = settings.GetEffectiveProfileById(L"locked-save");
        if (!unlockedAgain || unlockedAgain->allowlist.size() != 1 || unlockedAgain->allowlist[0].value != L"AllowMe") return false;
        bool foundPkgRule = false;
        for (const auto& r : unlockedAgain->resolvedRules) if (r.value == L"PackageSecret") foundPkgRule = true;
        if (!foundPkgRule) return false;

        SettingsManager restarted({});
        if (!restarted.IsMasterPasswordEnabled() || restarted.IsUnlocked()) return false;
        json rDisk;
        std::ifstream rf(restarted.GetConfigDir() / SETTINGS_FILE);
        rf >> rDisk;
        if (!rDisk.at("custom_packages").is_object() || rDisk.at("custom_packages").value("_mode", "") != "aes") return false;
#ifdef _WIN32
        if (!restarted.UnlockWithHello()) return false;
#else
        if (!restarted.UnlockWithPassword(L"locked-save-selftest-password")) return false;
#endif
        auto pr = restarted.GetEffectiveProfileById(L"locked-save");
        if (!pr || pr->apiKey != L"sk-locked-save-selftest" || pr->allowlist.size() != 1) return false;
        bool rHasKw = false, rHasPkg = false, rHasDisabledRegex = false;
        for (const auto& r : pr->resolvedRules) {
            if (r.value == L"Locked keyword") rHasKw = true;
            if (r.value == L"PackageSecret") rHasPkg = true;
            if (r.value.find(L"locked-") != std::wstring::npos) rHasDisabledRegex = true;
        }
        return rHasKw && rHasPkg && !rHasDisabledRegex;
    } catch (...) {
        return false;
    }
}

} // namespace AgentRedactor
