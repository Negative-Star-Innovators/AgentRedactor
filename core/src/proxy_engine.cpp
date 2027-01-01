#include "proxy_engine.h"
#include "utils.h"
#include "logging.h"
#include "constants.h"
#include "localization.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <functional>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <chrono>

using json = nlohmann::json;

#ifdef _WIN32
#ifndef WINHTTP_OPTION_DECOMPRESSION
#define WINHTTP_OPTION_DECOMPRESSION 118
#endif
#ifndef WINHTTP_DECOMPRESSION_FLAG_GZIP
#define WINHTTP_DECOMPRESSION_FLAG_GZIP 0x00000001
#endif
#ifndef WINHTTP_DECOMPRESSION_FLAG_DEFLATE
#define WINHTTP_DECOMPRESSION_FLAG_DEFLATE 0x00000002
#endif
#ifndef WINHTTP_DECOMPRESSION_FLAG_ALL
#define WINHTTP_DECOMPRESSION_FLAG_ALL (WINHTTP_DECOMPRESSION_FLAG_GZIP | WINHTTP_DECOMPRESSION_FLAG_DEFLATE)
#endif
#else
#include <curl/curl.h>
#endif

namespace AgentRedactor {
namespace {
std::wstring StandardResponseHeaders(const std::vector<std::pair<std::wstring, std::wstring>>& headers) {
    std::wstring raw;
    for (const auto& [name, value] : headers) raw += name + L": " + value + L"\r\n";
    return Utils::MaskHeadersForLog(raw);
}
}

ProxyEngine::ProxyEngine(PIIDetector* detector, LogManager* logManager, std::function<void()> onUpdate)
    : detector_(detector), logManager_(logManager), onUpdate_(std::move(onUpdate)) {
}

void ProxyEngine::SetStateFilePath(const std::filesystem::path& path) {
    std::lock_guard<std::mutex> lock(stateFileMutex_);
    stateFilePath_ = path;
    stateLoaded_ = false;
}

void ProxyEngine::LoadPersistedCountersLocked() {
    stateLoaded_ = true;
    persistedCounters_.clear();
    std::error_code ec;
    if (stateFilePath_.empty() || !std::filesystem::exists(stateFilePath_, ec)) return;
    try {
        std::ifstream in(stateFilePath_);
        auto j = json::parse(in);
        if (j.value("version", 0) != 1) return;
        for (const auto& [key, val] : j.at("profiles").items()) {
            PersistedCounters c;
            c.pii = val.value("pii", 0);
            c.regex = val.value("regex", 0);
            c.keyword = val.value("keyword", 0);
            persistedCounters_[Utils::Utf8ToWide(key)] = c;
        }
    } catch (const json::exception&) {
        LOG(L"[ProxyEngine] redaction_state.json unreadable; counters start fresh");
    }
}

void ProxyEngine::SavePersistedCountersLocked() {
    if (stateFilePath_.empty()) return;
    try {
        json profiles = json::object();
        for (const auto& [id, c] : persistedCounters_) {
            profiles[Utils::WideToUtf8(id)] = {
                {"pii", c.pii}, {"regex", c.regex}, {"keyword", c.keyword},
            };
        }
        json j;
        j["version"] = 1;
        j["profiles"] = std::move(profiles);
        std::filesystem::create_directories(stateFilePath_.parent_path());
        std::ofstream out(stateFilePath_, std::ios::trunc);
        out << j.dump(2);
        if (!out) LOG(L"[ProxyEngine] failed to write redaction_state.json");
    } catch (const std::exception&) {
        // Persistence is best-effort: a failed write must not break proxying.
        LOG(L"[ProxyEngine] failed to save redaction_state.json");
    }
}

size_t ProxyEngine::ComputeConfigHash(const ApiKeyProfile& profile) {
    size_t hash = 0;
    hash = Utils::HashCombine(hash, static_cast<size_t>(profile.useOpenAIModel));
    hash = Utils::HashCombine(hash, static_cast<size_t>(profile.piiConfidenceThreshold * 1000.0f));
    for (const auto& t : profile.enabledPIITypes) {
        hash = Utils::HashCombine(hash, Utils::HashWString(t));
    }
    if (profile.resolvedRulesSet) {
        for (const auto& r : profile.resolvedRules) {
            hash = Utils::HashCombine(hash, Utils::HashWString(r.type));
            hash = Utils::HashCombine(hash, Utils::HashWString(r.value));
            hash = Utils::HashCombine(hash, static_cast<size_t>(r.caseSensitive));
            hash = Utils::HashCombine(hash, static_cast<size_t>(r.wholeWord));
            hash = Utils::HashCombine(hash, static_cast<size_t>(r.group));
            hash = Utils::HashCombine(hash, Utils::HashWString(r.validator));
        }
    } else {
        for (const auto& r : profile.regexPatterns) {
            hash = Utils::HashCombine(hash, Utils::HashWString(r.pattern));
            hash = Utils::HashCombine(hash, static_cast<size_t>(r.enabled));
            hash = Utils::HashCombine(hash, static_cast<size_t>(r.group));
            hash = Utils::HashCombine(hash, Utils::HashWString(r.validator));
        }
        for (const auto& k : profile.keywords) {
            hash = Utils::HashCombine(hash, Utils::HashWString(k.text));
            hash = Utils::HashCombine(hash, static_cast<size_t>(k.caseSensitive));
            hash = Utils::HashCombine(hash, static_cast<size_t>(k.enabled));
            hash = Utils::HashCombine(hash, static_cast<size_t>(k.wholeWord));
        }
    }
    hash = Utils::HashCombine(hash, static_cast<size_t>(profile.allowlistEnabled));
    for (const auto& a : profile.allowlist) {
        hash = Utils::HashCombine(hash, Utils::HashWString(a.type));
        hash = Utils::HashCombine(hash, Utils::HashWString(a.value));
        hash = Utils::HashCombine(hash, static_cast<size_t>(a.enabled));
        hash = Utils::HashCombine(hash, static_cast<size_t>(a.caseSensitive));
        hash = Utils::HashCombine(hash, static_cast<size_t>(a.wholeWord));
    }
    return hash;
}

SessionState& ProxyEngine::GetSessionState(const std::wstring& profileId) {
    return profileSessions_[profileId];
}

namespace {

// String-valued JSON keys whose values are machine-structural and must reach
// the provider byte-exact: message/block/tool ids pair tool_use with
// tool_result, model/role/type are enums, and stop sequences silently alter
// generation if modified. Deliberately NOT excluded: "name", "content",
// "thinking", "system", "reasoning_content" etc. — human-meaningful strings
// that can carry PII. A key we don't recognize is scanned, never skipped.
bool IsStructuralJsonKey(const std::string& key) {
    static const std::unordered_set<std::string> kKeys = {
        "id", "tool_call_id", "tool_use_id", "call_id", "previous_response_id",
        "model", "role", "type", "stop", "stop_sequences",
    };
    return kKeys.find(key) != kKeys.end();
}

// Walk context: which machine-structural exemption applies to this subtree.
enum WalkFlags : unsigned {
    kWalkNone = 0,
    kWalkAtRoot = 1 << 0,       // direct members of the request body
    kWalkInert = 1 << 1,        // tool declarations: vendor code, never redact
    kWalkNameExempt = 1 << 2,   // object whose direct "name" member is a tool identifier
};

// True when the object's own members include a tool identifier "name":
// a message with role "tool", or a tool_use / function_call block or
// tool_calls element. Everything else on these objects (content, arguments,
// input, output) is user data and stays scanned.
bool HasToolNameMember(const json& node) {
    auto roleIt = node.find("role");
    if (roleIt != node.end() && roleIt->is_string() &&
        roleIt->get<std::string>() == "tool") return true;
    auto typeIt = node.find("type");
    if (typeIt == node.end() || !typeIt->is_string()) return false;
    const std::string t = typeIt->get<std::string>();
    if (t == "tool_use" || t == "function_call") return true;
    // OpenAI tool_calls element: {"type":"function","function":{...}}
    return t == "function" && node.contains("function");
}

bool IsOpaqueThinkingField(const json& node, const std::string& key) {
    if (key != "signature" && key != "data") return false;
    auto typeIt = node.find("type");
    if (typeIt == node.end() || !typeIt->is_string()) return false;
    const std::string type = typeIt->get<std::string>();
    return (type == "thinking" && key == "signature") ||
        (type == "redacted_thinking" && key == "data");
}

// Recursive deny-all walk: redact every string value in the tree except
// structural keys and exact Anthropic-compatible opaque thinking fields.
// `key` carries the parent key through arrays so that "stop": ["..."] is
// honored for its string elements.
void RedactJsonStrings(json& node, const std::string& key, unsigned flags,
    const std::function<std::wstring(const std::wstring&)>& redact) {
    if (node.is_string()) {
        if (flags & kWalkInert) return;
        if (!key.empty() && IsStructuralJsonKey(key)) return;
        if ((flags & kWalkNameExempt) && key == "name") return;
        std::string s = node.get<std::string>();
        // Embedded binary (image data URIs) carries no PII but can be
        // megabytes; scanning it is pure cost.
        if (s.rfind("data:", 0) == 0 && s.size() > 256) return;
        std::wstring ws = Utils::Utf8ToWide(s);
        std::wstring redacted = redact(ws);
        if (redacted != ws) node = Utils::WideToUtf8(redacted);
    } else if (node.is_array()) {
        for (auto& el : node) RedactJsonStrings(el, key, flags & kWalkInert, redact);
    } else if (node.is_object()) {
        unsigned self = flags & kWalkInert;
        if (!(flags & kWalkInert)) {
            if (HasToolNameMember(node)) self |= kWalkNameExempt;
            // An exemption flagged by the parent (root tool_choice /
            // function_call, or the function object of a tool_calls element)
            // applies to this object's own name member.
            if (flags & kWalkNameExempt) self |= kWalkNameExempt;
        }
        for (auto& el : node.items()) {
            const std::string& k = el.key();
            // Provider-authenticated opaque values must round-trip byte-exact.
            // Restrict the exemption to direct string members of the exact
            // parent type; plaintext thinking and all sibling fields are scanned.
            if (el.value().is_string() && IsOpaqueThinkingField(node, k)) continue;
            // Tool identifier names are exempt at the object level so the
            // exemption never leaks into sibling data fields.
            if ((self & kWalkNameExempt) && k == "name") continue;
            unsigned child = self & kWalkInert;
            if (!child) {
                if ((flags & kWalkAtRoot) && k == "tools") {
                    // Tool declarations are vendor-authored and provider-
                    // validated; a placeholder in a name/schema 400s. Never
                    // redact inside the subtree (pre-deny-all behavior).
                    child |= kWalkInert;
                } else if ((flags & kWalkAtRoot) &&
                           (k == "tool_choice" || k == "function_call")) {
                    child |= kWalkNameExempt;
                } else if ((self & kWalkNameExempt) && k == "function") {
                    // tool_calls element / tool_choice: the nested function
                    // object holds the tool name.
                    child |= kWalkNameExempt;
                }
            }
            RedactJsonStrings(el.value(), k, child, redact);
        }
    }
}

enum class PromptApiKind { None, Anthropic, ChatCompletions, Responses, Gemini };

bool EndsWithStr(const std::wstring& value, const std::wstring& suffix) {
    return value.size() >= suffix.size() &&
        value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

PromptApiKind DetectPromptApiKind(const std::string& method, const std::wstring& path) {
    if (method != "POST") return PromptApiKind::None;
    std::wstring p = path;
    const size_t q = p.find(L'?');
    if (q != std::wstring::npos) p = p.substr(0, q);
    const std::wstring lower = Utils::ToLower(p);
    if (EndsWithStr(lower, L"/messages")) return PromptApiKind::Anthropic;
    if (EndsWithStr(lower, L"/chat/completions")) return PromptApiKind::ChatCompletions;
    if (EndsWithStr(lower, L"/responses")) return PromptApiKind::Responses;
    if (lower.find(L":generatecontent") != std::wstring::npos ||
        lower.find(L":streamgeneratecontent") != std::wstring::npos) {
        return PromptApiKind::Gemini;
    }
    return PromptApiKind::None;
}

bool IsTextSlotItem(const json& item) {
    if (!item.is_object() || !item.contains("text") || !item["text"].is_string()) return false;
    if (item.contains("type")) {
        return item["type"].is_string() && item["type"].get<std::string>() == "text";
    }
    return true;
}

bool SlotContains(const json& slot, const std::string& text) {
    if (text.empty()) return true;
    if (slot.is_string()) {
        return slot.get_ref<const std::string&>().find(text) != std::string::npos;
    }
    if (slot.is_array()) {
        for (const auto& item : slot) {
            if (IsTextSlotItem(item) && item.at("text").get<std::string>() == text) return true;
        }
    }
    return false;
}

void SlotAppend(json& slot, const std::string& text, bool addType) {
    if (slot.is_string()) {
        auto& s = slot.get_ref<std::string&>();
        if (!s.empty()) s += "\n\n";
        s += text;
    } else if (slot.is_array()) {
        json item = json::object();
        if (addType) item["type"] = "text";
        item["text"] = text;
        slot.push_back(std::move(item));
    }
}

bool RemoveFromPlainString(std::string& s, const std::string& oldText) {
    if (oldText.empty()) return false;
    const size_t pos = s.find(oldText);
    if (pos == std::string::npos) return false;
    const size_t after = pos + oldText.size();
    if (after + 2 <= s.size() && s.compare(after, 2, "\n\n") == 0) {
        s.erase(pos, oldText.size() + 2);
    } else if (pos >= 2 && s.compare(pos - 2, 2, "\n\n") == 0) {
        s.erase(pos - 2, oldText.size() + 2);
    } else {
        s.erase(pos, oldText.size());
    }
    return true;
}

void SlotRemoveAll(json& slot, const std::string& oldText, bool& removedAny) {
    if (oldText.empty()) return;
    if (slot.is_string()) {
        auto& s = slot.get_ref<std::string&>();
        while (RemoveFromPlainString(s, oldText)) removedAny = true;
    } else if (slot.is_array()) {
        for (auto it = slot.begin(); it != slot.end();) {
            if (IsTextSlotItem(*it)) {
                auto& s = it->at("text").get_ref<std::string&>();
                bool partTouched = false;
                while (RemoveFromPlainString(s, oldText)) {
                    removedAny = true;
                    partTouched = true;
                }
                if (partTouched && s.empty()) {
                    it = slot.erase(it);
                    continue;
                }
            }
            ++it;
        }
    }
}

bool IsSystemMessage(const json& msg) {
    if (!msg.is_object() || !msg.contains("role") || !msg["role"].is_string()) return false;
    const std::string role = msg["role"].get<std::string>();
    return role == "system" || role == "developer";
}

size_t FindLeadingSystemMessage(const json& messages) {
    if (!messages.is_array()) return std::string::npos;
    for (size_t i = 0; i < messages.size(); ++i) {
        if (IsSystemMessage(messages[i])) return i;
        break; // only inspect the leading system/developer message
    }
    return std::string::npos;
}

} // namespace

namespace {

std::vector<PackRule> EffectivePackRulesFor(const ApiKeyProfile& profile) {
    if (profile.resolvedRulesSet) return profile.resolvedRules;
    std::vector<PackRule> out;
    for (const auto& r : profile.regexPatterns) {
        if (!r.enabled) continue;
        PackRule pr;
        pr.type = L"regex";
        std::wstring p = RuleTrim(r.pattern);
        pr.value = p.compare(0, 4, L"(?i)") == 0 ? p : L"(?i)" + p;
        pr.group = r.group;
        pr.validator = r.validator;
        out.push_back(pr);
    }
    for (const auto& k : profile.keywords) {
        if (!k.enabled) continue;
        PackRule pk;
        pk.type = L"keyword";
        pk.value = k.text;
        pk.caseSensitive = k.caseSensitive;
        pk.wholeWord = k.wholeWord;
        out.push_back(pk);
    }
    return out;
}

} // namespace

std::vector<CandidateSpan> ProxyEngine::BuildAiCandidates(const std::wstring& text, const ApiKeyProfile& profile,
    bool includeAi, long long& piiModelUs) {
    std::vector<CandidateSpan> out;
    piiModelUs = 0;
    if (!includeAi || !profile.useOpenAIModel || !detector_ || !detector_->IsInitialized() || profile.enabledPIITypes.empty()) {
        return out;
    }
    auto t0 = std::chrono::high_resolution_clock::now();
    detector_->SetConfidenceThreshold(profile.piiConfidenceThreshold);
    auto entities = detector_->DetectPII(text, profile.enabledPIITypes, 0);
    auto t1 = std::chrono::high_resolution_clock::now();
    piiModelUs = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
    for (const auto& e : entities) {
        if (e.end <= e.start || e.end > text.size()) continue;
        CandidateSpan cs;
        cs.start = e.start; cs.end = e.end; cs.kind = 0;
        cs.detail = e.type;
        out.push_back(std::move(cs));
    }
    return out;
}

std::wstring ProxyEngine::AssembleFromSelection(const std::wstring& text, const SpanSelection& selection,
    SessionState& session, std::map<std::wstring, std::wstring>& fragPii,
    std::map<std::wstring, std::wstring>& fragRegex, std::map<std::wstring, std::wstring>& fragKeyword) {

    std::wstring result;
    result.reserve(text.size());
    size_t cursor = 0;
    for (const auto& s : selection.selected) {
        if (s.start < cursor || s.end > text.size() || s.end <= s.start) continue;
        std::wstring original = text.substr(s.start, s.end - s.start);
        std::wstring label;
        if (!s.presetLabel.empty()) {
            label = s.presetLabel;
        } else if (s.kind == 0) {
            auto it = session.piiLabelMap.find(original);
            if (it != session.piiLabelMap.end()) label = it->second;
            else {
                label = L"<<REDACTED_PII_" + std::to_wstring(session.piiCounter++) + L">>";
                session.piiLabelMap[original] = label;
            }
        } else if (s.kind == 1) {
            auto it = session.regexLabelMap.find(original);
            if (it != session.regexLabelMap.end()) label = it->second;
            else {
                label = L"<<REDACTED_REGEX_" + std::to_wstring(session.regexCounter++) + L">>";
                session.regexLabelMap[original] = label;
            }
        } else {
            std::wstring canonical = s.detail.empty() ? original : s.detail;
            auto it = session.keywordLabelMap.find(canonical);
            if (it != session.keywordLabelMap.end()) label = it->second;
            else {
                label = L"<<REDACTED_KEYWORD_" + std::to_wstring(session.keywordCounter++) + L">>";
                session.keywordLabelMap[canonical] = label;
            }
        }
        if (s.kind == 0 && !s.detail.empty()) session.piiTypeMap[original] = s.detail;
        if (s.kind == 0) fragPii[label] = original;
        else if (s.kind == 1) fragRegex[label] = original;
        else fragKeyword[label] = s.detail.empty() ? original : s.detail;

        result.append(text, cursor, s.start - cursor);
        result += label;
        cursor = s.end;
    }
    result.append(text, cursor, std::wstring::npos);
    return result;
}

std::wstring ProxyEngine::RedactFragmentUnified(const std::wstring& text, const ApiKeyProfile& profile,
    SessionState& session, std::map<std::wstring, std::wstring>& fragPii,
    std::map<std::wstring, std::wstring>& fragRegex, std::map<std::wstring, std::wstring>& fragKeyword,
    long long& piiModelUs, long long& rulesUs) {

    if (!session.compiledRules) session.compiledRules = CompiledRuleSet::Build(EffectivePackRulesFor(profile));
    auto aiCands = BuildAiCandidates(text, profile, true, piiModelUs);

    std::vector<CandidateSpan> forwardCands;
    auto collectForward = [&](const std::map<std::wstring, std::wstring>& m, int kind) {
        for (const auto& [original, lbl] : m) {
            if (original.empty()) continue;
            size_t pos = 0;
            while ((pos = text.find(original, pos)) != std::wstring::npos) {
                CandidateSpan cs;
                cs.start = pos; cs.end = pos + original.size(); cs.kind = kind;
                cs.presetLabel = lbl;
                forwardCands.push_back(std::move(cs));
                pos += original.size();
            }
        }
    };
    collectForward(session.piiLabelMap, 0);
    collectForward(session.regexLabelMap, 1);
    collectForward(session.keywordLabelMap, 2);

    auto t0 = std::chrono::high_resolution_clock::now();
    SpanSelection sel = FindRedactionSpans(text, *session.compiledRules, profile.allowlist,
        profile.allowlistEnabled, aiCands, forwardCands);
    auto t1 = std::chrono::high_resolution_clock::now();
    rulesUs = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
    return AssembleFromSelection(text, sel, session, fragPii, fragRegex, fragKeyword);
}

nlohmann::json ProxyEngine::PreviewRedactText(const ApiKeyProfile& profile, const std::wstring& text, bool includeAiModel, bool includeRules) {
    nlohmann::json out = {{"redactedText", ""}, {"redactions", nlohmann::json::array()}, {"allowlisted", nlohmann::json::array()}};
    std::vector<PackRule> rules = includeRules ? EffectivePackRulesFor(profile) : std::vector<PackRule>{};
    auto compiled = CompiledRuleSet::Build(rules);
    long long piiUs = 0;
    ApiKeyProfile aiProfile = profile;
    aiProfile.useOpenAIModel = includeAiModel;
    auto aiCands = BuildAiCandidates(text, aiProfile, includeAiModel, piiUs);

    std::vector<CandidateSpan> forwardCands;
    SpanSelection sel = FindRedactionSpans(text, *compiled, profile.allowlist, profile.allowlistEnabled, aiCands, forwardCands);

    SessionState localSession;
    std::map<std::wstring, std::wstring> fragPii, fragRegex, fragKeyword;
    std::wstring redacted = AssembleFromSelection(text, sel, localSession, fragPii, fragRegex, fragKeyword);
    out["redactedText"] = Utils::WideToUtf8(redacted);

    for (const auto& s : sel.selected) {
        std::wstring original = text.substr(s.start, s.end - s.start);
        std::wstring label;
        if (s.kind == 0) {
            for (const auto& [k, v] : localSession.piiLabelMap) if (k == original) { label = v; break; }
        } else if (s.kind == 1) {
            for (const auto& [k, v] : localSession.regexLabelMap) if (k == original) { label = v; break; }
        } else {
            std::wstring canonical = s.detail.empty() ? original : s.detail;
            auto kit = localSession.keywordLabelMap.find(canonical);
            if (kit != localSession.keywordLabelMap.end()) label = kit->second;
        }
        nlohmann::json item = {
            {"label", Utils::WideToUtf8(label)},
            {"matchedText", Utils::WideToUtf8(original)},
            {"source", s.kind == 0 ? "ai" : (s.kind == 1 ? "regex" : "keyword")},
            {"ruleId", Utils::WideToUtf8(s.ruleId)},
            {"packageId", Utils::WideToUtf8(s.packageId)},
            {"ruleName", Utils::WideToUtf8(s.ruleName)}
        };
        if (s.kind == 0) item["piiType"] = Utils::WideToUtf8(s.detail);
        out["redactions"].push_back(item);
    }
    for (const auto& am : sel.allowMatches) {
        nlohmann::json item = {
            {"text", Utils::WideToUtf8(am.text)},
            {"entryId", Utils::WideToUtf8(am.entryId)},
            {"entryName", Utils::WideToUtf8(am.entryName)},
            {"suppressedCount", am.suppressedCount}
        };
        out["allowlisted"].push_back(item);
    }
    return out;
}

std::wstring ProxyEngine::UnredactAll(const std::wstring& text, const RedactionState& state) {
    std::wstring result = text;
    for (const auto& [label, original] : state.piiMap) {
        result = Utils::ReplaceAll(result, label, original);
    }
    for (const auto& [label, original] : state.regexMap) {
        result = Utils::ReplaceAll(result, label, original);
    }
    for (const auto& [label, original] : state.keywordMap) {
        result = Utils::ReplaceAll(result, label, original);
    }
    return result;
}

void ProxyEngine::ApplyPromptNotice(const ApiKeyProfile& profile, const std::string& method,
    const std::wstring& path, json& jsonBody) {
    const PromptApiKind kind = DetectPromptApiKind(method, path);
    if (kind == PromptApiKind::None || !jsonBody.is_object()) return;

    std::lock_guard<std::mutex> lock(promptMutex_);
    const std::string target = profile.promptEnabled
        ? Utils::WideToUtf8(profile.EffectivePrompt()) : std::string();

    auto prevIt = lastInjectedPrompt_.find(profile.id);
    if (prevIt != lastInjectedPrompt_.end() && prevIt->second != target) {
        if (!prevIt->second.empty()) {
            auto& pending = promptTombstones_[profile.id];
            bool found = false;
            for (auto& t : pending) {
                if (t.text == prevIt->second) {
                    t.remainingRequests = 3;
                    found = true;
                    break;
                }
            }
            if (!found) pending.push_back({prevIt->second, 3});
        }
        if (target.empty()) lastInjectedPrompt_.erase(prevIt);
        else prevIt->second = target;
    } else if (prevIt == lastInjectedPrompt_.end() && !target.empty()) {
        lastInjectedPrompt_[profile.id] = target;
    }

    auto runTombstones = [&](const std::function<bool(const std::string&)>& cleanFn) {
        auto& pending = promptTombstones_[profile.id];
        std::vector<PromptTombstone> kept;
        for (auto t : pending) {
            if (!t.text.empty() && cleanFn(t.text)) continue;
            t.remainingRequests--;
            if (t.remainingRequests > 0) kept.push_back(std::move(t));
        }
        pending = std::move(kept);
    };

    switch (kind) {
    case PromptApiKind::Anthropic: {
        auto clean = [&](const std::string& oldText) {
            if (!jsonBody.contains("system")) return false;
            auto& sys = jsonBody["system"];
            if (!sys.is_string() && !sys.is_array()) return false;
            bool removed = false;
            SlotRemoveAll(sys, oldText, removed);
            return removed;
        };
        runTombstones(clean);
        if (!target.empty()) {
            if (!jsonBody.contains("system") || jsonBody["system"].is_null()) {
                jsonBody["system"] = target;
            } else if (jsonBody["system"].is_string() || jsonBody["system"].is_array()) {
                auto& sys = jsonBody["system"];
                if (!SlotContains(sys, target)) SlotAppend(sys, target, true);
            }
        }
        break;
    }
    case PromptApiKind::ChatCompletions: {
        auto findSysIdx = [&]() -> size_t {
            if (!jsonBody.contains("messages")) return std::string::npos;
            return FindLeadingSystemMessage(jsonBody["messages"]);
        };
        auto clean = [&](const std::string& oldText) {
            const size_t idx = findSysIdx();
            if (idx == std::string::npos) return false;
            auto& content = jsonBody["messages"][idx]["content"];
            if (!content.is_string() && !content.is_array()) return false;
            bool removed = false;
            SlotRemoveAll(content, oldText, removed);
            return removed;
        };
        runTombstones(clean);
        if (jsonBody.contains("messages") && jsonBody["messages"].is_array()) {
            auto& msgs = jsonBody["messages"];
            const size_t idx = findSysIdx();
            if (idx != std::string::npos && msgs[idx].value("content", json()).is_array() &&
                msgs[idx]["content"].empty()) {
                msgs.erase(msgs.begin() + static_cast<ptrdiff_t>(idx));
            }
        }
        if (!target.empty() && jsonBody.contains("messages") && jsonBody["messages"].is_array()) {
            // Never synthesize a "messages" array on a body that lacks one
            // (real Chat Completions requests always carry messages).
            auto& msgs = jsonBody["messages"];
            const size_t idx = findSysIdx();
            if (idx == std::string::npos) {
                msgs.insert(msgs.begin(), json{{"role", "system"}, {"content", target}});
            } else {
                auto& content = msgs[idx]["content"];
                if (!content.is_string() && !content.is_array()) {
                    content = target;
                } else if (!SlotContains(content, target)) {
                    SlotAppend(content, target, true);
                }
            }
        }
        break;
    }
    case PromptApiKind::Responses: {
        auto clean = [&](const std::string& oldText) {
            if (!jsonBody.contains("instructions") || !jsonBody["instructions"].is_string()) return false;
            bool removed = false;
            SlotRemoveAll(jsonBody["instructions"], oldText, removed);
            return removed;
        };
        runTombstones(clean);
        if (!target.empty()) {
            if (!jsonBody.contains("instructions") || jsonBody["instructions"].is_null()) {
                jsonBody["instructions"] = target;
            } else if (jsonBody["instructions"].is_string()) {
                auto& inst = jsonBody["instructions"];
                if (!SlotContains(inst, target)) SlotAppend(inst, target, false);
            }
        }
        break;
    }
    case PromptApiKind::Gemini: {
        auto clean = [&](const std::string& oldText) {
            if (!jsonBody.contains("systemInstruction") || !jsonBody["systemInstruction"].is_object() ||
                !jsonBody["systemInstruction"].contains("parts") || !jsonBody["systemInstruction"]["parts"].is_array()) {
                return false;
            }
            bool removed = false;
            SlotRemoveAll(jsonBody["systemInstruction"]["parts"], oldText, removed);
            return removed;
        };
        runTombstones(clean);
        if (jsonBody.contains("systemInstruction") && jsonBody["systemInstruction"].is_object() &&
            jsonBody["systemInstruction"].contains("parts") &&
            jsonBody["systemInstruction"]["parts"].is_array() &&
            jsonBody["systemInstruction"]["parts"].empty() &&
            jsonBody["systemInstruction"].size() == 1) {
            jsonBody.erase("systemInstruction");
        }
        if (!target.empty()) {
            if (!jsonBody.contains("systemInstruction") || jsonBody["systemInstruction"].is_null()) {
                jsonBody["systemInstruction"] = json{{"parts", json::array({json{{"text", target}}})}};
            } else if (jsonBody["systemInstruction"].is_object()) {
                auto& si = jsonBody["systemInstruction"];
                if (!si.contains("parts") || !si["parts"].is_array()) {
                    si["parts"] = json::array({json{{"text", target}}});
                } else if (!SlotContains(si["parts"], target)) {
                    SlotAppend(si["parts"], target, false);
                }
            }
        }
        break;
    }
    default:
        break;
    }
}

bool ProxyEngine::IsSSE(const std::vector<std::pair<std::wstring, std::wstring>>& headers) {
    for (const auto& [name, value] : headers) {
        if (Utils::ToLower(name) == L"content-type") {
            return Utils::ToLower(value).find(L"text/event-stream") != std::wstring::npos;
        }
    }
    return false;
}

std::string ProxyEngine::RebuildSSE(const std::string& sseBody, const RedactionState& state) {
    struct Event {
        std::string raw;
        json jsonObj;
        bool isJson = false;
        bool isDone = false;
    };

    // Pass 1: parse all SSE events into a vector
    std::vector<Event> events;
    std::istringstream stream(sseBody);
    std::string line;
    std::string currentEvent;

    auto flushCurrent = [&]() {
        if (!currentEvent.empty()) {
            Event ev;
            if (currentEvent == "[DONE]") {
                ev.isDone = true;
            } else {
                try {
                    ev.jsonObj = json::parse(currentEvent);
                    ev.isJson = true;
                } catch (...) {
                    ev.raw = currentEvent;
                }
            }
            events.push_back(std::move(ev));
            currentEvent.clear();
        }
    };

    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) {
            flushCurrent();
        } else if (line.substr(0, 5) == "data:") {
            std::string data = line.substr(5);
            size_t start = data.find_first_not_of(" \t");
            if (start != std::string::npos) data = data.substr(start);
            if (data == "[DONE]") {
                flushCurrent();
                Event ev;
                ev.isDone = true;
                events.push_back(std::move(ev));
            } else {
                currentEvent += data;
            }
        }
    }
    flushCurrent();

    // Determine max number of choices across all events
    size_t maxChoices = 0;
    for (const auto& ev : events) {
        if (ev.isJson && ev.jsonObj.contains("choices") && ev.jsonObj["choices"].is_array()) {
            maxChoices = std::max(maxChoices, ev.jsonObj["choices"].size());
        }
    }

    // Helper to redistribute a wide string across chunks proportionally
    auto redistribute = [](const std::wstring& unredacted,
                           const std::vector<std::string>& originals,
                           std::vector<std::wstring>& outChunks) {
        outChunks.clear();
        if (originals.empty()) return;
        size_t totalOriginal = 0;
        std::vector<size_t> origWLen;
        for (const auto& s : originals) {
            size_t wl = Utils::Utf8ToWide(s).size();
            origWLen.push_back(wl);
            totalOriginal += wl;
        }
        if (totalOriginal == 0) {
            for (size_t i = 0; i < originals.size(); ++i) {
                outChunks.push_back(L"");
            }
            return;
        }
        size_t pos = 0;
        const size_t unredactedLen = unredacted.size();
        for (size_t i = 0; i < originals.size(); ++i) {
            bool isLast = (i == originals.size() - 1);
            size_t take = isLast ? (unredactedLen - pos)
                                 : (origWLen[i] * unredactedLen) / totalOriginal;
            if (!isLast && take == 0 && pos < unredactedLen) take = 1;
            if (take > unredactedLen - pos) take = unredactedLen - pos;
            outChunks.push_back(unredacted.substr(pos, take));
            pos += take;
        }
    };

    // Pass 2: for each choice, collect field text, unredact, and redistribute
    for (size_t choiceIdx = 0; choiceIdx < maxChoices; ++choiceIdx) {
        // ---- Content ----
        std::vector<size_t> contentEventIdx;
        std::vector<std::string> contentOriginals;
        std::wstring fullContent;
        for (size_t e = 0; e < events.size(); ++e) {
            if (!events[e].isJson) continue;
            auto& ev = events[e].jsonObj;
            if (!ev.contains("choices") || !ev["choices"].is_array()) continue;
            if (choiceIdx >= ev["choices"].size()) continue;
            auto& choice = ev["choices"][choiceIdx];
            if (!choice.contains("delta") || !choice["delta"].is_object()) continue;
            auto& delta = choice["delta"];
            if (delta.contains("content") && delta["content"].is_string()) {
                std::string orig = delta["content"].get<std::string>();
                contentEventIdx.push_back(e);
                contentOriginals.push_back(orig);
                fullContent += Utils::Utf8ToWide(orig);
            }
        }
        if (!contentEventIdx.empty()) {
            std::wstring unredacted = UnredactAll(fullContent, state);
            std::vector<std::wstring> chunks;
            redistribute(unredacted, contentOriginals, chunks);
            for (size_t i = 0; i < contentEventIdx.size(); ++i) {
                events[contentEventIdx[i]].jsonObj["choices"][choiceIdx]["delta"]["content"] = Utils::WideToUtf8(chunks[i]);
            }
        }

        // ---- Reasoning ----
        std::vector<size_t> reasoningEventIdx;
        std::vector<std::string> reasoningOriginals;
        std::wstring fullReasoning;
        for (size_t e = 0; e < events.size(); ++e) {
            if (!events[e].isJson) continue;
            auto& ev = events[e].jsonObj;
            if (!ev.contains("choices") || !ev["choices"].is_array()) continue;
            if (choiceIdx >= ev["choices"].size()) continue;
            auto& choice = ev["choices"][choiceIdx];
            if (!choice.contains("delta") || !choice["delta"].is_object()) continue;
            auto& delta = choice["delta"];
            if (delta.contains("reasoning") && delta["reasoning"].is_string()) {
                std::string orig = delta["reasoning"].get<std::string>();
                reasoningEventIdx.push_back(e);
                reasoningOriginals.push_back(orig);
                fullReasoning += Utils::Utf8ToWide(orig);
            }
        }
        if (!reasoningEventIdx.empty()) {
            LOGF(L"[RebuildSSE] reasoning events=%zu", reasoningEventIdx.size());
            std::wstring unredacted = UnredactAll(fullReasoning, state);
            // Content (and especially the unredacted form with raw values) is
            // logged only when show-sensitive is on.
            if (logManager_->IsShowSensitive()) {
                LOG_SENSITIVEF(L"[RebuildSSE] fullReasoning=[%ls]", fullReasoning.c_str());
                LOG_SENSITIVEF(L"[RebuildSSE] unredacted reasoning=[%ls]", unredacted.c_str());
            }
            std::vector<std::wstring> chunks;
            redistribute(unredacted, reasoningOriginals, chunks);
            for (size_t i = 0; i < reasoningEventIdx.size(); ++i) {
                events[reasoningEventIdx[i]].jsonObj["choices"][choiceIdx]["delta"]["reasoning"] = Utils::WideToUtf8(chunks[i]);
            }
        }

        // ---- Tool call arguments (per tool index) ----
        std::map<int, std::vector<size_t>> toolEventIdx;
        std::map<int, std::vector<std::string>> toolOriginals;
        std::map<int, std::wstring> toolFullText;
        for (size_t e = 0; e < events.size(); ++e) {
            if (!events[e].isJson) continue;
            auto& ev = events[e].jsonObj;
            if (!ev.contains("choices") || !ev["choices"].is_array()) continue;
            if (choiceIdx >= ev["choices"].size()) continue;
            auto& choice = ev["choices"][choiceIdx];
            if (!choice.contains("delta") || !choice["delta"].is_object()) continue;
            auto& delta = choice["delta"];
            if (delta.contains("tool_calls") && delta["tool_calls"].is_array()) {
                for (size_t tcIdx = 0; tcIdx < delta["tool_calls"].size(); ++tcIdx) {
                    auto& tc = delta["tool_calls"][tcIdx];
                    int toolIndex = tc.contains("index") && tc["index"].is_number_integer()
                        ? tc["index"].get<int>() : static_cast<int>(tcIdx);
                    if (tc.contains("function") && tc["function"].is_object()) {
                        auto& func = tc["function"];
                        if (func.contains("arguments") && func["arguments"].is_string()) {
                            std::string orig = func["arguments"].get<std::string>();
                            toolEventIdx[toolIndex].push_back(e);
                            toolOriginals[toolIndex].push_back(orig);
                            toolFullText[toolIndex] += Utils::Utf8ToWide(orig);
                        }
                    }
                }
            }
        }
        for (auto& [toolIndex, idxs] : toolEventIdx) {
            std::wstring unredacted = UnredactAll(toolFullText[toolIndex], state);
            std::vector<std::wstring> chunks;
            redistribute(unredacted, toolOriginals[toolIndex], chunks);
            for (size_t i = 0; i < idxs.size(); ++i) {
                auto& delta = events[idxs[i]].jsonObj["choices"][choiceIdx]["delta"];
                if (delta.contains("tool_calls") && delta["tool_calls"].is_array()) {
                    for (size_t tcIdx = 0; tcIdx < delta["tool_calls"].size(); ++tcIdx) {
                        auto& tc = delta["tool_calls"][tcIdx];
                        int tcIndex = tc.contains("index") && tc["index"].is_number_integer()
                            ? tc["index"].get<int>() : static_cast<int>(tcIdx);
                        if (tcIndex == toolIndex && tc.contains("function") && tc["function"].is_object()) {
                            tc["function"]["arguments"] = Utils::WideToUtf8(chunks[i]);
                            break;
                        }
                    }
                }
            }
        }
    }

    // Anthropic Messages SSE pass: unredact text/partial_json values that appear
    // in content_block_delta and content_block_start events.
    {
        struct AnthropicField {
            size_t eventIdx;
            std::string parent;
            std::string key;
            std::string original;
        };
        std::vector<AnthropicField> anthropicFields;
        std::wstring anthropicFull;
        for (size_t e = 0; e < events.size(); ++e) {
            if (!events[e].isJson) continue;
            auto& ev = events[e].jsonObj;
            if (!ev.contains("type") || !ev["type"].is_string()) continue;
            std::string evType = ev["type"].get<std::string>();
            if (evType == "content_block_delta" && ev.contains("delta") && ev["delta"].is_object()) {
                auto& delta = ev["delta"];
                if (delta.contains("type") && delta["type"].is_string()) {
                    std::string deltaType = delta["type"].get<std::string>();
                    if (deltaType == "text_delta" && delta.contains("text") && delta["text"].is_string()) {
                        std::string orig = delta["text"].get<std::string>();
                        anthropicFields.push_back({e, "delta", "text", orig});
                        anthropicFull += Utils::Utf8ToWide(orig);
                    } else if (deltaType == "input_json_delta" && delta.contains("partial_json") && delta["partial_json"].is_string()) {
                        std::string orig = delta["partial_json"].get<std::string>();
                        anthropicFields.push_back({e, "delta", "partial_json", orig});
                        anthropicFull += Utils::Utf8ToWide(orig);
                    }
                }
            } else if (evType == "content_block_start" && ev.contains("content_block") && ev["content_block"].is_object()) {
                auto& cb = ev["content_block"];
                if (cb.contains("type") && cb["type"].is_string()) {
                    std::string cbType = cb["type"].get<std::string>();
                    if (cbType == "text" && cb.contains("text") && cb["text"].is_string()) {
                        std::string orig = cb["text"].get<std::string>();
                        anthropicFields.push_back({e, "content_block", "text", orig});
                        anthropicFull += Utils::Utf8ToWide(orig);
                    } else if (cbType == "tool_use" && cb.contains("partial_json") && cb["partial_json"].is_string()) {
                        std::string orig = cb["partial_json"].get<std::string>();
                        anthropicFields.push_back({e, "content_block", "partial_json", orig});
                        anthropicFull += Utils::Utf8ToWide(orig);
                    }
                }
            }
        }
        if (!anthropicFields.empty()) {
            LOGF(L"[RebuildSSE] anthropic fields=%zu", anthropicFields.size());
            std::wstring unredacted = UnredactAll(anthropicFull, state);
            // Content (and especially the unredacted form with raw values) is
            // logged only when show-sensitive is on.
            if (logManager_->IsShowSensitive()) {
                LOG_SENSITIVEF(L"[RebuildSSE] fullText=[%ls]", anthropicFull.c_str());
                LOG_SENSITIVEF(L"[RebuildSSE] unredacted anthropic text=[%ls]", unredacted.c_str());
            }
            std::vector<std::string> originals;
            originals.reserve(anthropicFields.size());
            for (const auto& f : anthropicFields) originals.push_back(f.original);
            std::vector<std::wstring> chunks;
            redistribute(unredacted, originals, chunks);
            for (size_t i = 0; i < anthropicFields.size(); ++i) {
                events[anthropicFields[i].eventIdx].jsonObj[anthropicFields[i].parent][anthropicFields[i].key] = Utils::WideToUtf8(chunks[i]);
            }
        }
    }

    // OpenAI Responses API SSE pass (Codex, /responses). Streaming events
    // ("response.output_text.delta", "response.reasoning_summary_text.delta",
    // "response.function_call_arguments.delta", ...) carry text in a top-level
    // string "delta" field — unlike chat completions, where "delta" is an
    // object. Group deltas by (type, item_id, output_index) channel so labels
    // split across chunks are rejoined without mixing text from different
    // channels. Terminal/snapshot events ("response.output_text.done",
    // "response.output_item.done", "response.completed", ...) repeat complete
    // text in nested "text" fields; those hold full values, so unredact each
    // in place.
    {
        struct ResponsesDelta {
            json* node;
            std::string original;
        };
        std::map<std::string, std::vector<ResponsesDelta>> deltaChannels;
        for (auto& ev : events) {
            if (!ev.isJson) continue;
            auto& j = ev.jsonObj;
            if (!j.contains("type") || !j["type"].is_string()) continue;
            std::string evType = j["type"].get<std::string>();
            if (evType.rfind("response.", 0) != 0) continue;
            if (j.contains("delta") && j["delta"].is_string()) {
                std::string channel = evType;
                if (j.contains("item_id") && j["item_id"].is_string()) {
                    channel += "|" + j["item_id"].get<std::string>();
                }
                if (j.contains("output_index") && j["output_index"].is_number_integer()) {
                    channel += "|" + std::to_string(j["output_index"].get<int>());
                }
                deltaChannels[channel].push_back({&j["delta"], j["delta"].get<std::string>()});
            }
        }
        for (auto& [channel, deltas] : deltaChannels) {
            std::wstring full;
            std::vector<std::string> originals;
            for (const auto& d : deltas) {
                full += Utils::Utf8ToWide(d.original);
                originals.push_back(d.original);
            }
            std::wstring unredacted = UnredactAll(full, state);
            std::vector<std::wstring> chunks;
            redistribute(unredacted, originals, chunks);
            for (size_t i = 0; i < deltas.size(); ++i) {
                *deltas[i].node = Utils::WideToUtf8(chunks[i]);
            }
        }

        std::function<void(json&)> unredactTextFields = [&](json& node) {
            if (node.is_object()) {
                for (auto& item : node.items()) {
                    json& value = item.value();
                    // "text" covers output_text/refusal/summary content; some
                    // providers also add an "output_text" convenience field.
                    if ((item.key() == "text" || item.key() == "output_text") && value.is_string()) {
                        value = Utils::WideToUtf8(UnredactAll(Utils::Utf8ToWide(value.get<std::string>()), state));
                    } else {
                        unredactTextFields(value);
                    }
                }
            } else if (node.is_array()) {
                for (auto& item : node) {
                    unredactTextFields(item);
                }
            }
        };
        for (auto& ev : events) {
            if (!ev.isJson) continue;
            auto& j = ev.jsonObj;
            if (!j.contains("type") || !j["type"].is_string()) continue;
            if (j["type"].get<std::string>().rfind("response.", 0) != 0) continue;
            unredactTextFields(j);
        }
    }

    // Gemini SSE pass (:streamGenerateContent?alt=sse). Chunks carry
    // candidates[].content.parts[].text; labels can split across chunk
    // boundaries, so group text by (candidate index, part index) channel,
    // unredact the joined text, and redistribute. Opaque fields such as
    // thoughtSignature are never touched.
    {
        struct GeminiTextRef {
            size_t eventIdx;
            size_t candidateIdx;
            size_t partIdx;
            std::string original;
        };
        std::map<std::string, std::vector<GeminiTextRef>> channels;
        for (size_t e = 0; e < events.size(); ++e) {
            if (!events[e].isJson) continue;
            auto& ev = events[e].jsonObj;
            if (!ev.contains("candidates") || !ev["candidates"].is_array()) continue;
            auto& candidates = ev["candidates"];
            for (size_t ci = 0; ci < candidates.size(); ++ci) {
                auto& cand = candidates[ci];
                if (!cand.is_object() || !cand.contains("content") || !cand["content"].is_object()) continue;
                auto& content = cand["content"];
                if (!content.contains("parts") || !content["parts"].is_array()) continue;
                auto& parts = content["parts"];
                for (size_t pi = 0; pi < parts.size(); ++pi) {
                    if (!parts[pi].is_object() || !parts[pi].contains("text") || !parts[pi]["text"].is_string()) continue;
                    const std::string channel = std::to_string(ci) + "|" + std::to_string(pi);
                    channels[channel].push_back({e, ci, pi, parts[pi]["text"].get<std::string>()});
                }
            }
        }
        for (auto& [channel, refs] : channels) {
            std::wstring full;
            std::vector<std::string> originals;
            for (const auto& r : refs) {
                full += Utils::Utf8ToWide(r.original);
                originals.push_back(r.original);
            }
            std::wstring unredacted = UnredactAll(full, state);
            std::vector<std::wstring> chunks;
            redistribute(unredacted, originals, chunks);
            for (size_t i = 0; i < refs.size(); ++i) {
                auto& r = refs[i];
                events[r.eventIdx].jsonObj["candidates"][r.candidateIdx]["content"]["parts"][r.partIdx]["text"] =
                    Utils::WideToUtf8(chunks[i]);
            }
        }
    }

    // Pass 3: serialize events back
    std::ostringstream output;
    for (const auto& ev : events) {
        if (ev.isDone) {
            output << "data: [DONE]\n\n";
        } else if (ev.isJson) {
            output << "data: " << ev.jsonObj.dump() << "\n\n";
        } else if (!ev.raw.empty() && ev.raw.find_first_not_of(" \t\r\n") != std::string::npos) {
            output << "data: " << ev.raw << "\n\n";
        }
        // Whitespace-only raw events are dropped; they would become empty
        // ``data:`` lines that strict SSE clients reject.
    }
    return output.str();
}

std::string ProxyEngine::ProcessRequest(const ApiKeyProfile& profile, const std::string& method,
    const std::wstring& path,
    [[maybe_unused]] const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::string& body, RedactionState& state) {

    size_t configHash = ComputeConfigHash(profile);
    SessionState& session = GetSessionState(profile.id);
    if (session.configHash != configHash) {
        session.configHash = configHash;
        session.fragmentCache.clear();
        session.piiLabelMap.clear();
        session.piiTypeMap.clear();
        session.regexLabelMap.clear();
        session.keywordLabelMap.clear();
        session.compiledRules.reset();
    }
    // Floor the counters at the persisted values: even on config change (or a
    // fresh session after restart) label numbers must never go backwards, or
    // a restarted engine could reissue a label still referenced by
    // provider-side conversation state.
    {
        std::lock_guard<std::mutex> lock(stateFileMutex_);
        if (!stateLoaded_) LoadPersistedCountersLocked();
        auto& pc = persistedCounters_[profile.id];
        session.piiCounter = std::max(session.piiCounter, pc.pii);
        session.regexCounter = std::max(session.regexCounter, pc.regex);
        session.keywordCounter = std::max(session.keywordCounter, pc.keyword);
    }

    state.originalText = Utils::Utf8ToWide(body);
    state.redactedText = state.originalText;

    size_t piiCount = 0, regexCount = 0, keywordCount = 0;

    // Helper to redact a single text fragment with session caching and forward propagation
    auto redactTextFragment = [&](const std::wstring& text) -> std::wstring {
        std::wstring result = text;
        auto fragmentStart = std::chrono::high_resolution_clock::now();

        auto logPipelineStage = [&](const std::wstring& stage, const std::wstring& stageText) {
            const bool textSafe = stage.find(L"final redacted text") != std::wstring::npos ||
                stage.rfind(L"FINAL (text after AI/PII model", 0) == 0 || stage.rfind(L"CACHE_HIT", 0) == 0;
            LOG(textSafe ? L"[RedactionPipeline] " + stage + L": " + stageText : L"[RedactionPipeline] " + stage);
            if (logManager_->IsShowSensitive()) {
                LOG_SENSITIVE(L"[RedactionPipeline] " + stage + L": " + stageText);
            }
        };

        // Check fragment cache
        auto tCacheStart = std::chrono::high_resolution_clock::now();
        size_t textHash = Utils::HashWString(text);
        auto cacheIt = session.fragmentCache.find(textHash);
        auto tCacheEnd = std::chrono::high_resolution_clock::now();
        auto cacheLookupUs = std::chrono::duration_cast<std::chrono::microseconds>(tCacheEnd - tCacheStart).count();
        if (cacheIt != session.fragmentCache.end()) {
            const auto& cached = cacheIt->second;
            for (const auto& pair : cached.piiMap) state.piiMap[pair.first] = pair.second;
            for (const auto& pair : cached.regexMap) state.regexMap[pair.first] = pair.second;
            for (const auto& pair : cached.keywordMap) state.keywordMap[pair.first] = pair.second;
            if (logManager_->IsShowSensitive()) {
                LOG_SENSITIVE(L"[RedactionPipeline] CACHE_HIT original: " + text);
                std::wstring cachedEntities;
                for (const auto& pair : cached.piiMap) {
                    cachedEntities += L"  label=" + pair.first + L" text=[" + pair.second + L"]\n";
                }
                if (!cachedEntities.empty()) {
                    LOG_SENSITIVE(L"[RedactionPipeline] CACHE_HIT cached entities:\n" + cachedEntities);
                }
            }
            logPipelineStage(L"CACHE_HIT (skipping redaction engines)", cached.redactedText);
            auto totalUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::high_resolution_clock::now() - fragmentStart).count();
            LOG(L"[RedactionPipeline] TIMING total=" + std::to_wstring(totalUs) + L"us cache_lookup=" + std::to_wstring(cacheLookupUs) + L"us");
            return cached.redactedText;
        }

        if (logManager_->IsShowSensitive()) {
            logPipelineStage(L"INPUT (text seen by AI/PII model)", result);
        }

        std::map<std::wstring, std::wstring> fragPii, fragRegex, fragKeyword;
        long long piiModelUs = 0, rulesUs = 0;
        result = RedactFragmentUnified(text, profile, session, fragPii, fragRegex, fragKeyword, piiModelUs, rulesUs);
        for (const auto& pair : fragPii) state.piiMap[pair.first] = pair.second;
        for (const auto& pair : fragRegex) state.regexMap[pair.first] = pair.second;
        for (const auto& pair : fragKeyword) state.keywordMap[pair.first] = pair.second;
        if (profile.useOpenAIModel && detector_ && detector_->IsInitialized() && !profile.enabledPIITypes.empty()) {
            logPipelineStage(L"AFTER_PII_MODEL (text seen by span rule engine)", result);
        }
        logPipelineStage(L"AFTER_FORWARD_PROPAGATION (final redacted text)", result);

        // Store in fragment cache
        CachedFragment cached;
        cached.redactedText = result;
        cached.piiMap = std::move(fragPii);
        cached.regexMap = std::move(fragRegex);
        cached.keywordMap = std::move(fragKeyword);
        session.fragmentCache[textHash] = std::move(cached);

        auto totalUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::high_resolution_clock::now() - fragmentStart).count();
        LOG(L"[RedactionPipeline] TIMING total=" + std::to_wstring(totalUs) + L"us cache_lookup=" + std::to_wstring(cacheLookupUs) + L"us pii_model=" + std::to_wstring(piiModelUs) + L"us span_rules=" + std::to_wstring(rulesUs) + L"us");

        return result;
    };

    // Deny-all tree walk: redact every string value in the request JSON,
    // skipping only the machine-structural keys and tool machinery above.
    // This covers fields the old messages-only allowlist missed — Anthropic
    // "thinking" blocks, "tool_result" content, OpenAI "reasoning_content",
    // "system", and any field providers add in the future. Tool declarations
    // and tool names are exempted because providers validate them — a
    // placeholder there 400s the request; the data tools carry (content,
    // arguments, input, output) stays scanned.
    bool parsedJson = false;
    try {
        auto jsonBody = json::parse(body);
        parsedJson = true;
        RedactJsonStrings(jsonBody, "", kWalkAtRoot, redactTextFragment);
        // Injected after redaction so keywords/regex/PII rules never rewrite
        // the notice text or its placeholder examples.
        ApplyPromptNotice(profile, method, path, jsonBody);
        auto jsonSerializeStart = std::chrono::high_resolution_clock::now();
        state.redactedText = Utils::Utf8ToWide(jsonBody.dump());
        auto jsonSerializeUs = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::high_resolution_clock::now() - jsonSerializeStart).count();
        LOGF(L"[RedactionPipeline] JSON_SERIALIZE elapsed_us=%lld", jsonSerializeUs);
    } catch (const json::exception&) {
        // Not valid JSON — fall through to full-body redaction below.
    }

    // Fallback: redact the entire body as plain text
    if (!parsedJson) {
        auto logFallbackStage = [&](const std::wstring& stage, const std::wstring& stageText) {
            const bool textSafe = stage.find(L"final redacted text") != std::wstring::npos ||
                stage.rfind(L"FINAL (text after AI/PII model", 0) == 0 || stage.rfind(L"CACHE_HIT", 0) == 0;
            LOG(textSafe ? L"[RedactionPipeline] " + stage + L": " + stageText : L"[RedactionPipeline] " + stage);
            if (logManager_->IsShowSensitive()) {
                LOG_SENSITIVE(L"[RedactionPipeline] " + stage + L": " + stageText);
            }
        };

        auto fragmentStart = std::chrono::high_resolution_clock::now();

        // Check fragment cache for the full body
        auto tCacheStart = std::chrono::high_resolution_clock::now();
        size_t bodyHash = Utils::HashWString(state.redactedText);
        auto cacheIt = session.fragmentCache.find(bodyHash);
        auto tCacheEnd = std::chrono::high_resolution_clock::now();
        auto cacheLookupUs = std::chrono::duration_cast<std::chrono::microseconds>(tCacheEnd - tCacheStart).count();
        if (cacheIt != session.fragmentCache.end()) {
            const auto& cached = cacheIt->second;
            for (const auto& pair : cached.piiMap) state.piiMap[pair.first] = pair.second;
            for (const auto& pair : cached.regexMap) state.regexMap[pair.first] = pair.second;
            for (const auto& pair : cached.keywordMap) state.keywordMap[pair.first] = pair.second;
            state.redactedText = cached.redactedText;
            logFallbackStage(L"CACHE_HIT (skipping redaction engines)", state.redactedText);
            auto totalUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::high_resolution_clock::now() - fragmentStart).count();
            LOG(L"[RedactionPipeline] TIMING total=" + std::to_wstring(totalUs) + L"us cache_lookup=" + std::to_wstring(cacheLookupUs) + L"us");
        } else {
            if (logManager_->IsShowSensitive()) {
                logFallbackStage(L"INPUT (text seen by AI/PII model)", state.redactedText);
            }

            std::map<std::wstring, std::wstring> fragPii, fragRegex, fragKeyword;
            long long piiModelUs = 0, rulesUs = 0;
            state.redactedText = RedactFragmentUnified(state.redactedText, profile, session, fragPii, fragRegex, fragKeyword, piiModelUs, rulesUs);
            for (const auto& pair : fragPii) state.piiMap[pair.first] = pair.second;
            for (const auto& pair : fragRegex) state.regexMap[pair.first] = pair.second;
            for (const auto& pair : fragKeyword) state.keywordMap[pair.first] = pair.second;
            if (profile.useOpenAIModel && detector_ && detector_->IsInitialized() && !profile.enabledPIITypes.empty()) {
                logFallbackStage(L"AFTER_PII_MODEL (text seen by span rule engine)", state.redactedText);
            }
            logFallbackStage(L"AFTER_FORWARD_PROPAGATION (final redacted text)", state.redactedText);

            // Store in fragment cache
            CachedFragment cached;
            cached.redactedText = state.redactedText;
            cached.piiMap = std::move(fragPii);
            cached.regexMap = std::move(fragRegex);
            cached.keywordMap = std::move(fragKeyword);
            session.fragmentCache[bodyHash] = std::move(cached);

            auto totalUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::high_resolution_clock::now() - fragmentStart).count();
            LOG(L"[RedactionPipeline] TIMING total=" + std::to_wstring(totalUs) + L"us cache_lookup=" + std::to_wstring(cacheLookupUs) + L"us pii_model=" + std::to_wstring(piiModelUs) + L"us span_rules=" + std::to_wstring(rulesUs) + L"us");
        }
    }

    piiCount = state.piiMap.size();
    regexCount = state.regexMap.size();
    keywordCount = state.keywordMap.size();

    // Sensitive redaction logging (raw values, only when show-sensitive is on)
    if (logManager_->IsShowSensitive()) {
        for (const auto& [label, original] : state.piiMap) {
            auto itType = session.piiTypeMap.find(original);
            std::wstring type = (itType != session.piiTypeMap.end()) ? itType->second : L"unknown";
            LOG_SENSITIVE(L"[REDACTED: " + type + L"] raw=\"" + original + L"\"");
        }
        for (const auto& [label, original] : state.regexMap) {
            LOG_SENSITIVE(L"[REDACTED: regex] raw=\"" + original + L"\"");
        }
        for (const auto& [label, original] : state.keywordMap) {
            LOG_SENSITIVE(L"[REDACTED: keyword] raw=\"" + original + L"\"");
        }
    }

    // Record session matches
    {
        std::lock_guard<std::mutex> lock(matchMutex_);
        auto& tracker = matchTrackers_[profile.id];
        auto now = std::chrono::system_clock::now();
        auto time = std::chrono::system_clock::to_time_t(now);
        std::wstring timeStr = Utils::FormatLocalizedTime(time);

        for (const auto& [label, original] : state.piiMap) {
            SessionMatch m;
            m.type = LocString(L"MatchType_PII");
            m.matchedText = original;
            auto itType = session.piiTypeMap.find(original);
            m.detail = (itType != session.piiTypeMap.end()) ? itType->second : L"";
            m.timestamp = timeStr;
            tracker.matches.push_back(m);
        }
        for (const auto& [label, original] : state.regexMap) {
            SessionMatch m;
            m.type = LocString(L"MatchType_Regex");
            m.matchedText = original;
            m.detail = L"";
            m.timestamp = timeStr;
            tracker.matches.push_back(m);
        }
        for (const auto& [label, original] : state.keywordMap) {
            SessionMatch m;
            m.type = LocString(L"MatchType_Keyword");
            m.matchedText = original;
            m.detail = L"";
            m.timestamp = timeStr;
            tracker.matches.push_back(m);
        }
        while (tracker.matches.size() > MatchTracker::MAX_MATCHES) {
            tracker.matches.pop_front();
        }
    }

    std::wstring summary = LocFormat(L"ProxyLog_Request", { Utils::Utf8ToWide(method), path });
    if (piiCount > 0) summary += L" | " + LocFormat(L"ProxyLog_PII", { std::to_wstring(piiCount) });
    if (regexCount > 0) summary += L" | " + LocFormat(L"ProxyLog_Regex", { std::to_wstring(regexCount) });
    if (keywordCount > 0) summary += L" | " + LocFormat(L"ProxyLog_Keywords", { std::to_wstring(keywordCount) });

    std::wstring details;
    if (logManager_->IsShowSensitive()) {
        std::wstring bodyPreview = state.originalText;
        if (bodyPreview.length() > 50000) bodyPreview = bodyPreview.substr(0, 50000) + L"...[truncated]";
        details = L"=== RAW REQUEST BODY (from client) ===\n" + bodyPreview + L"\n";
    }
    std::wstring redactedPreview = state.redactedText;
    if (redactedPreview.length() > 50000) redactedPreview = redactedPreview.substr(0, 50000) + L"...[truncated]";
    details += L"=== REDACTED REQUEST BODY (to upstream) ===\n" + redactedPreview;

    logManager_->AddLog(profile.alias, LogDirection::UserToProxy, summary, details);

    // Persist any counter growth before the redacted body is forwarded, so a
    // crash after this point cannot lose label numbers that already went out.
    {
        std::lock_guard<std::mutex> lock(stateFileMutex_);
        if (stateLoaded_) {
            auto& pc = persistedCounters_[profile.id];
            bool dirty = false;
            if (session.piiCounter > pc.pii) { pc.pii = session.piiCounter; dirty = true; }
            if (session.regexCounter > pc.regex) { pc.regex = session.regexCounter; dirty = true; }
            if (session.keywordCounter > pc.keyword) { pc.keyword = session.keywordCounter; dirty = true; }
            if (dirty) SavePersistedCountersLocked();
        }
    }

    return Utils::WideToUtf8(state.redactedText);
}

std::string ProxyEngine::ProcessResponse([[maybe_unused]] const ApiKeyProfile& profile, const std::string& responseBody,
    const std::vector<std::pair<std::wstring, std::wstring>>& responseHeaders,
    const RedactionState& state) {

    bool hadRedaction = !state.piiMap.empty() || !state.regexMap.empty() || !state.keywordMap.empty();

    std::string result;
    if (IsSSE(responseHeaders) && hadRedaction) {
        // Only rebuild SSE when we actually performed redaction
        result = RebuildSSE(responseBody, state);
    } else if (IsSSE(responseHeaders) && !hadRedaction) {
        // No redaction — pass through raw SSE body exactly as received
        result = responseBody;
    } else {
        std::wstring wResponse = Utils::Utf8ToWide(responseBody);
        wResponse = UnredactAll(wResponse, state);
        result = Utils::WideToUtf8(wResponse);
    }

    return result;
}

bool ProxyEngine::ForwardToUpstream(const std::wstring& upstreamUrl, const std::wstring& apiKey,
    const std::wstring& profileAlias,
    const std::string& method, const std::wstring& path,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::string& body,
    int& statusCode,
    std::vector<std::pair<std::wstring, std::wstring>>& responseHeaders,
    std::string& responseBody) {

    responseBody.clear();
    auto upstreamStart = std::chrono::high_resolution_clock::now();
    bool ok = ForwardToUpstreamStreaming(upstreamUrl, apiKey, profileAlias, method, path, headers, body,
        statusCode, responseHeaders,
        [&responseBody](const char* data, size_t len) {
            responseBody.append(data, len);
            return true;
        },
        nullptr);
    auto upstreamUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::high_resolution_clock::now() - upstreamStart).count();
    LOGF(L"[Upstream] ROUNDTRIP elapsed_us=%lld", upstreamUs);
    if (!ok) return false;

    std::wstring upstreamResponsePreview = Utils::Utf8ToWide(responseBody);
    if (upstreamResponsePreview.length() > 50000) upstreamResponsePreview = upstreamResponsePreview.substr(0, 50000) + L"...[truncated]";

    std::wstring headerSummary;
    for (const auto& [name, value] : responseHeaders) {
        headerSummary += name + L": " + value + L"; ";
    }

    LOG(L"[Upstream] Response: " + std::to_wstring(statusCode) + L" | " + std::to_wstring(responseBody.size()) + L" bytes");
    LOG(L"[Upstream] Response headers:\n" + StandardResponseHeaders(responseHeaders));
    if (logManager_->IsShowSensitive()) {
        LOG_SENSITIVE(L"[Upstream] Response headers (sensitive):\n" + headerSummary);
    }
    LOG(L"[Upstream] Response body:\n" + upstreamResponsePreview);
    LOG_TRAFFIC(L"UPSTREAM_IN",
        std::to_wstring(statusCode) + L"\r\n" +
        headerSummary + L"\r\n" +
        Utils::Utf8ToWide(responseBody));
    logManager_->AddLog(profileAlias, LogDirection::LLMToProxy,
        L"Upstream response: " + std::to_wstring(statusCode) + L" | " + std::to_wstring(responseBody.size()) + L" bytes",
        L"=== HEADERS FROM UPSTREAM ===\n" + headerSummary +
        L"\n=== BODY FROM UPSTREAM ===\n" + upstreamResponsePreview);

    return true;
}

bool ProxyEngine::ForwardToUpstreamStreaming(const std::wstring& upstreamUrl, const std::wstring& apiKey,
    const std::wstring& profileAlias,
    const std::string& method, const std::wstring& path,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::string& body,
    int& statusCode,
    std::vector<std::pair<std::wstring, std::wstring>>& responseHeaders,
    std::function<bool(const char* data, size_t len)> onBodyChunk,
    std::function<void(int statusCode, const std::vector<std::pair<std::wstring, std::wstring>>& headers)> onHeaders) {

#ifdef _WIN32
    URL_COMPONENTS urlComp = { sizeof(URL_COMPONENTS) };
    urlComp.dwSchemeLength = (DWORD)-1;
    urlComp.dwHostNameLength = (DWORD)-1;
    urlComp.dwUrlPathLength = (DWORD)-1;
    urlComp.dwExtraInfoLength = (DWORD)-1;

    WinHttpCrackUrl(upstreamUrl.c_str(), 0, 0, &urlComp);

    std::wstring hostName(urlComp.lpszHostName, urlComp.dwHostNameLength);
    std::wstring urlPath(urlComp.lpszUrlPath, urlComp.dwUrlPathLength);
    INTERNET_PORT port = urlComp.nPort;
    DWORD scheme = urlComp.nScheme;

    HINTERNET hSession = WinHttpOpen(Utils::HttpUserAgentW(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;

    HINTERNET hConnect = WinHttpConnect(hSession, hostName.c_str(), port, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); return false; }

    // Smart path concatenation: deduplicate overlapping segments
    // e.g. upstream=/api/v1 + incoming=/v1/chat → /api/v1/chat
    std::wstring fullPath = urlPath;
    if (!fullPath.empty() && fullPath.back() == L'/') fullPath.pop_back();

    if (!path.empty()) {
        size_t maxCommon = std::min(fullPath.length(), path.length());
        size_t common = 0;
        for (size_t i = 1; i <= maxCommon; ++i) {
            if (fullPath.substr(fullPath.length() - i) == path.substr(0, i)) {
                common = i;
            }
        }
        if (common > 0) {
            fullPath = fullPath.substr(0, fullPath.length() - common);
        }
        if (!fullPath.empty() && !path.empty() && fullPath.back() == L'/' && path.front() == L'/') {
            fullPath.pop_back();
        }
        fullPath += path;
    }
    std::wstring wMethod = Utils::Utf8ToWide(method);

    DWORD flags = (scheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, wMethod.c_str(), fullPath.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return false; }

    // Set explicit upstream timeouts so a stalled upstream cannot hang the proxy
    // indefinitely. Values are generous to account for large request bodies and
    // long streaming responses.
    WinHttpSetTimeouts(hRequest, 30000, 30000, 120000, 300000);

    // Enable automatic gzip/deflate decompression. WinHTTP adds its own
    // Accept-Encoding header when this option is enabled, so we strip any
    // client-provided Accept-Encoding below to avoid duplicate/conflicting
    // encodings.
    DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof(decompression));

    // Build headers string, stripping hop-by-hop and accept-encoding headers.
    // Client credential headers (Authorization, x-api-key, api-key) are
    // forwarded with the real upstream key substituted for whatever value the
    // client sent — agents commonly send placeholders (e.g. Claude Code's
    // dummy ANTHROPIC_AUTH_TOKEN) and expect the proxy to hold the real key.
    // The client's auth style is preserved (Authorization keeps its scheme,
    // x-api-key/api-key take the raw key), so both OpenAI-style Bearer and
    // Anthropic-style x-api-key upstreams work without agent sniffing. If the
    // client sent no credential header at all, default to Authorization:
    // Bearer as before.
    auto isCredentialHeader = [](const std::wstring& lowerName) {
        return lowerName == L"authorization" || lowerName == L"x-api-key" || lowerName == L"api-key";
    };
    auto substituteKey = [](const std::wstring& lowerName, const std::wstring& value, const std::wstring& key) {
        if (lowerName == L"authorization") {
            size_t sp = value.find(L' ');
            if (sp != std::wstring::npos) {
                // Preserve the client's scheme (e.g. Bearer) when present.
                return value.substr(0, sp) + L" " + key;
            }
        }
        return key;
    };
    auto credentialValueEmpty = [](const std::wstring& lowerName, const std::wstring& value) {
        if (lowerName == L"authorization") {
            size_t sp = value.find(L' ');
            if (sp == std::wstring::npos) return true;
            size_t firstNonSpace = value.find_first_not_of(L" \t\r\n", sp + 1);
            return firstNonSpace == std::wstring::npos;
        }
        return value.find_first_not_of(L" \t\r\n") == std::wstring::npos;
    };

    std::wstring headerString;
    std::wstring logHeaderString; // log-safe headers (API key masked unless show-sensitive mode is on)
    bool clientSentCredential = false;
    for (const auto& [name, value] : headers) {
        std::wstring lowerName = Utils::ToLower(name);
        if (lowerName == L"host" || lowerName == L"proxy-authorization") continue;
        if (lowerName == L"connection" || lowerName == L"keep-alive" || lowerName == L"proxy-connection" || lowerName == L"content-length" || lowerName == L"accept-encoding") continue;
        if (isCredentialHeader(lowerName)) {
            if (!apiKey.empty() && credentialValueEmpty(lowerName, value)) {
                // Client sent an empty/whitespace credential (e.g. "Bearer " with no token).
                // Treat it as if no credential was sent so we inject the stored key below.
                continue;
            }
            clientSentCredential = true;
            if (apiKey.empty()) {
                // No stored key: preserve whatever the client sent rather than overwriting with empty.
                headerString += name + L": " + value + L"\r\n";
                logHeaderString += name + L": " + (logManager_->IsShowSensitive() ? value : L"<REDACTED>") + L"\r\n";
            } else {
                headerString += name + L": " + substituteKey(lowerName, value, apiKey) + L"\r\n";
                logHeaderString += name + L": " + substituteKey(lowerName, value, L"<REDACTED>") + L"\r\n";
            }
            continue;
        }
        headerString += name + L": " + value + L"\r\n";
        logHeaderString += name + L": " + value + L"\r\n";
    }
    if (!clientSentCredential && !apiKey.empty()) {
        headerString += L"Authorization: Bearer " + apiKey + L"\r\n";
        logHeaderString += L"Authorization: Bearer <REDACTED>\r\n";
    }
    const std::wstring& headersForLog = logManager_->IsShowSensitive() ? headerString : logHeaderString;

    // Log what we're about to send upstream
    std::wstring upstreamBodyPreview = Utils::Utf8ToWide(body);
    if (upstreamBodyPreview.length() > 50000) upstreamBodyPreview = upstreamBodyPreview.substr(0, 50000) + L"...[truncated]";
    LOG(L"[Upstream] Request: " + wMethod + L" " + Utils::MaskUrlQueryValues(fullPath));
    LOG(L"[Upstream] Request headers:\n" + Utils::MaskHeadersForLog(headerString));
    LOG(L"[Upstream] Request body:\n" + upstreamBodyPreview);
    if (logManager_->IsShowSensitive()) {
        LOG_SENSITIVE(L"[Upstream] Request headers (sensitive):\n" + headerString);
    }
    LOG_TRAFFIC(L"UPSTREAM_OUT",
        wMethod + L" " + fullPath + L"\r\n" +
        headersForLog + L"\r\n" +
        Utils::Utf8ToWide(body));
    logManager_->AddLog(profileAlias, LogDirection::ProxyToLLM,
        L"Upstream request: " + wMethod + L" " + fullPath,
        L"=== HEADERS SENT TO UPSTREAM ===\n" + headersForLog +
        L"\n=== BODY SENT TO UPSTREAM ===\n" + upstreamBodyPreview);

    BOOL sent = WinHttpSendRequest(hRequest, headerString.c_str(), (DWORD)-1, (void*)body.c_str(), (DWORD)body.size(), (DWORD)body.size(), 0);
    if (!sent) {
    LOG(L"[Upstream] Request FAILED: WinHttpSendRequest failed");
        logManager_->AddLog(profileAlias, LogDirection::ProxyToLLM,
            L"Upstream request FAILED", L"WinHttpSendRequest failed");
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    BOOL received = WinHttpReceiveResponse(hRequest, nullptr);
    if (!received) {
    LOG(L"[Upstream] Response FAILED: WinHttpReceiveResponse failed");
        logManager_->AddLog(profileAlias, LogDirection::LLMToProxy,
            L"Upstream response FAILED", L"WinHttpReceiveResponse failed");
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    DWORD statusCodeSize = sizeof(statusCode);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusCodeSize, WINHTTP_NO_HEADER_INDEX);

    // Read response headers
    DWORD headerSize = 0;
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &headerSize, WINHTTP_NO_HEADER_INDEX);
    if (headerSize > 0) {
        std::vector<wchar_t> rawHeaders(headerSize / sizeof(wchar_t));
        if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, rawHeaders.data(), &headerSize, WINHTTP_NO_HEADER_INDEX)) {
            std::wstring headersStr(rawHeaders.data());
            std::wistringstream headerStream(headersStr);
            std::wstring line;
            while (std::getline(headerStream, line)) {
                if (line.empty() || line == L"\r") continue;
                size_t colon = line.find(L':');
                if (colon != std::wstring::npos) {
                    std::wstring name = line.substr(0, colon);
                    std::wstring value = line.substr(colon + 1);
                    size_t start = value.find_first_not_of(L" \t\r");
                    if (start != std::wstring::npos) value = value.substr(start);
                    responseHeaders.push_back({name, value});
                }
            }
        }
    }

    std::wstring headerSummary;
    for (const auto& [name, value] : responseHeaders) {
        headerSummary += name + L": " + value + L"; ";
    }
    LOG(L"[Upstream] Response headers:\n" + StandardResponseHeaders(responseHeaders));
    if (logManager_->IsShowSensitive()) {
        LOG_SENSITIVE(L"[Upstream] Response headers (sensitive):\n" + headerSummary);
    }

    if (onHeaders) {
        onHeaders(statusCode, responseHeaders);
    }

    // Stream body chunks as they arrive
    DWORD bytesAvailable = 0;
    size_t totalBytes = 0;
    while (WinHttpQueryDataAvailable(hRequest, &bytesAvailable) && bytesAvailable > 0) {
        std::vector<char> buffer(bytesAvailable);
        DWORD bytesRead = 0;
        if (WinHttpReadData(hRequest, buffer.data(), bytesAvailable, &bytesRead)) {
            if (bytesRead > 0) {
                if (!onBodyChunk(buffer.data(), bytesRead)) {
                    LOG(L"[Upstream] Streaming aborted by consumer");
                    break;
                }
                totalBytes += bytesRead;
            }
        }
    }

    LOG(L"[Upstream] Streamed response: " + std::to_wstring(statusCode) + L" | " + std::to_wstring(totalBytes) + L" bytes");
    logManager_->AddLog(profileAlias, LogDirection::LLMToProxy,
        L"Upstream streaming response: " + std::to_wstring(statusCode) + L" | " + std::to_wstring(totalBytes) + L" bytes",
        L"=== HEADERS FROM UPSTREAM ===\n" + headerSummary);

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return true;

#else // POSIX: libcurl upstream client
    // NOTE: the path-concatenation, credential-substitution and logging logic
    // below mirrors the WinHTTP branch above; keep the two in sync.

    // Crack upstreamUrl into scheme/host[:port]/path (WinHttpCrackUrl
    // counterpart; curl re-parses the port from the rebuilt URL).
    const std::string upstreamNarrow = Utils::WideToUtf8(upstreamUrl);
    std::string scheme = "http";
    std::string hostPort;
    std::wstring urlPath;
    {
        std::string rest = upstreamNarrow;
        const size_t schemeEnd = rest.find("://");
        if (schemeEnd != std::string::npos) {
            scheme = rest.substr(0, schemeEnd);
            rest = rest.substr(schemeEnd + 3);
        }
        const size_t slash = rest.find('/');
        hostPort = (slash == std::string::npos) ? rest : rest.substr(0, slash);
        urlPath = Utils::Utf8ToWide((slash == std::string::npos) ? "" : rest.substr(slash));
    }

    // Smart path concatenation: deduplicate overlapping segments
    // e.g. upstream=/api/v1 + incoming=/v1/chat → /api/v1/chat
    std::wstring fullPath = urlPath;
    if (!fullPath.empty() && fullPath.back() == L'/') fullPath.pop_back();

    if (!path.empty()) {
        size_t maxCommon = std::min(fullPath.length(), path.length());
        size_t common = 0;
        for (size_t i = 1; i <= maxCommon; ++i) {
            if (fullPath.substr(fullPath.length() - i) == path.substr(0, i)) {
                common = i;
            }
        }
        if (common > 0) {
            fullPath = fullPath.substr(0, fullPath.length() - common);
        }
        if (!fullPath.empty() && !path.empty() && fullPath.back() == L'/' && path.front() == L'/') {
            fullPath.pop_back();
        }
        fullPath += path;
    }
    std::wstring wMethod = Utils::Utf8ToWide(method);

    // Build headers, stripping hop-by-hop and accept-encoding headers.
    // Client credential headers (Authorization, x-api-key, api-key) are
    // forwarded with the real upstream key substituted for whatever value the
    // client sent — agents commonly send placeholders (e.g. Claude Code's
    // dummy ANTHROPIC_AUTH_TOKEN) and expect the proxy to hold the real key.
    // The client's auth style is preserved (Authorization keeps its scheme,
    // x-api-key/api-key take the raw key), so both OpenAI-style Bearer and
    // Anthropic-style x-api-key upstreams work without agent sniffing. If the
    // client sent no credential header at all, default to Authorization:
    // Bearer as before.
    auto isCredentialHeader = [](const std::wstring& lowerName) {
        return lowerName == L"authorization" || lowerName == L"x-api-key" || lowerName == L"api-key";
    };
    auto substituteKey = [](const std::wstring& lowerName, const std::wstring& value, const std::wstring& key) {
        if (lowerName == L"authorization") {
            size_t sp = value.find(L' ');
            if (sp != std::wstring::npos) {
                // Preserve the client's scheme (e.g. Bearer) when present.
                return value.substr(0, sp) + L" " + key;
            }
        }
        return key;
    };
    auto credentialValueEmpty = [](const std::wstring& lowerName, const std::wstring& value) {
        if (lowerName == L"authorization") {
            size_t sp = value.find(L' ');
            if (sp == std::wstring::npos) return true;
            size_t firstNonSpace = value.find_first_not_of(L" \t\r\n", sp + 1);
            return firstNonSpace == std::wstring::npos;
        }
        return value.find_first_not_of(L" \t\r\n") == std::wstring::npos;
    };

    std::wstring headerString;
    std::wstring logHeaderString; // log-safe headers (API key masked unless show-sensitive mode is on)
    bool clientSentCredential = false;
    for (const auto& [name, value] : headers) {
        std::wstring lowerName = Utils::ToLower(name);
        if (lowerName == L"host" || lowerName == L"proxy-authorization") continue;
        if (lowerName == L"connection" || lowerName == L"keep-alive" || lowerName == L"proxy-connection" || lowerName == L"content-length" || lowerName == L"accept-encoding") continue;
        if (isCredentialHeader(lowerName)) {
            if (!apiKey.empty() && credentialValueEmpty(lowerName, value)) {
                // Client sent an empty/whitespace credential (e.g. "Bearer " with no token).
                // Treat it as if no credential was sent so we inject the stored key below.
                continue;
            }
            clientSentCredential = true;
            if (apiKey.empty()) {
                // No stored key: preserve whatever the client sent rather than overwriting with empty.
                headerString += name + L": " + value + L"\r\n";
                logHeaderString += name + L": " + (logManager_->IsShowSensitive() ? value : L"<REDACTED>") + L"\r\n";
            } else {
                headerString += name + L": " + substituteKey(lowerName, value, apiKey) + L"\r\n";
                logHeaderString += name + L": " + substituteKey(lowerName, value, L"<REDACTED>") + L"\r\n";
            }
            continue;
        }
        headerString += name + L": " + value + L"\r\n";
        logHeaderString += name + L": " + value + L"\r\n";
    }
    if (!clientSentCredential && !apiKey.empty()) {
        headerString += L"Authorization: Bearer " + apiKey + L"\r\n";
        logHeaderString += L"Authorization: Bearer <REDACTED>\r\n";
    }
    const std::wstring& headersForLog = logManager_->IsShowSensitive() ? headerString : logHeaderString;

    // Log what we're about to send upstream
    std::wstring upstreamBodyPreview = Utils::Utf8ToWide(body);
    if (upstreamBodyPreview.length() > 50000) upstreamBodyPreview = upstreamBodyPreview.substr(0, 50000) + L"...[truncated]";
    LOG(L"[Upstream] Request: " + wMethod + L" " + Utils::MaskUrlQueryValues(fullPath));
    LOG(L"[Upstream] Request headers:\n" + Utils::MaskHeadersForLog(headerString));
    LOG(L"[Upstream] Request body:\n" + upstreamBodyPreview);
    if (logManager_->IsShowSensitive()) {
        LOG_SENSITIVE(L"[Upstream] Request headers (sensitive):\n" + headerString);
    }
    LOG_TRAFFIC(L"UPSTREAM_OUT",
        wMethod + L" " + fullPath + L"\r\n" +
        headersForLog + L"\r\n" +
        Utils::Utf8ToWide(body));
    logManager_->AddLog(profileAlias, LogDirection::ProxyToLLM,
        L"Upstream request: " + wMethod + L" " + fullPath,
        L"=== HEADERS SENT TO UPSTREAM ===\n" + headersForLog +
        L"\n=== BODY SENT TO UPSTREAM ===\n" + upstreamBodyPreview);

    struct UpstreamCurlContext {
        CURL* curl = nullptr;
        int statusCode = 0;
        std::vector<std::pair<std::wstring, std::wstring>>* responseHeaders = nullptr;
        std::function<bool(const char*, size_t)>* onBodyChunk = nullptr;
        std::function<void(int, const std::vector<std::pair<std::wstring, std::wstring>>& )>* onHeaders = nullptr;
        bool abortedByConsumer = false;
        size_t totalBytes = 0;
    };

    CURL* curl = curl_easy_init();
    if (!curl) return false;

    UpstreamCurlContext ctx;
    ctx.curl = curl;
    ctx.responseHeaders = &responseHeaders;
    ctx.onBodyChunk = &onBodyChunk;
    ctx.onHeaders = &onHeaders;

    const std::string fullUrl = scheme + "://" + hostPort + Utils::WideToUtf8(fullPath.empty() ? L"/" : fullPath);
    curl_easy_setopt(curl, CURLOPT_URL, fullUrl.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::HttpUserAgentA());
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.data());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    // Explicit upstream timeouts so a stalled upstream cannot hang the proxy
    // indefinitely (30 s connect; abort when the transfer stalls below
    // 1 byte/s for 300 s, matching the WinHTTP receive timeout).
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 30000L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 300L);
    // Automatic gzip/deflate decompression (curl adds its own Accept-Encoding;
    // any client-provided one is stripped above, like the WinHTTP branch).
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");

    struct curl_slist* headerList = nullptr;
    for (const auto& h : Utils::Split(headerString, L'\n')) {
        const std::string narrow = Utils::WideToUtf8(Utils::Trim(h));
        if (!narrow.empty()) headerList = curl_slist_append(headerList, narrow.c_str());
    }
    // WinHTTP never sends Expect: 100-continue; suppress curl's automatic one
    // so onHeaders fires exactly once with the final response.
    headerList = curl_slist_append(headerList, "Expect:");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headerList);

    auto headerCb = +[](char* buffer, size_t size, size_t nitems, void* userdata) -> size_t {
        const size_t len = size * nitems;
        auto* c = static_cast<UpstreamCurlContext*>(userdata);
        std::string line(buffer, len);
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.empty()) {
            // End of a header block: invoke onHeaders with the final status
            // (interim 1xx blocks are skipped).
            long status = 0;
            curl_easy_getinfo(c->curl, CURLINFO_RESPONSE_CODE, &status);
            if (status >= 200) {
                c->statusCode = static_cast<int>(status);
                if (c->onHeaders && *c->onHeaders) {
                    (*c->onHeaders)(c->statusCode, *c->responseHeaders);
                }
            }
            return len;
        }
        const size_t colon = line.find(':');
        if (colon != std::string::npos && colon > 0) {
            std::string name = line.substr(0, colon);
            std::string value = line.substr(colon + 1);
            const size_t start = value.find_first_not_of(" \t");
            if (start != std::string::npos) value = value.substr(start);
            c->responseHeaders->push_back({Utils::Utf8ToWide(name), Utils::Utf8ToWide(value)});
        }
        return len;
    };
    auto writeCb = +[](char* ptr, size_t size, size_t nmemb, void* userdata) -> size_t {
        const size_t len = size * nmemb;
        auto* c = static_cast<UpstreamCurlContext*>(userdata);
        if (len > 0 && c->onBodyChunk && *c->onBodyChunk) {
            if (!(*c->onBodyChunk)(ptr, len)) {
                c->abortedByConsumer = true;
                return 0;
            }
            c->totalBytes += len;
        }
        return len;
    };
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);

    const CURLcode res = curl_easy_perform(curl);
    statusCode = ctx.statusCode;
    curl_slist_free_all(headerList);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK && !ctx.abortedByConsumer) {
    LOG(L"[Upstream] Response FAILED: curl_easy_perform failed: " + Utils::Utf8ToWide(curl_easy_strerror(res)));
        logManager_->AddLog(profileAlias, LogDirection::LLMToProxy,
            L"Upstream response FAILED",
            L"curl_easy_perform failed: " + Utils::Utf8ToWide(curl_easy_strerror(res)));
        return false;
    }
    if (ctx.abortedByConsumer) {
        LOG(L"[Upstream] Streaming aborted by consumer");
    }

    std::wstring headerSummary;
    for (const auto& [name, value] : responseHeaders) {
        headerSummary += name + L": " + value + L"; ";
    }
    LOG(L"[Upstream] Response headers:\n" + StandardResponseHeaders(responseHeaders));
    if (logManager_->IsShowSensitive()) {
        LOG_SENSITIVE(L"[Upstream] Response headers (sensitive):\n" + headerSummary);
    }
    LOG(L"[Upstream] Streamed response: " + std::to_wstring(statusCode) + L" | " + std::to_wstring(ctx.totalBytes) + L" bytes");
    logManager_->AddLog(profileAlias, LogDirection::LLMToProxy,
        L"Upstream streaming response: " + std::to_wstring(statusCode) + L" | " + std::to_wstring(ctx.totalBytes) + L" bytes",
        L"=== HEADERS FROM UPSTREAM ===\n" + headerSummary);
    return true;
#endif
}

void ProxyEngine::UpdateStats([[maybe_unused]] const ApiKeyProfile& profile,
    [[maybe_unused]] size_t piiCount, [[maybe_unused]] size_t regexCount,
    [[maybe_unused]] size_t keywordCount) {
    // Stats are updated via the settings manager externally
    // This is a placeholder for future real-time stat updates
    if (onUpdate_) {
        onUpdate_();
    }
}

void ProxyEngine::ClearSessionMatches(const std::wstring& profileId) {
    std::lock_guard<std::mutex> lock(matchMutex_);
    auto it = matchTrackers_.find(profileId);
    if (it != matchTrackers_.end()) {
        it->second.matches.clear();
    }
}

std::vector<SessionMatch> ProxyEngine::GetSessionMatches(const std::wstring& profileId) const {
    std::lock_guard<std::mutex> lock(matchMutex_);
    std::vector<SessionMatch> result;
    auto it = matchTrackers_.find(profileId);
    if (it != matchTrackers_.end()) {
        result.assign(it->second.matches.begin(), it->second.matches.end());
    }
    return result;
}

} // namespace AgentRedactor
