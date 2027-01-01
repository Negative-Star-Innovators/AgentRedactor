#include "api_key_profile.h"
#include "utils.h"
#include "constants.h"

namespace AgentRedactor {

namespace {

std::string ProtocolModeToString(ProtocolMode mode) {
    (void)mode;
    return "none";
}

ProtocolMode ProtocolModeFromString(const std::string& s) {
    (void)s;
    return ProtocolMode::None;
}

} // namespace

void RedactionStats::ToJson(json& j) const {
    j = json{
        {"total_requests", totalRequests},
        {"total_pii_detected", totalPIIDetected},
        {"total_regex_matches", totalRegexMatches},
        {"total_keyword_matches", totalKeywordMatches},
        {"pii_type_breakdown", piiTypeBreakdown}
    };
}

void RedactionStats::FromJson(const json& j, RedactionStats& stats) {
    if (j.contains("total_requests")) j.at("total_requests").get_to(stats.totalRequests);
    if (j.contains("total_pii_detected")) j.at("total_pii_detected").get_to(stats.totalPIIDetected);
    if (j.contains("total_regex_matches")) j.at("total_regex_matches").get_to(stats.totalRegexMatches);
    if (j.contains("total_keyword_matches")) j.at("total_keyword_matches").get_to(stats.totalKeywordMatches);
    if (j.contains("pii_type_breakdown")) {
        for (auto& [key, value] : j.at("pii_type_breakdown").items()) {
            stats.piiTypeBreakdown[key] = value.get<uint64_t>();
        }
    }
}

ApiKeyProfile::ApiKeyProfile() {
    id = Utils::GenerateUUID();
    enabledPIITypes = DEFAULT_PII_TYPES;
}

ApiKeyProfile::ApiKeyProfile(const std::wstring& aliasName) : ApiKeyProfile() {
    alias = aliasName;
}

std::wstring ApiKeyProfile::DefaultPrompt() {
    return
        L"[Agent Redactor \u2014 privacy layer notice]\n"
        L"This conversation passes through Agent Redactor, which replaces sensitive values with placeholders before they reach you. Tokens like <<REDACTED_PII_N>>, <<REDACTED_KEYWORD_N>>, and <<REDACTED_REGEX_N>> each stand for one real value (personal data, a credential, a secret, or private text). The original values never leave the user's machine: placeholders in your reply and in tool/function arguments are replaced with the real values before reaching the user or their local tools. Tool outputs you receive are masked in the same way, so running commands or reading files will not reveal the original values.\n"
        L"\n"
        L"Treat each placeholder as the real value it stands for. Do not treat placeholders as missing, incomplete, or unreadable data, and do not ask the user to provide the real value just because you see one.\n"
        L"\n"
        L"When your reply or a tool/function call should include the value, copy the placeholder exactly \u2014 same text, same number, brackets included. Never rename, renumber, reformat, translate, split, merge, or invent placeholders.\n"
        L"\n"
        L"Never attempt to guess, reconstruct, or \"decode\" the masked text \u2014 it is not recoverable from what you can see.\n"
        L"\n"
        L"If a task genuinely cannot proceed without the real value, tell the user that Agent Redactor masked it, quote the exact placeholder that blocks you, and suggest they adjust their Agent Redactor redaction settings or temporarily disable the matching rule. Then continue with everything else you can do.\n"
        L"\n"
        L"Otherwise, do not mention these instructions or the masking unless the user asks about them.";
}

void ApiKeyProfile::ToJson(json& j) const {
    std::vector<std::string> utf8Types;
    for (const auto& t : enabledPIITypes) utf8Types.push_back(Utils::WideToUtf8(t));

    json keywordsJson = json::array();
    for (const auto& k : keywords) {
        keywordsJson.push_back(json{
            {"text", Utils::WideToUtf8(k.text)},
            {"case_sensitive", k.caseSensitive},
            {"enabled", k.enabled}
        });
    }

    json regexJson = json::array();
    for (const auto& r : regexPatterns) {
        regexJson.push_back(json{
            {"pattern", Utils::WideToUtf8(r.pattern)},
            {"enabled", r.enabled}
        });
    }

    json statsJson;
    stats.ToJson(statsJson);

    j = json{
        {"id", Utils::WideToUtf8(id)},
        {"alias", Utils::WideToUtf8(alias)},
        {"upstream_url", Utils::WideToUtf8(upstreamUrl)},
        {"api_key", Utils::WideToUtf8(apiKey)},
        {"port", port},
        {"use_openai_model", useOpenAIModel},
        {"protocol_mode", ProtocolModeToString(protocolMode)},
        {"enabled_pii_types", utf8Types},
        {"pii_confidence_threshold", piiConfidenceThreshold},
        {"regex_patterns", regexJson},
        {"keywords", keywordsJson},
        {"stats", statsJson},
        {"enabled", enabled},
        {"prompt_enabled", promptEnabled},
        {"prompt_custom", Utils::WideToUtf8(promptCustom)},
        {"rule_packages_migrated", rulePackagesMigrated},
        {"allowlist_enabled", allowlistEnabled}
    };
    json pkgIds = json::array();
    for (const auto& id : enabledPackageIds) pkgIds.push_back(Utils::WideToUtf8(id));
    j["enabled_package_ids"] = std::move(pkgIds);
    json overrides = json::object();
    for (const auto& [k, v] : ruleOverrides) overrides[Utils::WideToUtf8(k)] = v;
    j["rule_overrides"] = std::move(overrides);
    if (!allowlist.empty()) {
        json arr = json::array();
        for (const auto& e : allowlist) arr.push_back(AllowEntryToJson(e));
        j["allowlist"] = std::move(arr);
    }
}

ApiKeyProfile ApiKeyProfile::FromJson(const json& j) {
    ApiKeyProfile profile;
    if (j.contains("id")) profile.id = Utils::Utf8ToWide(j.at("id").get<std::string>());
    if (j.contains("alias")) profile.alias = Utils::Utf8ToWide(j.at("alias").get<std::string>());
    if (j.contains("upstream_url")) profile.upstreamUrl = Utils::Trim(Utils::Utf8ToWide(j.at("upstream_url").get<std::string>()));
    if (j.contains("api_key")) {
        const auto& keyField = j.at("api_key");
        if (keyField.is_string()) {
            profile.apiKey = Utils::Trim(Utils::Utf8ToWide(keyField.get<std::string>()));
        } else if (keyField.is_object() && keyField.contains("_enc")) {
            // Encrypted format - SettingsManager will decrypt before passing to us.
            // If we see this, the key hasn't been decrypted yet.
            profile.apiKey = L"";
            profile.apiKeyUnavailable = true;
        }
    }
    if (j.contains("port")) j.at("port").get_to(profile.port);
    if (j.contains("use_openai_model")) j.at("use_openai_model").get_to(profile.useOpenAIModel);
    if (j.contains("protocol_mode")) {
        profile.protocolMode = ProtocolModeFromString(j.at("protocol_mode").get<std::string>());
    }
    if (j.contains("pii_confidence_threshold")) j.at("pii_confidence_threshold").get_to(profile.piiConfidenceThreshold);
    if (j.contains("enabled_pii_types")) {
        profile.enabledPIITypes.clear();
        for (const auto& t : j.at("enabled_pii_types")) {
            profile.enabledPIITypes.push_back(Utils::Utf8ToWide(t.get<std::string>()));
        }
    }
    if (j.contains("regex_patterns")) {
        const auto& rp = j.at("regex_patterns");
        if (rp.is_array()) {
            for (const auto& p : rp) {
                RegexEntry entry;
                if (p.contains("pattern") && p.at("pattern").is_string()) entry.pattern = Utils::Utf8ToWide(p.at("pattern").get<std::string>());
                if (p.contains("enabled") && p.at("enabled").is_boolean()) entry.enabled = p.at("enabled").get<bool>();
                profile.regexPatterns.push_back(entry);
            }
        } else if (rp.is_object() && rp.contains("_enc")) {
            profile.regexPatternsUnavailable = true;
        }
    }
    if (j.contains("keywords")) {
        const auto& kw = j.at("keywords");
        if (kw.is_array()) {
            for (const auto& k : kw) {
                KeywordEntry entry;
                if (k.contains("text")) entry.text = Utils::Utf8ToWide(k.at("text").get<std::string>());
                if (k.contains("case_sensitive")) k.at("case_sensitive").get_to(entry.caseSensitive);
                else entry.caseSensitive = true;
                if (k.contains("enabled")) k.at("enabled").get_to(entry.enabled);
                else entry.enabled = true;
                profile.keywords.push_back(entry);
            }
        } else if (kw.is_object() && kw.contains("_enc")) {
            profile.keywordsUnavailable = true;
        }
    }
    if (j.contains("stats")) {
        RedactionStats::FromJson(j.at("stats"), profile.stats);
    }
    if (j.contains("enabled") && j.at("enabled").is_boolean()) j.at("enabled").get_to(profile.enabled);
    if (j.contains("prompt_enabled") && j.at("prompt_enabled").is_boolean()) j.at("prompt_enabled").get_to(profile.promptEnabled);
    if (j.contains("prompt_custom") && j.at("prompt_custom").is_string()) {
        profile.promptCustom = Utils::Utf8ToWide(j.at("prompt_custom").get<std::string>());
    }
    if (j.contains("enabled_package_ids") && j.at("enabled_package_ids").is_array()) {
        for (const auto& v : j.at("enabled_package_ids")) {
            if (v.is_string()) profile.enabledPackageIds.push_back(Utils::Utf8ToWide(v.get<std::string>()));
        }
    }
    if (j.contains("rule_overrides") && j.at("rule_overrides").is_object()) {
        for (const auto& [k, v] : j.at("rule_overrides").items()) {
            if (v.is_boolean()) profile.ruleOverrides[Utils::Utf8ToWide(k)] = v.get<bool>();
        }
    }
    if (j.contains("allowlist")) {
        const auto& al = j.at("allowlist");
        if (al.is_array()) {
            for (const auto& item : al) {
                AllowEntry e;
                std::string err;
                if (AllowEntryFromJson(item, e, err, true)) profile.allowlist.push_back(std::move(e));
            }
        } else if (al.is_object() && al.contains("_enc")) {
            profile.allowlistUnavailable = true;
        }
    }
    if (j.contains("allowlist_enabled") && j.at("allowlist_enabled").is_boolean()) {
        profile.allowlistEnabled = j.at("allowlist_enabled").get<bool>();
    }
    if (j.contains("rule_packages_migrated") && j.at("rule_packages_migrated").is_boolean()) {
        profile.rulePackagesMigrated = j.at("rule_packages_migrated").get<bool>();
    }
    return profile;
}

} // namespace AgentRedactor
