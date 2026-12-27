#pragma once

#include <string>
#include <vector>
#include <map>
#include <set>
#include <memory>
#include <regex>
#include <nlohmann/json.hpp>

namespace AgentRedactor {

using RuleJson = nlohmann::json;

constexpr const char* RULESET_FORMAT = "agent-redactor-ruleset";
constexpr int RULESET_FORMAT_VERSION = 1;
constexpr const wchar_t* CUSTOM_DEFAULT_PACKAGE_ID = L"user.custom.default";

struct PackRule {
    std::wstring id;
    std::wstring type; // L"regex" or L"keyword"
    std::wstring value;
    std::wstring name;
    std::wstring description;
    bool enabled = true;
    bool caseSensitive = true; // keyword only
    bool wholeWord = false;    // keyword only
    int group = 0;             // regex only (0 = whole match)
    std::wstring validator;    // regex only: empty, L"luhn", or L"iban"
    std::wstring packageId;    // transient origin package for engine/matcher use (never in JSON)
    RuleJson extra = RuleJson::object();
};

struct AllowEntry {
    std::wstring id;
    std::wstring type; // L"regex" or L"keyword"
    std::wstring value;
    std::wstring name;
    bool enabled = true;
    bool caseSensitive = false; // keyword only
    bool wholeWord = true;      // keyword only
};

struct RulePackage {
    std::wstring id;
    std::wstring name;
    std::wstring description;
    std::wstring version = L"1.0.0";
    bool defaultEnabled = true;
    std::vector<PackRule> rules;
    RuleJson extra = RuleJson::object();
    bool builtin = false;
};

struct RuleResult {
    int status = 200;
    RuleJson body = RuleJson::object();
    bool Ok() const { return status >= 200 && status < 300; }
};

std::wstring RuleTrim(const std::wstring& s);
std::wstring RuleNormalizeBraces(const std::wstring& p);
std::wstring RuleUtf8ToWide(const std::string& s);
std::string RuleWideToUtf8(const std::wstring& w);
std::wstring RuleGenerateUuid();
std::wstring RuleLowerAscii(std::wstring s);
bool RuleValidIdString(const std::wstring& id);
bool RuleValidSlug(const std::wstring& slug);

struct ParsedRegex {
    bool ok = false;
    bool icase = false;
    std::wstring body;
    std::string error;
};
ParsedRegex ParseRegexPattern(const std::wstring& raw);

std::wstring CanonicalRuleKey(const PackRule& r);
RuleJson PackRuleToJson(const PackRule& r, bool forExport);
bool PackRuleFromJson(const RuleJson& j, PackRule& out, std::string& err, bool requireId = true);
bool ValidatePackRuleFields(const PackRule& r, std::string& err, bool checkRegexCompile = true);
RuleJson PackRuleToRuleJsonWithExtra(const PackRule& r);

RuleJson PackageToFileJson(const RulePackage& p);
RulePackage EffectivePackageFromBaseAndOverlay(const RulePackage& base, const RuleJson& overlay);
RuleJson ApplyRulesToOverlayRule(const RuleJson& overlay, const PackRule& edited);

bool ValidateLuhn(const std::wstring& s);
bool ValidateIban(const std::wstring& s);
bool ApplyRuleValidator(const std::wstring& validator, const std::wstring& s);

RuleJson AllowEntryToJson(const AllowEntry& e);
bool AllowEntryFromJson(const RuleJson& j, AllowEntry& out, std::string& err, bool requireId = true);
bool ValidateAllowFields(const AllowEntry& e, std::string& err);
bool IsBroadAllowEntry(const AllowEntry& e);

bool ValidateAndParsePackage(const RuleJson& doc, RulePackage& out, RuleJson& errorsOut, std::string& topErr, int& topStatus);

const std::vector<RulePackage>& GetBuiltinPackages();
std::vector<RulePackage> BuildLibraryPackages(const RuleJson& settings);
std::vector<RulePackage> OrderLibraryPackages(std::vector<RulePackage> packages, const RuleJson& packageOrder);
std::vector<std::wstring> DefaultEnabledPackageIds();

// Candidate kinds: 0 = AI PII, 1 = regex, 2 = keyword.
struct CandidateSpan {
    size_t start = 0;
    size_t end = 0;
    int kind = 1;
    std::wstring ruleId;
    std::wstring packageId;
    std::wstring ruleName;
    std::wstring detail;
    std::wstring presetLabel; // when non-empty, reuse this session label instead of minting
};

struct AllowMatchSpan {
    size_t start = 0;
    size_t end = 0;
    std::wstring text;
    std::wstring entryId;
    std::wstring entryName;
    int suppressedCount = 0;
};

struct SpanSelection {
    std::vector<CandidateSpan> selected; // sorted by start, non-overlapping
    std::vector<AllowMatchSpan> allowMatches;
};

class CompiledRuleSet {
public:
    static std::shared_ptr<const CompiledRuleSet> Build(const std::vector<PackRule>& rules);
    const std::vector<PackRule>& SourceRules() const { return sourceRules_; }

private:
    struct CompiledRegex {
        PackRule rule;
        std::wstring body;
        std::wregex re;
    };
    std::vector<CompiledRegex> regexes_;
    std::vector<PackRule> keywords_;
    std::vector<PackRule> sourceRules_;

    friend SpanSelection FindRedactionSpans(const std::wstring&, const CompiledRuleSet&,
        const std::vector<AllowEntry>&, bool, const std::vector<CandidateSpan>&,
        const std::vector<CandidateSpan>&);
};

SpanSelection FindRedactionSpans(const std::wstring& text, const CompiledRuleSet& rules,
    const std::vector<AllowEntry>& allowlist, bool allowlistEnabled,
    const std::vector<CandidateSpan>& aiCandidates = {},
    const std::vector<CandidateSpan>& forwardCandidates = {});

bool RunRuleSelfTest();

} // namespace AgentRedactor
