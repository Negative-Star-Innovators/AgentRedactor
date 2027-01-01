#pragma once

#include <string>
#include <vector>
#include <atomic>
#include <map>
#include <nlohmann/json.hpp>
#include "rule_core.h"

using json = nlohmann::json;

namespace AgentRedactor {

struct RedactionStats {
    uint64_t totalRequests = 0;
    uint64_t totalPIIDetected = 0;
    uint64_t totalRegexMatches = 0;
    uint64_t totalKeywordMatches = 0;
    std::unordered_map<std::string, uint64_t> piiTypeBreakdown;

    void ToJson(json& j) const;
    static void FromJson(const json& j, RedactionStats& stats);
};

enum class ProtocolMode {
    None
};

struct KeywordEntry {
    std::wstring text;
    bool caseSensitive = true;
    bool enabled = true;
    bool wholeWord = false;
};

struct RegexEntry {
    std::wstring pattern;
    bool enabled = true;
    int group = 0;
    std::wstring validator;
};

struct ApiKeyProfile {
    std::wstring id;
    std::wstring alias;
    std::wstring upstreamUrl;
    std::wstring apiKey;
    int port = 8080;

    bool useOpenAIModel = true;
    ProtocolMode protocolMode = ProtocolMode::None;
    std::vector<std::wstring> enabledPIITypes;
    float piiConfidenceThreshold = 0.9f;

    std::vector<RegexEntry> regexPatterns;
    std::vector<KeywordEntry> keywords;

    RedactionStats stats;
    bool enabled = true;

    // Per-profile privacy-layer prompt notice injected into the system field.
    // promptCustom empty = follow the built-in default prompt.
    bool promptEnabled = true;
    std::wstring promptCustom;

    static std::wstring DefaultPrompt();
    std::wstring EffectivePrompt() const {
        return promptCustom.empty() ? DefaultPrompt() : promptCustom;
    }

    // Set when the corresponding sensitive field could not be decrypted (e.g.
    // the Linux machine key source changed). This lets the settings layer
    // preserve the encrypted blob instead of overwriting it with an empty value.
    bool apiKeyUnavailable = false;
    bool keywordsUnavailable = false;
    bool regexPatternsUnavailable = false;
    bool allowlistUnavailable = false;

    std::vector<std::wstring> enabledPackageIds;
    std::map<std::wstring, bool> ruleOverrides;
    std::vector<AllowEntry> allowlist;
    bool allowlistEnabled = true;
    bool rulePackagesMigrated = false;

    // Transient effective rule set populated by SettingsManager for the proxy data plane.
    std::vector<PackRule> resolvedRules;
    bool resolvedRulesSet = false;

    ApiKeyProfile();
    explicit ApiKeyProfile(const std::wstring& aliasName);

    void ToJson(json& j) const;
    static ApiKeyProfile FromJson(const json& j);
};

} // namespace AgentRedactor
