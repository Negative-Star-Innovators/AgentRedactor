#include "settings_manager.h"
#include "constants.h"
#include "utils.h"

#include <algorithm>
#include <set>

namespace AgentRedactor {
namespace {

RuleResult Ok(const RuleJson& body) {
    RuleResult r;
    r.status = 200;
    r.body = body;
    return r;
}

RuleResult OkOk() { return Ok(RuleJson::object({{"ok", true}})); }

RuleResult Err(int status, const std::string& code, const std::string& message) {
    RuleResult r;
    r.status = status;
    r.body = {{"error", code}, {"message", message}};
    return r;
}

std::string JStr(const json& j, const char* key, const std::string& def = "") {
    auto it = j.find(key);
    if (it != j.end() && it->is_string()) return it->get<std::string>();
    return def;
}

bool GetBool(const json& j, const char* key, bool def) {
    auto it = j.find(key);
    if (it != j.end() && it->is_boolean()) return it->get<bool>();
    return def;
}

json* ProfileById(json& settings, const std::wstring& id) {
    if (!settings.contains("profiles") || !settings["profiles"].is_array()) return nullptr;
    std::string uid = Utils::WideToUtf8(id);
    for (auto& p : settings["profiles"]) {
        if (p.is_object() && JStr(p, "id") == uid) return &p;
    }
    return nullptr;
}

const json* ProfileByIdConst(const json& settings, const std::wstring& id) {
    if (!settings.contains("profiles") || !settings["profiles"].is_array()) return nullptr;
    std::string uid = Utils::WideToUtf8(id);
    for (const auto& p : settings["profiles"]) {
        if (p.is_object() && JStr(p, "id") == uid) return &p;
    }
    return nullptr;
}

bool StringArrayContains(const json& arr, const std::wstring& value) {
    if (!arr.is_array()) return false;
    std::string v = Utils::WideToUtf8(value);
    for (const auto& x : arr) if (x.is_string() && x.get<std::string>() == v) return true;
    return false;
}

void StringArrayAdd(json& arr, const std::wstring& value) {
    if (!arr.is_array()) arr = json::array();
    if (!StringArrayContains(arr, value)) arr.push_back(Utils::WideToUtf8(value));
}

void StringArrayRemove(json& arr, const std::wstring& value) {
    if (!arr.is_array()) return;
    std::string v = Utils::WideToUtf8(value);
    for (auto it = arr.begin(); it != arr.end();) {
        if (it->is_string() && it->get<std::string>() == v) it = arr.erase(it);
        else ++it;
    }
}

bool RuleStorePlaintext(const json& settings) {
    if (settings.contains("custom_packages") &&
        (!settings["custom_packages"].is_array())) return false;
    if (settings.contains("builtin_customizations") &&
        (!settings["builtin_customizations"].is_object() || settings["builtin_customizations"].contains("_enc"))) return false;
    return true;
}

json CustomPkgToStorage(const RulePackage& p) {
    json out = p.extra.is_object() ? p.extra : json::object();
    out["id"] = RuleWideToUtf8(p.id);
    out["name"] = RuleWideToUtf8(p.name);
    if (!p.description.empty()) out["description"] = RuleWideToUtf8(p.description);
    else out.erase("description");
    out["version"] = RuleWideToUtf8(p.version.empty() ? L"1.0.0" : p.version);
    out["default_enabled"] = p.defaultEnabled;
    out["rules"] = json::array();
    for (const auto& r : p.rules) out["rules"].push_back(PackRuleToJson(r, false));
    return out;
}

const RulePackage* FindLibPackage(const std::vector<RulePackage>& pkgs, const std::wstring& id) {
    for (const auto& p : pkgs) if (p.id == id) return &p;
    return nullptr;
}

const PackRule* FindRuleIn(const std::vector<PackRule>& rules, const std::wstring& ruleId) {
    for (const auto& r : rules) if (r.id == ruleId) return &r;
    return nullptr;
}

const PackRule* FindBaseRule(const std::wstring& pkgId, const std::wstring& ruleId) {
    for (const auto& b : GetBuiltinPackages()) {
        if (b.id != pkgId) continue;
        return FindRuleIn(b.rules, ruleId);
    }
    return nullptr;
}

json* EnsureOverlayFor(json& settings, const std::wstring& pkgId, bool create) {
    if (!settings.contains("builtin_customizations") || !settings["builtin_customizations"].is_object() ||
        settings["builtin_customizations"].contains("_enc")) {
        if (!create) return nullptr;
        settings["builtin_customizations"] = json::object();
    }
    auto& map = settings["builtin_customizations"];
    std::string key = Utils::WideToUtf8(pkgId);
    if (!map.contains(key) || !map[key].is_object()) {
        if (!create) return nullptr;
        map[key] = {
            {"modifiedRules", json::object()},
            {"deletedRuleIds", json::array()},
            {"addedRules", json::array()}
        };
    }
    auto& ov = map[key];
    if (create) {
        if (!ov.contains("modifiedRules") || !ov["modifiedRules"].is_object()) ov["modifiedRules"] = json::object();
        if (!ov.contains("deletedRuleIds") || !ov["deletedRuleIds"].is_array()) ov["deletedRuleIds"] = json::array();
        if (!ov.contains("addedRules") || !ov["addedRules"].is_array()) ov["addedRules"] = json::array();
    }
    return &ov;
}

bool OverlayNonEmpty(const json& ov) {
    if (!ov.is_object()) return false;
    if (ov.contains("modifiedRules") && ov["modifiedRules"].is_object() && !ov["modifiedRules"].empty()) return true;
    if (ov.contains("deletedRuleIds") && ov["deletedRuleIds"].is_array() && !ov["deletedRuleIds"].empty()) return true;
    if (ov.contains("addedRules") && ov["addedRules"].is_array() && !ov["addedRules"].empty()) return true;
    return false;
}

json* EnsureMaterializedCustom(json& settings, const std::wstring& id, const RulePackage& libView) {
    if (!settings.contains("custom_packages") || !settings["custom_packages"].is_array()) {
        settings["custom_packages"] = json::array();
    }
    auto& arr = settings["custom_packages"];
    std::string key = Utils::WideToUtf8(id);
    for (auto& c : arr) {
        if (c.is_object() && JStr(c, "id") == key) return &c;
    }
    arr.push_back(CustomPkgToStorage(libView));
    if (id == CUSTOM_DEFAULT_PACKAGE_ID && settings.contains("hide_implicit_custom_rules")) {
        settings.erase("hide_implicit_custom_rules");
    }
    return &arr.back();
}

bool NameInUse(const json& settings, const std::wstring& name, const std::wstring& excludeId, std::wstring* collidingName = nullptr) {
    auto pkgs = BuildLibraryPackages(settings);
    std::wstring target = RuleLowerAscii(RuleTrim(name));
    for (const auto& p : pkgs) {
        if (p.id == excludeId) continue;
        if (RuleLowerAscii(p.name) == target) {
            if (collidingName) *collidingName = p.name;
            return true;
        }
    }
    return false;
}

std::wstring DedupePackageName(const json& settings, const std::wstring& base, const std::wstring& excludeId) {
    std::wstring clean = RuleTrim(base);
    if (clean.empty()) clean = L"Package";
    if (!NameInUse(settings, clean, excludeId)) return clean;
    for (int n = 2; n < 10000; ++n) {
        std::wstring suffix = L" (" + std::to_wstring(n) + L")";
        std::wstring stem = clean;
        if (stem.size() + suffix.size() > 100) stem = stem.substr(0, 100 - suffix.size());
        std::wstring cand = stem + suffix;
        if (!NameInUse(settings, cand, excludeId)) return cand;
    }
    return clean + L" " + RuleGenerateUuid().substr(0, 8);
}

void RemoveRuleOverrideEverywhere(json& settings, const std::wstring& pkgId, const std::wstring& ruleId) {
    if (!settings.contains("profiles") || !settings["profiles"].is_array()) return;
    std::string key = Utils::WideToUtf8(pkgId + L"/" + ruleId);
    for (auto& p : settings["profiles"]) {
        if (p.is_object() && p.contains("rule_overrides") && p["rule_overrides"].is_object()) {
            p["rule_overrides"].erase(key);
        }
    }
}

void RemoveAllPackageOverridesEverywhere(json& settings, const std::wstring& pkgId) {
    if (!settings.contains("profiles") || !settings["profiles"].is_array()) return;
    std::string prefix = Utils::WideToUtf8(pkgId) + "/";
    for (auto& p : settings["profiles"]) {
        if (!p.is_object() || !p.contains("rule_overrides") || !p["rule_overrides"].is_object()) continue;
        auto& ov = p["rule_overrides"];
        for (auto it = ov.begin(); it != ov.end();) {
            if (it.key().compare(0, prefix.size(), prefix) == 0) it = ov.erase(it);
            else ++it;
        }
    }
}

RuleJson RuleWithProfileState(const PackRule& r, bool modifiedFlag, const json* profileJson) {
    RuleJson j = PackRuleToJson(r, false);
    j["modifiedFromDefault"] = modifiedFlag;
    if (profileJson && profileJson->contains("rule_overrides") && (*profileJson)["rule_overrides"].is_object()) {
        std::string key = Utils::WideToUtf8(r.packageId + L"/" + r.id);
        auto it = (*profileJson)["rule_overrides"].find(key);
        j["overriddenForProfile"] = (it != (*profileJson)["rule_overrides"].end() && it->is_boolean());
        j["enabledForProfile"] = (j["overriddenForProfile"].get<bool>() ? it->get<bool>() : r.enabled);
    } else {
        j["overriddenForProfile"] = false;
        j["enabledForProfile"] = r.enabled;
    }
    return j;
}

std::vector<PackRule> WithPkgId(const std::vector<PackRule>& rules, const std::wstring& pkgId) {
    std::vector<PackRule> out = rules;
    for (auto& r : out) r.packageId = pkgId;
    return out;
}

RuleJson PackageMetaJson(const RulePackage& p, size_t enabledProfileCount, const json* profileJson,
    size_t enabledRuleCount) {
    bool enabledForProfile = false;
    size_t total = p.rules.size();
    if (profileJson) {
        if (profileJson->contains("enabled_package_ids")) {
            enabledForProfile = StringArrayContains((*profileJson)["enabled_package_ids"], p.id);
        }
    }
    RuleJson j = {
        {"id", RuleWideToUtf8(p.id)},
        {"name", RuleWideToUtf8(p.name)},
        {"description", RuleWideToUtf8(p.description)},
        {"version", RuleWideToUtf8(p.version)},
        {"origin", p.builtin ? "builtin" : "custom"},
        {"builtin", p.builtin},
        {"regexDialect", "ecmascript"},
        {"defaultEnabled", p.defaultEnabled},
        {"ruleCount", total},
        {"enabledRuleCountForProfile", enabledRuleCount},
        {"enabledProfileCount", enabledProfileCount},
        {"enabledForProfile", enabledForProfile},
        {"customized", false}
    };
    return j;
}

size_t CountProfilesWithPackage(const json& settings, const std::wstring& pkgId) {
    size_t count = 0;
    if (settings.contains("profiles") && settings["profiles"].is_array()) {
        for (const auto& p : settings["profiles"]) {
            if (p.is_object() && p.contains("enabled_package_ids") && StringArrayContains(p["enabled_package_ids"], pkgId)) ++count;
        }
    }
    return count;
}

RuleJson MetadataWithFlags(const json& settings, const RulePackage& p, const json* profileJson) {
    size_t effEnabledCount = 0;
    if (profileJson) {
        RuleJson ov = profileJson->value("rule_overrides", json::object());
        if (!ov.is_object()) ov = json::object();
        for (const auto& r : p.rules) {
            std::string key = Utils::WideToUtf8(p.id + L"/" + r.id);
            bool en = r.enabled;
            auto it = ov.find(key);
            if (it != ov.end() && it->is_boolean()) en = it->get<bool>();
            if (en) ++effEnabledCount;
        }
    } else {
        for (const auto& r : p.rules) if (r.enabled) ++effEnabledCount;
    }
    RuleJson j = PackageMetaJson(p, CountProfilesWithPackage(settings, p.id), profileJson, effEnabledCount);
    if (p.builtin) {
        if (settings.contains("builtin_customizations") && settings["builtin_customizations"].is_object()) {
            auto& cmap = settings["builtin_customizations"];
            auto it = cmap.find(Utils::WideToUtf8(p.id));
            if (it != cmap.end()) j["customized"] = OverlayNonEmpty(*it);
        }
    }
    return j;
}

bool ValidateUpstreamUrlSimple(const std::wstring& raw, std::wstring& err) {
    std::wstring url = RuleTrim(raw);
    std::wstring lower = RuleLowerAscii(url);
    if (url.empty()) { err = L"Upstream URL must not be empty"; return false; }
    if (lower.rfind(L"http://", 0) != 0 && lower.rfind(L"https://", 0) != 0) {
        err = L"Upstream URL must start with http:// or https://";
        return false;
    }
    size_t hostStart = lower.find(L"://") + 3;
    size_t hostEnd = lower.find_first_of(L"/?", hostStart);
    if (hostEnd == std::wstring::npos) hostEnd = lower.size();
    if (hostStart >= hostEnd || (lower.substr(hostStart, hostEnd - hostStart).find(L".") == std::wstring::npos &&
        lower.substr(hostStart, hostEnd - hostStart) != L"localhost" &&
        lower.substr(hostStart, hostEnd - hostStart).find(L':') == std::wstring::npos &&
        lower.substr(hostStart, hostEnd - hostStart).find(L"127.") != 0)) {
        // Allow internal hostnames (e.g. ollama:11434 or my-host) - require non-empty non-space host.
        if (hostStart >= hostEnd || url.substr(hostStart, hostEnd - hostStart).find_first_of(L" \t") != std::wstring::npos) {
            err = L"Upstream URL must include a valid host";
            return false;
        }
    }
    return true;
}

} // namespace

RuleResult SettingsManager::PackagesOverview(const std::wstring& profileId) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    const json* profileJson = nullptr;
    if (!profileId.empty()) {
        profileJson = ProfileByIdConst(settings_, profileId);
        if (!profileJson) return Err(404, "profile_not_found", "Profile not found");
    }
    auto pkgs = OrderLibraryPackages(BuildLibraryPackages(settings_), settings_.value("package_order", json::array()));
    RuleJson arr = json::array();
    std::vector<RuleJson> enabledGroup, disabledGroup;
    for (const auto& p : pkgs) {
        RuleJson m = MetadataWithFlags(settings_, p, profileJson);
        if (profileJson) {
            if (m.value("enabledForProfile", false)) enabledGroup.push_back(m);
            else disabledGroup.push_back(m);
        } else {
            arr.push_back(m);
        }
    }
    if (profileJson) {
        for (auto& m : enabledGroup) arr.push_back(m);
        for (auto& m : disabledGroup) arr.push_back(m);
    }
    return Ok({{"packages", arr}, {"packageOrder", settings_.value("package_order", json::array())}});
}

RuleResult SettingsManager::PackageDetail(const std::wstring& packageId, const std::wstring& profileId) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    const json* profileJson = nullptr;
    if (!profileId.empty()) {
        profileJson = ProfileByIdConst(settings_, profileId);
        if (!profileJson) return Err(404, "profile_not_found", "Profile not found");
    }
    auto pkgs = BuildLibraryPackages(settings_);
    const RulePackage* p = FindLibPackage(pkgs, packageId);
    if (!p) return Err(404, "package_not_found", "Package not found");

    json modifiedIds = json::array();
    if (p->builtin && settings_.contains("builtin_customizations") && settings_["builtin_customizations"].is_object()) {
        auto& cmap = settings_["builtin_customizations"];
        auto it = cmap.find(Utils::WideToUtf8(packageId));
        if (it != cmap.end() && it->is_object() && it->contains("modifiedRules") && (*it)["modifiedRules"].is_object()) {
            for (const auto& kv : (*it)["modifiedRules"].items()) modifiedIds.push_back(kv.key());
        }
    }

    RuleJson rulesArr = json::array();
    std::vector<PackRule> withIds = WithPkgId(p->rules, p->id);
    for (const auto& r : withIds) {
        bool modFlag = p->builtin && StringArrayContains(modifiedIds, r.id);
        if (p->builtin && !FindBaseRule(p->id, r.id)) modFlag = true; // added rule
        rulesArr.push_back(RuleWithProfileState(r, modFlag, profileJson));
    }
    return Ok({{"package", MetadataWithFlags(settings_, *p, profileJson)}, {"rules", rulesArr}});
}

RuleResult SettingsManager::CreatePackage(const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!RuleStorePlaintext(settings_)) return Err(409, "rules_unavailable", "Package store could not be decrypted");
    std::wstring name = RuleTrim(RuleUtf8ToWide(JStr(body, "name")));
    if (name.empty()) return Err(400, "invalid_name", "Package name must not be empty");
    if (name.size() > 100 || name.find(L'\0') != std::wstring::npos) return Err(400, "invalid_name", "Package name exceeds 100 characters or contains NUL");
    std::wstring desc = RuleUtf8ToWide(JStr(body, "description"));
    if (desc.size() > 2000) return Err(400, "invalid_description", "Package description exceeds 2000 characters");

    std::wstring profileId = RuleUtf8ToWide(JStr(body, "profileId"));
    json* targetProfile = nullptr;
    if (!profileId.empty()) {
        targetProfile = ProfileById(settings_, profileId);
        if (!targetProfile) return Err(404, "profile_not_found", "Profile not found");
    }

    std::wstring duplicateFrom = RuleUtf8ToWide(JStr(body, "duplicateFromPackageId"));
    RulePackage pkg;
    pkg.id = RuleGenerateUuid();
    pkg.version = L"1.0.0";
    if (!duplicateFrom.empty()) {
        auto pkgs = BuildLibraryPackages(settings_);
        const RulePackage* src = FindLibPackage(pkgs, duplicateFrom);
        if (!src) return Err(404, "package_not_found", "Source package not found");
        name = DedupePackageName(settings_, name.empty() ? src->name : name, L"");
        pkg.name = name;
        pkg.description = body.contains("description") ? desc : src->description;
        pkg.rules = src->rules;
        for (auto& r : pkg.rules) r.id = RuleGenerateUuid();
    } else {
        if (NameInUse(settings_, name, L"")) return Err(409, "name_in_use", "A package with this name already exists");
        pkg.name = name;
        pkg.description = desc;
    }
    pkg.defaultEnabled = GetBool(body, "defaultEnabled", true);
    pkg.builtin = false;

    if (!settings_.contains("custom_packages") || !settings_["custom_packages"].is_array()) settings_["custom_packages"] = json::array();
    settings_["custom_packages"].push_back(CustomPkgToStorage(pkg));

    if (targetProfile) {
        bool enableOnProfile = GetBool(body, "enableOnProfile", true);
        if (enableOnProfile) {
            if (!targetProfile->contains("enabled_package_ids")) (*targetProfile)["enabled_package_ids"] = json::array();
            StringArrayAdd((*targetProfile)["enabled_package_ids"], pkg.id);
        }
        targetProfile->erase("hide_implicit_custom_rules");
    }
    if (duplicateFrom == CUSTOM_DEFAULT_PACKAGE_ID) settings_.erase("hide_implicit_custom_rules");
    SaveSettings();
    auto pkgs = BuildLibraryPackages(settings_);
    return Ok({{"package", MetadataWithFlags(settings_, *FindLibPackage(pkgs, pkg.id), targetProfile)}});
}

RuleResult SettingsManager::UpdatePackage(const std::wstring& packageId, const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!RuleStorePlaintext(settings_)) return Err(409, "rules_unavailable", "Package store could not be decrypted");
    auto pkgs = BuildLibraryPackages(settings_);
    const RulePackage* lib = FindLibPackage(pkgs, packageId);
    if (!lib) return Err(404, "package_not_found", "Package not found");
    if (lib->builtin) return Err(400, "builtin_metadata_readonly", "Built-in package name and description cannot be renamed");

    std::wstring newName = lib->name;
    std::wstring newDesc = lib->description;
    if (body.contains("name")) {
        if (!body["name"].is_string()) return Err(400, "invalid_name", "name must be a string");
        newName = RuleTrim(RuleUtf8ToWide(body["name"].get<std::string>()));
        if (newName.empty() || newName.size() > 100 || newName.find(L'\0') != std::wstring::npos) {
            return Err(400, "invalid_name", "Package name must be 1-100 characters");
        }
        if (NameInUse(settings_, newName, packageId)) return Err(409, "name_in_use", "A package with this name already exists");
    }
    if (body.contains("description")) {
        if (!body["description"].is_string()) return Err(400, "invalid_description", "description must be a string");
        newDesc = RuleUtf8ToWide(body["description"].get<std::string>());
        if (newDesc.size() > 2000) return Err(400, "invalid_description", "Description exceeds 2000 characters");
    }
    RulePackage updated = *lib;
    updated.name = newName;
    updated.description = newDesc;
    json* entry = EnsureMaterializedCustom(settings_, packageId, *lib);
    *entry = CustomPkgToStorage(updated);
    SaveSettings();
    auto after = BuildLibraryPackages(settings_);
    return Ok({{"package", MetadataWithFlags(settings_, *FindLibPackage(after, packageId), nullptr)}});
}

RuleResult SettingsManager::DeletePackage(const std::wstring& packageId) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!RuleStorePlaintext(settings_)) return Err(409, "rules_unavailable", "Package store could not be decrypted");
    auto pkgs = BuildLibraryPackages(settings_);
    const RulePackage* lib = FindLibPackage(pkgs, packageId);
    if (!lib) return Err(404, "package_not_found", "Package not found");
    if (lib->builtin) return Err(409, "builtin_not_deletable", "Built-in packages cannot be deleted; disable them instead");

    bool materialized = settings_.contains("custom_packages") && settings_["custom_packages"].is_array();
    bool removed = false;
    if (materialized) {
        auto& arr = settings_["custom_packages"];
        std::string key = Utils::WideToUtf8(packageId);
        for (auto it = arr.begin(); it != arr.end(); ++it) {
            if (it->is_object() && JStr(*it, "id") == key) { arr.erase(it); removed = true; break; }
        }
    }
    if (!removed && packageId == CUSTOM_DEFAULT_PACKAGE_ID) {
        settings_["hide_implicit_custom_rules"] = true;
    }
    RemoveAllPackageOverridesEverywhere(settings_, packageId);
    if (settings_.contains("profiles") && settings_["profiles"].is_array()) {
        for (auto& p : settings_["profiles"]) {
            if (p.is_object() && p.contains("enabled_package_ids")) StringArrayRemove(p["enabled_package_ids"], packageId);
        }
    }
    if (settings_.contains("package_order") && settings_["package_order"].is_array()) StringArrayRemove(settings_["package_order"], packageId);
    SaveSettings();
    return OkOk();
}

RuleResult SettingsManager::SetPackageEnabledForProfile(const std::wstring& profileId, const std::wstring& packageId, bool enabled) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    auto pkgs = BuildLibraryPackages(settings_);
    if (!FindLibPackage(pkgs, packageId)) return Err(404, "package_not_found", "Package not found");
    json* p = ProfileById(settings_, profileId);
    if (!p) return Err(404, "profile_not_found", "Profile not found");
    if (!p->contains("enabled_package_ids")) (*p)["enabled_package_ids"] = json::array();
    if (enabled) StringArrayAdd((*p)["enabled_package_ids"], packageId);
    else StringArrayRemove((*p)["enabled_package_ids"], packageId);
    SaveSettings();
    return Ok({{"ok", true}, {"enabledPackageIds", (*p)["enabled_package_ids"]}});
}

RuleResult SettingsManager::ReorderPackages(const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!body.contains("order") || !body["order"].is_array()) return Err(400, "invalid_order", "order must be an array");
    auto pkgs = BuildLibraryPackages(settings_);
    json newOrder = json::array();
    std::set<std::wstring> seen;
    for (const auto& v : body["order"]) {
        if (!v.is_string()) return Err(400, "invalid_order", "order entries must be package IDs");
        std::wstring id = RuleUtf8ToWide(v.get<std::string>());
        if (!FindLibPackage(pkgs, id)) return Err(400, "invalid_order", "Unknown package ID in order");
        if (seen.insert(id).second) newOrder.push_back(Utils::WideToUtf8(id));
    }
    json prev = settings_.value("package_order", json::array());
    if (prev.is_array()) {
        for (const auto& v : prev) if (v.is_string()) {
            std::wstring id = RuleUtf8ToWide(v.get<std::string>());
            if (seen.insert(id).second && FindLibPackage(pkgs, id)) newOrder.push_back(v);
        }
    }
    for (const auto& p : pkgs) {
        if (seen.insert(p.id).second) newOrder.push_back(RuleWideToUtf8(p.id));
    }
    settings_["package_order"] = newOrder;
    SaveSettings();
    return Ok({{"ok", true}, {"packageOrder", newOrder}});
}

RuleResult SettingsManager::ResetPackage(const std::wstring& packageId) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!RuleStorePlaintext(settings_)) return Err(409, "rules_unavailable", "Package store could not be decrypted");
    const auto& builtins = GetBuiltinPackages();
    bool isBuiltin = false;
    for (const auto& b : builtins) if (b.id == packageId) isBuiltin = true;
    if (!isBuiltin) return Err(400, "not_builtin", "Reset to default applies to built-in packages only");
    if (settings_.contains("builtin_customizations") && settings_["builtin_customizations"].is_object()) {
        settings_["builtin_customizations"].erase(Utils::WideToUtf8(packageId));
    }
    RemoveAllPackageOverridesEverywhere(settings_, packageId);
    SaveSettings();
    return OkOk();
}

RuleResult SettingsManager::AddPackageRule(const std::wstring& packageId, const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!RuleStorePlaintext(settings_)) return Err(409, "rules_unavailable", "Package store could not be decrypted");
    auto pkgs = BuildLibraryPackages(settings_);
    const RulePackage* lib = FindLibPackage(pkgs, packageId);
    if (!lib) return Err(404, "package_not_found", "Package not found");

    json ruleBody = body;
    ruleBody.erase("profileId");
    ruleBody.erase("enabledForProfile");
    ruleBody.erase("id");
    PackRule r;
    std::string err;
    if (!PackRuleFromJson(ruleBody, r, err, false)) return Err(400, "invalid_rule", err);
    r.id = RuleGenerateUuid();
    if (!ValidatePackRuleFields(r, err)) return Err(400, "invalid_rule", err);
    if (r.type == L"regex") {
        ParsedRegex pr = ParseRegexPattern(r.value);
        if (pr.ok) r.value = (pr.icase ? std::wstring(L"(?i)") : std::wstring()) + pr.body;
    }

    for (const auto& existing : lib->rules) {
        if (CanonicalRuleKey(existing) == CanonicalRuleKey(r)) {
            return Err(409, "duplicate_rule", "This entry already exists in the package");
        }
    }

    json* profile = nullptr;
    std::wstring profileId = RuleUtf8ToWide(JStr(body, "profileId"));
    bool hasProfileOverride = body.contains("enabledForProfile") && body["enabledForProfile"].is_boolean();
    if (!profileId.empty() || hasProfileOverride) {
        if (profileId.empty()) return Err(400, "invalid_profile", "profileId is required with enabledForProfile");
        profile = ProfileById(settings_, profileId);
        if (!profile) return Err(404, "profile_not_found", "Profile not found");
    }

    const bool explicitEnabled = body.contains("enabled");
    const bool scopeToProfileOnly = (!explicitEnabled && !hasProfileOverride && profile != nullptr);
    if (scopeToProfileOnly) r.enabled = false;

    if (lib->builtin) {
        json* ov = EnsureOverlayFor(settings_, packageId, true);
        (*ov)["addedRules"].push_back(PackRuleToJson(r, false));
    } else {
        json* entry = EnsureMaterializedCustom(settings_, packageId, *lib);
        if (!entry->contains("rules") || !(*entry)["rules"].is_array()) (*entry)["rules"] = json::array();
        (*entry)["rules"].push_back(PackRuleToJson(r, true));
    }
    if (profile && (hasProfileOverride || scopeToProfileOnly)) {
        if (!profile->contains("rule_overrides")) (*profile)["rule_overrides"] = json::object();
        (*profile)["rule_overrides"][Utils::WideToUtf8(packageId + L"/" + r.id)] =
            hasProfileOverride ? body["enabledForProfile"].get<bool>() : true;
    }
    r.packageId = packageId;
    SaveSettings();
    return Ok({{"rule", RuleWithProfileState(r, true, profile)}});
}

RuleResult SettingsManager::UpdatePackageRule(const std::wstring& packageId, const std::wstring& ruleId, const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!RuleStorePlaintext(settings_)) return Err(409, "rules_unavailable", "Package store could not be decrypted");
    auto pkgs = BuildLibraryPackages(settings_);
    const RulePackage* lib = FindLibPackage(pkgs, packageId);
    if (!lib) return Err(404, "package_not_found", "Package not found");
    const PackRule* cur = FindRuleIn(lib->rules, ruleId);
    if (!cur) return Err(404, "rule_not_found", "Rule not found in package");
    if (body.contains("type") && (!body["type"].is_string() || RuleUtf8ToWide(body["type"].get<std::string>()) != cur->type)) {
        return Err(400, "invalid_type_change", "Rule type cannot be changed; remove and add a new rule");
    }
    if (cur->type == L"regex" && (body.contains("case_sensitive") || body.contains("whole_word"))) {
        return Err(400, "invalid_rule", "Regex rules do not use case_sensitive/whole_word");
    }

    RuleJson merged = PackRuleToJson(*cur, false);
    for (const char* k : {"value", "name", "description", "group"}) {
        if (body.contains(k)) merged[k] = body[k];
    }
    if (body.contains("case_sensitive")) merged["case_sensitive"] = body["case_sensitive"];
    if (body.contains("whole_word")) merged["whole_word"] = body["whole_word"];
    if (body.contains("validator")) {
        if (body["validator"].is_null()) merged.erase("validator");
        else merged["validator"] = body["validator"];
    }

    PackRule updated;
    std::string err;
    if (!PackRuleFromJson(merged, updated, err, true)) return Err(400, "invalid_rule", err);
    updated.id = ruleId;
    if (!ValidatePackRuleFields(updated, err)) return Err(400, "invalid_rule", err);
    if (updated.type == L"regex") {
        ParsedRegex pr = ParseRegexPattern(updated.value);
        if (pr.ok) updated.value = (pr.icase ? std::wstring(L"(?i)") : std::wstring()) + pr.body;
    }
    for (const auto& other : lib->rules) {
        if (other.id != ruleId && CanonicalRuleKey(other) == CanonicalRuleKey(updated)) {
            return Err(409, "duplicate_rule", "This entry already exists in the package");
        }
    }

    if (lib->builtin) {
        if (const PackRule* baseR = FindBaseRule(packageId, ruleId); baseR != nullptr) {
            json* ov = EnsureOverlayFor(settings_, packageId, true);
            (*ov)["modifiedRules"][Utils::WideToUtf8(ruleId)] = PackRuleToJson(updated, false);
            StringArrayRemove((*ov)["deletedRuleIds"], ruleId);
        } else {
            json* ov = EnsureOverlayFor(settings_, packageId, true);
            for (auto& aj : (*ov)["addedRules"]) {
                if (JStr(aj, "id") == Utils::WideToUtf8(ruleId)) aj = PackRuleToJson(updated, false);
            }
        }
    } else {
        json* entry = EnsureMaterializedCustom(settings_, packageId, *lib);
        for (auto& rj : (*entry)["rules"]) {
            if (JStr(rj, "id") == Utils::WideToUtf8(ruleId)) rj = PackRuleToJson(updated, false);
        }
    }
    updated.packageId = packageId;
    SaveSettings();
    const json* profileJson = nullptr;
    std::wstring pid = RuleUtf8ToWide(JStr(body, "profileId"));
    if (!pid.empty()) profileJson = ProfileById(settings_, pid);
    bool modFlag = lib->builtin;
    return Ok({{"rule", RuleWithProfileState(updated, modFlag, profileJson)}});
}

RuleResult SettingsManager::SetPackageRuleEnabled(const std::wstring& packageId, const std::wstring& ruleId, const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!RuleStorePlaintext(settings_)) return Err(409, "rules_unavailable", "Package store could not be decrypted");
    if (!body.contains("enabled") || !body["enabled"].is_boolean()) return Err(400, "invalid_rule", "enabled must be boolean");
    bool enabled = body["enabled"].get<bool>();
    auto pkgs = BuildLibraryPackages(settings_);
    const RulePackage* lib = FindLibPackage(pkgs, packageId);
    if (!lib) return Err(404, "package_not_found", "Package not found");
    const PackRule* cur = FindRuleIn(lib->rules, ruleId);
    if (!cur) return Err(404, "rule_not_found", "Rule not found in package");

    std::wstring profileId = RuleUtf8ToWide(JStr(body, "profileId"));
    if (!profileId.empty()) {
        json* p = ProfileById(settings_, profileId);
        if (!p) return Err(404, "profile_not_found", "Profile not found");
        if (!p->contains("rule_overrides") || !(*p)["rule_overrides"].is_object()) (*p)["rule_overrides"] = json::object();
        (*p)["rule_overrides"][Utils::WideToUtf8(packageId + L"/" + ruleId)] = enabled;
        PackRule copy = *cur;
        copy.packageId = packageId;
        SaveSettings();
        return Ok({{"rule", RuleWithProfileState(copy, false, p)}});
    }

    PackRule updated = *cur;
    updated.enabled = enabled;
    if (lib->builtin) {
        if (FindBaseRule(packageId, ruleId)) {
            json* ov = EnsureOverlayFor(settings_, packageId, true);
            (*ov)["modifiedRules"][Utils::WideToUtf8(ruleId)] = PackRuleToJson(updated, false);
        } else {
            json* ov = EnsureOverlayFor(settings_, packageId, true);
            for (auto& aj : (*ov)["addedRules"]) {
                if (JStr(aj, "id") == Utils::WideToUtf8(ruleId)) aj["enabled"] = enabled;
            }
        }
    } else {
        json* entry = EnsureMaterializedCustom(settings_, packageId, *lib);
        for (auto& rj : (*entry)["rules"]) {
            if (JStr(rj, "id") == Utils::WideToUtf8(ruleId)) rj["enabled"] = enabled;
        }
    }
    RemoveRuleOverrideEverywhere(settings_, packageId, ruleId);
    updated.packageId = packageId;
    SaveSettings();
    return Ok({{"rule", RuleWithProfileState(updated, false, nullptr)}});
}

RuleResult SettingsManager::ClearPackageRuleOverride(const std::wstring& packageId, const std::wstring& ruleId, const std::wstring& profileId) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    json* p = ProfileById(settings_, profileId);
    if (!p) return Err(404, "profile_not_found", "Profile not found");
    if (p->contains("rule_overrides") && (*p)["rule_overrides"].is_object()) {
        (*p)["rule_overrides"].erase(Utils::WideToUtf8(packageId + L"/" + ruleId));
    }
    SaveSettings();
    return OkOk();
}

RuleResult SettingsManager::BulkSetPackageRulesEnabled(const std::wstring& packageId, const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    std::wstring profileId = RuleUtf8ToWide(JStr(body, "profileId"));
    if (profileId.empty() || !body.contains("enabled") || !body["enabled"].is_boolean()) {
        return Err(400, "invalid_rule", "profileId and boolean enabled are required");
    }
    bool enabled = body["enabled"].get<bool>();
    json* p = ProfileById(settings_, profileId);
    if (!p) return Err(404, "profile_not_found", "Profile not found");
    auto pkgs = BuildLibraryPackages(settings_);
    const RulePackage* lib = FindLibPackage(pkgs, packageId);
    if (!lib) return Err(404, "package_not_found", "Package not found");
    if (!p->contains("rule_overrides") || !(*p)["rule_overrides"].is_object()) (*p)["rule_overrides"] = json::object();
    for (const auto& r : lib->rules) {
        (*p)["rule_overrides"][Utils::WideToUtf8(packageId + L"/" + r.id)] = enabled;
    }
    SaveSettings();
    return OkOk();
}

RuleResult SettingsManager::DeletePackageRule(const std::wstring& packageId, const std::wstring& ruleId) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!RuleStorePlaintext(settings_)) return Err(409, "rules_unavailable", "Package store could not be decrypted");
    auto pkgs = BuildLibraryPackages(settings_);
    const RulePackage* lib = FindLibPackage(pkgs, packageId);
    if (!lib) return Err(404, "package_not_found", "Package not found");
    const PackRule* cur = FindRuleIn(lib->rules, ruleId);
    if (!cur) return Err(404, "rule_not_found", "Rule not found in package");
    std::string ridKey = Utils::WideToUtf8(ruleId);

    if (lib->builtin) {
        json* ov = EnsureOverlayFor(settings_, packageId, true);
        if (FindBaseRule(packageId, ruleId)) {
            StringArrayAdd((*ov)["deletedRuleIds"], ruleId);
            (*ov)["modifiedRules"].erase(ridKey);
        } else {
            auto& arr = (*ov)["addedRules"];
            for (auto it = arr.begin(); it != arr.end(); ++it) {
                if (JStr(*it, "id") == ridKey) { arr.erase(it); break; }
            }
        }
    } else {
        json* entry = EnsureMaterializedCustom(settings_, packageId, *lib);
        for (auto it = (*entry)["rules"].begin(); it != (*entry)["rules"].end(); ++it) {
            if (JStr(*it, "id") == ridKey) { (*entry)["rules"].erase(it); break; }
        }
    }
    RemoveRuleOverrideEverywhere(settings_, packageId, ruleId);
    SaveSettings();
    return OkOk();
}

RuleResult SettingsManager::ResetPackageRule(const std::wstring& packageId, const std::wstring& ruleId) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!RuleStorePlaintext(settings_)) return Err(409, "rules_unavailable", "Package store could not be decrypted");
    const PackRule* baseR = FindBaseRule(packageId, ruleId);
    if (!baseR) return Err(400, "not_base_rule", "Rule is not a built-in base rule");
    json* ov = EnsureOverlayFor(settings_, packageId, false);
    if (ov && ov->contains("modifiedRules") && (*ov)["modifiedRules"].is_object()) {
        (*ov)["modifiedRules"].erase(Utils::WideToUtf8(ruleId));
    }
    SaveSettings();
    auto pkgs = BuildLibraryPackages(settings_);
    const PackRule* restored = FindRuleIn(FindLibPackage(pkgs, packageId)->rules, ruleId);
    PackRule copy = restored ? *restored : *baseR;
    copy.packageId = packageId;
    return Ok({{"rule", RuleWithProfileState(copy, false, nullptr)}});
}

RuleResult SettingsManager::ExportPackage(const std::wstring& packageId, bool includeCustomizations) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    RulePackage chosen;
    bool found = false;
    if (!includeCustomizations) {
        for (const auto& b : GetBuiltinPackages()) {
            if (b.id == packageId) { chosen = b; found = true; break; }
        }
    }
    if (!found) {
        auto pkgs = BuildLibraryPackages(settings_);
        const RulePackage* p = FindLibPackage(pkgs, packageId);
        if (p) { chosen = *p; found = true; }
    }
    if (!found) return Err(404, "package_not_found", "Package not found");
    RulePackage fileView = chosen;
    fileView.builtin = false;
    return Ok(PackageToFileJson(fileView));
}

RuleResult SettingsManager::ImportPackage(const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!RuleStorePlaintext(settings_)) return Err(409, "rules_unavailable", "Package store could not be decrypted");
    json doc;
    if (body.contains("document") && body["document"].is_object()) doc = body["document"];
    else if (body.contains("documentText") && body["documentText"].is_string()) {
        try { doc = json::parse(body["documentText"].get<std::string>()); }
        catch (const std::exception& e) {
            return Err(400, "invalid_package", std::string("File is not valid JSON: ") + e.what());
        }
    } else if (body.contains("format")) doc = body;
    else return Err(400, "invalid_package", "Import body must contain a 'document' object");

    RulePackage inPkg;
    RuleJson errorsOut = RuleJson::array();
    std::string topErr;
    int topStatus = 400;
    if (!ValidateAndParsePackage(doc, inPkg, errorsOut, topErr, topStatus)) {
        RuleResult r;
        r.status = 400;
        r.body = {{"error", "invalid_package"}, {"message", topErr}};
        if (!errorsOut.empty() && errorsOut.contains("errors")) {
            r.body["errors"] = errorsOut["errors"];
            r.body["totalErrors"] = errorsOut.value("totalErrors", errorsOut["errors"].size());
        }
        return r;
    }

    std::string onConflict = JStr(body, "onConflict", "rename");
    if (onConflict != "rename" && onConflict != "replace" && onConflict != "skip") {
        return Err(400, "invalid_conflict_policy", "onConflict must be rename, replace, or skip");
    }

    auto pkgs = BuildLibraryPackages(settings_);
    const RulePackage* existing = FindLibPackage(pkgs, inPkg.id);
    std::string conflict = existing ? (existing->builtin ? "builtin" : "custom") : "none";
    if (existing && existing->builtin && onConflict == "replace") {
        return Err(409, "builtin_package_replace", "Cannot replace a built-in package with an imported file");
    }
    if (conflict != "none" && onConflict == "skip") {
        return Ok({{"status", "skipped"}, {"message", "Package already exists; skipped"}});
    }

    std::wstring enableProfileId = RuleUtf8ToWide(JStr(body, "enableOnProfileId"));
    json* targetProfile = nullptr;
    if (!enableProfileId.empty()) {
        targetProfile = ProfileById(settings_, enableProfileId);
        if (!targetProfile) return Err(404, "profile_not_found", "Profile not found");
    }
    bool enableOnProfile = GetBool(body, "enableOnProfile", true);

    size_t rxCount = 0, kwCount = 0;
    for (const auto& r : inPkg.rules) (r.type == L"regex" ? rxCount : kwCount)++;

    bool dryRun = GetBool(body, "dryRun", false);
    if (dryRun) {
        return Ok({
            {"ok", true}, {"valid", true}, {"conflict", conflict},
            {"existingName", existing ? RuleWideToUtf8(existing->name) : std::string("")},
            {"packageName", RuleWideToUtf8(inPkg.name)},
            {"ruleCount", inPkg.rules.size()}, {"regexCount", rxCount}, {"keywordCount", kwCount}
        });
    }

    RulePackage stored = inPkg;
    stored.builtin = false;
    bool replaceExisting = (conflict == "custom" && onConflict == "replace");
    if (!replaceExisting) {
        bool useFreshId = (conflict != "none") || inPkg.id.compare(0, 18, L"com.agentredactor.") == 0;
        stored.id = useFreshId ? RuleGenerateUuid() : inPkg.id;
        stored.name = DedupePackageName(settings_, inPkg.name, L"");
    } else {
        stored.id = inPkg.id;
        stored.name = DedupePackageName(settings_, inPkg.name, stored.id);
    }
    if (stored.name.size() > 100) stored.name = stored.name.substr(0, 100);

    if (!settings_.contains("custom_packages") || !settings_["custom_packages"].is_array()) {
        settings_["custom_packages"] = json::array();
    }
    if (replaceExisting) {
        auto& arr = settings_["custom_packages"];
        std::string targetKey = Utils::WideToUtf8(stored.id);
        bool replaced = false;
        for (auto& c : arr) {
            if (c.is_object() && JStr(c, "id") == targetKey) { c = CustomPkgToStorage(stored); replaced = true; break; }
        }
        if (!replaced) arr.push_back(CustomPkgToStorage(stored));
        std::set<std::wstring> keepRuleIds;
        for (const auto& r : stored.rules) keepRuleIds.insert(r.id);
        if (settings_.contains("profiles") && settings_["profiles"].is_array()) {
            std::string prefix = Utils::WideToUtf8(stored.id) + "/";
            for (auto& p : settings_["profiles"]) {
                if (!p.is_object() || !p.contains("rule_overrides") || !p["rule_overrides"].is_object()) continue;
                auto& ov = p["rule_overrides"];
                for (auto it = ov.begin(); it != ov.end();) {
                    std::string k = it.key();
                    if (k.compare(0, prefix.size(), prefix) == 0 &&
                        !keepRuleIds.count(RuleUtf8ToWide(k.substr(prefix.size())))) it = ov.erase(it);
                    else ++it;
                }
            }
        }
    } else {
        settings_["custom_packages"].push_back(CustomPkgToStorage(stored));
        if (settings_.contains("package_order") && settings_["package_order"].is_array()) {
            StringArrayAdd(settings_["package_order"], stored.id);
        }
    }
    if (targetProfile && enableOnProfile) {
        if (!targetProfile->contains("enabled_package_ids")) (*targetProfile)["enabled_package_ids"] = json::array();
        StringArrayAdd((*targetProfile)["enabled_package_ids"], stored.id);
    }
    SaveSettings();
    auto after = BuildLibraryPackages(settings_);
    return Ok({{"status", replaceExisting ? "replaced" : "imported"},
               {"package", MetadataWithFlags(settings_, *FindLibPackage(after, stored.id), targetProfile)}});
}

RuleResult SettingsManager::GetAllowlist(const std::wstring& profileId) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    const json* p = ProfileByIdConst(settings_, profileId);
    if (!p) return Err(404, "profile_not_found", "Profile not found");
    if (p->contains("allowlist") && (*p)["allowlist"].is_object() && (*p)["allowlist"].contains("_enc")) {
        return Err(409, "allowlist_unavailable", "Allowlist could not be decrypted");
    }
    RuleJson entries = json::array();
    if (p->contains("allowlist") && (*p)["allowlist"].is_array()) {
        for (const auto& item : (*p)["allowlist"]) {
            AllowEntry e;
            std::string err;
            if (AllowEntryFromJson(item, e, err, false)) entries.push_back(AllowEntryToJson(e));
        }
    }
    return Ok({{"enabled", GetBool(*p, "allowlist_enabled", true)}, {"entries", entries}});
}

RuleResult SettingsManager::AddAllowlistEntry(const std::wstring& profileId, const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    json* p = ProfileById(settings_, profileId);
    if (!p) return Err(404, "profile_not_found", "Profile not found");
    if (p->contains("allowlist") && !(*p)["allowlist"].is_array()) return Err(409, "allowlist_unavailable", "Allowlist could not be decrypted");
    AllowEntry e;
    std::string err;
    if (!AllowEntryFromJson(body, e, err, false)) return Err(400, "invalid_allowlist_entry", err);
    e.id = RuleGenerateUuid();
    if (!ValidateAllowFields(e, err)) return Err(400, "invalid_allowlist_entry", err);

    if (p->contains("allowlist") && (*p)["allowlist"].is_array()) {
        for (const auto& item : (*p)["allowlist"]) {
            AllowEntry ex;
            std::string e2;
            if (AllowEntryFromJson(item, ex, err, false) == false) continue;
            PackRule a, b;
            a.type = ex.type; a.value = ex.value; a.caseSensitive = ex.caseSensitive; a.wholeWord = ex.wholeWord;
            b.type = e.type; b.value = e.value; b.caseSensitive = e.caseSensitive; b.wholeWord = e.wholeWord;
            if (CanonicalRuleKey(a) == CanonicalRuleKey(b)) return Err(409, "duplicate_rule", "This entry already exists in the allowlist");
        }
    }
    if (IsBroadAllowEntry(e) && !GetBool(body, "confirmBroad", false)) {
        return Err(400, "broad_allow_entry", "Allowlist entry is very broad and may prevent most redactions");
    }
    if (!p->contains("allowlist")) (*p)["allowlist"] = json::array();
    (*p)["allowlist"].push_back(AllowEntryToJson(e));
    SaveSettings();
    return Ok({{"entry", AllowEntryToJson(e)}});
}

RuleResult SettingsManager::UpdateAllowlistEntry(const std::wstring& profileId, const std::wstring& entryId, const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    json* p = ProfileById(settings_, profileId);
    if (!p) return Err(404, "profile_not_found", "Profile not found");
    if (p->contains("allowlist") && !(*p)["allowlist"].is_array()) return Err(409, "allowlist_unavailable", "Allowlist could not be decrypted");
    if (!p->contains("allowlist")) return Err(404, "allowlist_not_found", "Allowlist entry not found");

    AllowEntry mergedEntry;
    bool found = false;
    RuleJson mergedJson;
    std::string eidKey = Utils::WideToUtf8(entryId);
    for (auto& item : (*p)["allowlist"]) {
        if (JStr(item, "id") != eidKey) continue;
        mergedJson = item;
        found = true;
        break;
    }
    if (!found) return Err(404, "allowlist_not_found", "Allowlist entry not found");
    if (body.contains("type")) return Err(400, "invalid_type_change", "Allowlist entry type cannot be edited");
    for (const char* k : {"value", "name", "case_sensitive", "whole_word"}) {
        if (body.contains(k)) mergedJson[k] = body[k];
    }
    std::string err;
    if (!AllowEntryFromJson(mergedJson, mergedEntry, err, true)) return Err(400, "invalid_allowlist_entry", err);
    if (!ValidateAllowFields(mergedEntry, err)) return Err(400, "invalid_allowlist_entry", err);

    PackRule selfKey;
    selfKey.type = mergedEntry.type; selfKey.value = mergedEntry.value;
    selfKey.caseSensitive = mergedEntry.caseSensitive; selfKey.wholeWord = mergedEntry.wholeWord;
    for (const auto& item : (*p)["allowlist"]) {
        if (JStr(item, "id") == eidKey) continue;
        AllowEntry ex;
        std::string e2;
        if (!AllowEntryFromJson(item, ex, e2, false)) continue;
        PackRule k;
        k.type = ex.type; k.value = ex.value; k.caseSensitive = ex.caseSensitive; k.wholeWord = ex.wholeWord;
        if (CanonicalRuleKey(k) == CanonicalRuleKey(selfKey)) return Err(409, "duplicate_rule", "Duplicate allowlist entry");
    }
    if (IsBroadAllowEntry(mergedEntry) && !GetBool(body, "confirmBroad", false)) {
        return Err(400, "broad_allow_entry", "Allowlist entry is very broad and may prevent most redactions");
    }
    for (auto& item : (*p)["allowlist"]) {
        if (JStr(item, "id") == eidKey) { item = AllowEntryToJson(mergedEntry); break; }
    }
    SaveSettings();
    return Ok({{"entry", AllowEntryToJson(mergedEntry)}});
}

RuleResult SettingsManager::DeleteAllowlistEntry(const std::wstring& profileId, const std::wstring& entryId) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    json* p = ProfileById(settings_, profileId);
    if (!p) return Err(404, "profile_not_found", "Profile not found");
    if (p->contains("allowlist") && !(*p)["allowlist"].is_array()) return Err(409, "allowlist_unavailable", "Allowlist could not be decrypted");
    if (p->contains("allowlist")) {
        std::string eidKey = Utils::WideToUtf8(entryId);
        bool removed = false;
        for (auto it = (*p)["allowlist"].begin(); it != (*p)["allowlist"].end(); ++it) {
            if (JStr(*it, "id") == eidKey) { (*p)["allowlist"].erase(it); removed = true; break; }
        }
        if (!removed) return Err(404, "allowlist_not_found", "Allowlist entry not found");
        if ((*p)["allowlist"].empty()) p->erase("allowlist");
    }
    SaveSettings();
    return OkOk();
}

RuleResult SettingsManager::ClearProfileStats(const std::wstring& profileId) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    json* p = ProfileById(settings_, profileId);
    if (!p) return Err(404, "profile_not_found", "Profile not found");
    (*p)["stats"] = json::object();
    SaveSettings();
    return Ok({{"ok", true}});
}

RuleResult SettingsManager::SetAllowlistEnabled(const std::wstring& profileId, bool enabled) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    json* p = ProfileById(settings_, profileId);
    if (!p) return Err(404, "profile_not_found", "Profile not found");
    (*p)["allowlist_enabled"] = enabled;
    SaveSettings();
    return Ok({{"ok", true}, {"enabled", enabled}});
}

RuleResult SettingsManager::UpdateProfileConnection(const std::wstring& id, const json& body, bool& portChanged) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    portChanged = false;
    json* pj = ProfileById(settings_, id);
    if (!pj) return Err(404, "profile_not_found", "Profile not found");
    if (pj->contains("api_key") && (*pj)["api_key"].is_object() && (*pj)["api_key"].contains("_enc")) {
        return Err(403, "locked", "Engine is locked");
    }
    ApiKeyProfile cur = ApiKeyProfile::FromJson(*pj);
    std::wstring alias = cur.alias;
    int port = cur.port;
    std::wstring upstream = cur.upstreamUrl;
    std::wstring apiKey = cur.apiKey;

    if (body.contains("alias")) {
        if (!body["alias"].is_string()) return Err(400, "invalid_alias", "alias must be a string");
        alias = RuleTrim(RuleUtf8ToWide(body["alias"].get<std::string>()));
    }
    if (body.contains("port")) {
        if (body["port"].is_number_integer()) port = body["port"].get<int>();
        else if (body["port"].is_string()) {
            try { port = std::stoi(RuleUtf8ToWide(body["port"].get<std::string>())); }
            catch (...) { return Err(400, "invalid_port", "Invalid port number"); }
        } else return Err(400, "invalid_port", "Invalid port number");
    }
    if (body.contains("upstreamUrl")) {
        if (!body["upstreamUrl"].is_string()) return Err(400, "invalid_url", "upstreamUrl must be a string");
        upstream = RuleTrim(RuleUtf8ToWide(body["upstreamUrl"].get<std::string>()));
    }
    if (body.contains("apiKey")) {
        if (!body["apiKey"].is_string()) return Err(400, "invalid_api_key", "apiKey must be a string");
        std::wstring k = RuleTrim(RuleUtf8ToWide(body["apiKey"].get<std::string>()));
        if (k.find(L"...****") == std::wstring::npos) apiKey = k;
    }

    if (port < 1024 || port > 65535) return Err(400, "invalid_port", "Port must be between 1024 and 65535");
    if (settings_.contains("profiles") && settings_["profiles"].is_array()) {
        for (const auto& other : settings_["profiles"]) {
            if (!other.is_object() || JStr(other, "id") == Utils::WideToUtf8(id)) continue;
            if (other.contains("port") && other["port"].is_number_integer() && other["port"].get<int>() == port) {
                return Err(400, "port_in_use", "Port is already used by another profile");
            }
        }
    }
    std::wstring urlErr;
    if (!ValidateUpstreamUrlSimple(upstream, urlErr)) return Err(400, "invalid_url", RuleWideToUtf8(urlErr));

    portChanged = (port != cur.port);
    (*pj)["alias"] = Utils::WideToUtf8(alias);
    (*pj)["port"] = port;
    (*pj)["upstream_url"] = Utils::WideToUtf8(upstream);
    (*pj)["api_key"] = Utils::WideToUtf8(apiKey);
    SaveSettings();
    return Ok({{"ok", true}, {"portChanged", portChanged}});
}

RuleResult SettingsManager::UpdateProfileAi(const std::wstring& id, const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    json* pj = ProfileById(settings_, id);
    if (!pj) return Err(404, "profile_not_found", "Profile not found");

    bool useModel = pj->contains("use_openai_model") && (*pj)["use_openai_model"].is_boolean()
        ? (*pj)["use_openai_model"].get<bool>() : true;
    float threshold = (pj->contains("pii_confidence_threshold") && (*pj)["pii_confidence_threshold"].is_number())
        ? (*pj)["pii_confidence_threshold"].get<float>() : 0.9f;
    json types = (pj->contains("enabled_pii_types") && (*pj)["enabled_pii_types"].is_array())
        ? (*pj)["enabled_pii_types"] : json::array();

    if (body.contains("useOpenAIModel")) {
        if (!body["useOpenAIModel"].is_boolean()) return Err(400, "invalid_ai", "useOpenAIModel must be boolean");
        useModel = body["useOpenAIModel"].get<bool>();
    }
    if (body.contains("piiConfidenceThreshold")) {
        if (!body["piiConfidenceThreshold"].is_number()) return Err(400, "invalid_threshold", "Confidence threshold must be a number between 0 and 1");
        double t = body["piiConfidenceThreshold"].get<double>();
        if (t < 0.0 || t > 1.0) return Err(400, "invalid_threshold", "Confidence threshold must be between 0 and 1");
        threshold = static_cast<float>(t);
    }
    if (body.contains("enabledPIITypes")) {
        if (!body["enabledPIITypes"].is_array()) return Err(400, "invalid_pii_types", "enabledPIITypes must be an array");
        for (const auto& v : body["enabledPIITypes"]) {
            if (!v.is_string()) return Err(400, "invalid_pii_types", "PII type entries must be strings");
            std::wstring t = RuleUtf8ToWide(v.get<std::string>());
            bool known = false;
            for (const auto& allowed : DEFAULT_PII_TYPES) if (allowed == t) known = true;
            if (!known) return Err(400, "invalid_pii_types", "Unknown PII type");
        }
        types = body["enabledPIITypes"];
    }
    (*pj)["use_openai_model"] = useModel;
    (*pj)["pii_confidence_threshold"] = threshold;
    (*pj)["enabled_pii_types"] = types;
    SaveSettings();
    return OkOk();
}

RuleResult SettingsManager::UpdateProfilePrompt(const std::wstring& id, const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    json* pj = ProfileById(settings_, id);
    if (!pj) return Err(404, "profile_not_found", "Profile not found");
    if (body.contains("promptEnabled")) {
        if (!body["promptEnabled"].is_boolean()) return Err(400, "invalid_prompt", "promptEnabled must be boolean");
        (*pj)["prompt_enabled"] = body["promptEnabled"].get<bool>();
    }
    if (body.contains("promptCustom")) {
        if (!body["promptCustom"].is_string()) return Err(400, "invalid_prompt", "promptCustom must be a string");
        std::wstring text = RuleUtf8ToWide(body["promptCustom"].get<std::string>());
        std::wstring trimmed = RuleTrim(text);
        if (text.empty()) {
            (*pj)["prompt_custom"] = "";
            SaveSettings();
            return OkOk();
        }
        if (trimmed.empty()) return Err(400, "prompt_empty", "Prompt text cannot be empty. Use Reset to default to restore.");
        if (body["promptCustom"].get<std::string>().size() > 64 * 1024) return Err(400, "prompt_too_large", "Prompt exceeds 64 KiB limit");
        (*pj)["prompt_custom"] = body["promptCustom"].get<std::string>();
    }
    SaveSettings();
    return OkOk();
}

RuleResult SettingsManager::UpdateUiSettings(const json& body) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    json ui = settings_.contains("ui") && settings_["ui"].is_object() ? settings_["ui"] : json::object();
    bool qe = GetBool(ui, "quickstart_expanded", true);
    bool de = GetBool(ui, "disabled_packages_expanded", false);
    if (body.contains("quickstart_expanded")) {
        if (!body["quickstart_expanded"].is_boolean()) return Err(400, "invalid_ui", "quickstart_expanded must be boolean");
        qe = body["quickstart_expanded"].get<bool>();
    }
    if (body.contains("disabled_packages_expanded")) {
        if (!body["disabled_packages_expanded"].is_boolean()) return Err(400, "invalid_ui", "disabled_packages_expanded must be boolean");
        de = body["disabled_packages_expanded"].get<bool>();
    }
    ui["quickstart_expanded"] = qe;
    ui["disabled_packages_expanded"] = de;
    settings_["ui"] = ui;
    SaveSettings();
    return Ok({{"ok", true}, {"ui", ui}});
}

json SettingsManager::GetUiSettings() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    json ui = settings_.contains("ui") && settings_["ui"].is_object() ? settings_["ui"] : json::object();
    return {
        {"quickstart_expanded", GetBool(ui, "quickstart_expanded", true)},
        {"disabled_packages_expanded", GetBool(ui, "disabled_packages_expanded", false)}
    };
}

} // namespace AgentRedactor
