#pragma once

#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <map>
#include <unordered_map>
#include <deque>
#include <mutex>
#include <filesystem>
#include "platform_compat.h"
#include <functional>
#include "api_key_profile.h"
#include "pii_detector.h"
#include "regex_engine.h"
#include "keyword_engine.h"
#include "log_manager.h"

#ifdef _WIN32
#pragma comment(lib, "winhttp.lib")
#endif

namespace AgentRedactor {

struct RedactionState {
    std::wstring originalText;
    std::wstring redactedText;
    std::map<std::wstring, std::wstring> piiMap;
    std::map<std::wstring, std::wstring> regexMap;
    std::map<std::wstring, std::wstring> keywordMap;
};

struct SessionMatch {
    std::wstring type;
    std::wstring matchedText;
    std::wstring detail;
    std::wstring timestamp;
};

struct CachedFragment {
    std::wstring redactedText;
    std::map<std::wstring, std::wstring> piiMap;
    std::map<std::wstring, std::wstring> regexMap;
    std::map<std::wstring, std::wstring> keywordMap;
};

struct SessionState {
    size_t configHash = 0;
    std::unordered_map<size_t, CachedFragment> fragmentCache;
    std::map<std::wstring, std::wstring> piiLabelMap;
    std::map<std::wstring, std::wstring> piiTypeMap;
    std::map<std::wstring, std::wstring> regexLabelMap;
    std::map<std::wstring, std::wstring> keywordLabelMap;
    int piiCounter = 0;
    int regexCounter = 0;
    int keywordCounter = 0;
    std::shared_ptr<const CompiledRuleSet> compiledRules;
};

class ProxyEngine {
public:
    ProxyEngine(PIIDetector* detector, LogManager* logManager, std::function<void()> onUpdate);
    ~ProxyEngine() = default;

    std::string ProcessRequest(const ApiKeyProfile& profile, const std::string& method,
        const std::wstring& path, const std::vector<std::pair<std::wstring, std::wstring>>& headers,
        const std::string& body, RedactionState& state);

    std::string ProcessResponse(const ApiKeyProfile& profile, const std::string& responseBody,
        const std::vector<std::pair<std::wstring, std::wstring>>& responseHeaders,
        const RedactionState& state);

    bool ForwardToUpstream(const std::wstring& upstreamUrl, const std::wstring& apiKey,
        const std::wstring& profileAlias,
        const std::string& method, const std::wstring& path,
        const std::vector<std::pair<std::wstring, std::wstring>>& headers,
        const std::string& body,
        int& statusCode,
        std::vector<std::pair<std::wstring, std::wstring>>& responseHeaders,
        std::string& responseBody);

    // Stream the upstream response body to the client as it arrives. Returns
    // response headers via responseHeaders; each body chunk is passed to
    // onBodyChunk. If onBodyChunk returns false, streaming aborts.
    // onHeaders is invoked once as soon as the upstream status and headers
    // have been received, before any body chunks are delivered.
    bool ForwardToUpstreamStreaming(const std::wstring& upstreamUrl, const std::wstring& apiKey,
        const std::wstring& profileAlias,
        const std::string& method, const std::wstring& path,
        const std::vector<std::pair<std::wstring, std::wstring>>& headers,
        const std::string& body,
        int& statusCode,
        std::vector<std::pair<std::wstring, std::wstring>>& responseHeaders,
        std::function<bool(const char* data, size_t len)> onBodyChunk,
        std::function<void(int statusCode, const std::vector<std::pair<std::wstring, std::wstring>>& headers)> onHeaders = nullptr);

    void ClearSessionMatches(const std::wstring& profileId);
    std::vector<SessionMatch> GetSessionMatches(const std::wstring& profileId) const;

    // Persist per-profile label counters to this file so an engine restart
    // never reissues a live placeholder label. Counters only — no PII is
    // written. Call once at startup; empty path = persistence disabled.
    void SetStateFilePath(const std::filesystem::path& path);

    // Rebuild an SSE stream, unredacting labels that may be split across events.
    // Streaming handlers apply it incrementally to avoid buffering the entire
    // upstream response.
    std::string RebuildSSE(const std::string& sseBody, const RedactionState& state);

    nlohmann::json PreviewRedactText(const ApiKeyProfile& profile, const std::wstring& text, bool includeAiModel, bool includeRules = true);

private:
    size_t ComputeConfigHash(const ApiKeyProfile& profile);
    SessionState& GetSessionState(const std::wstring& profileId);
    std::vector<CandidateSpan> BuildAiCandidates(const std::wstring& text, const ApiKeyProfile& profile,
        bool includeAi, long long& piiModelUs);
    std::wstring AssembleFromSelection(const std::wstring& text, const SpanSelection& selection,
        SessionState& session, std::map<std::wstring, std::wstring>& fragPii,
        std::map<std::wstring, std::wstring>& fragRegex, std::map<std::wstring, std::wstring>& fragKeyword);
    std::wstring RedactFragmentUnified(const std::wstring& text, const ApiKeyProfile& profile,
        SessionState& session, std::map<std::wstring, std::wstring>& fragPii,
        std::map<std::wstring, std::wstring>& fragRegex, std::map<std::wstring, std::wstring>& fragKeyword,
        long long& piiModelUs, long long& rulesUs);
    std::wstring UnredactAll(const std::wstring& text, const RedactionState& state);
    bool IsSSE(const std::vector<std::pair<std::wstring, std::wstring>>& headers);
    void ApplyPromptNotice(const ApiKeyProfile& profile, const std::string& method,
        const std::wstring& path, nlohmann::json& jsonBody);
    void UpdateStats(const ApiKeyProfile& profile, size_t piiCount, size_t regexCount, size_t keywordCount);

    PIIDetector* detector_;
    LogManager* logManager_;
    std::function<void()> onUpdate_;
    RegexEngine regexEngine_;
    KeywordEngine keywordEngine_;
    std::unordered_map<std::wstring, SessionState> profileSessions_;

    // Persisted label-counter floors (see SetStateFilePath). The counters are
    // monotonically increasing and never reset, so a restarted engine mints
    // fresh label numbers instead of colliding with labels that may still be
    // referenced by provider-side conversation state.
    struct PersistedCounters {
        int pii = 0;
        int regex = 0;
        int keyword = 0;
    };
    void LoadPersistedCountersLocked();
    void SavePersistedCountersLocked();
    std::filesystem::path stateFilePath_;
    std::mutex stateFileMutex_;

    // Per-profile prompt notice idempotency and bounded cleanup queue. Keeps
    // only prompt text (never PII or message content), in memory only. When a
    // profile's injected prompt changes or is disabled, the previously sent
    // text is queued for removal from the system field for a few turns in case
    // a client persisted the proxy-modified system prompt.
    struct PromptTombstone {
        std::string text;
        int remainingRequests = 3;
    };
    std::mutex promptMutex_;
    std::unordered_map<std::wstring, std::vector<PromptTombstone>> promptTombstones_;
    std::unordered_map<std::wstring, std::string> lastInjectedPrompt_;
    std::map<std::wstring, PersistedCounters> persistedCounters_;
    bool stateLoaded_ = false;

    struct MatchTracker {
        std::deque<SessionMatch> matches;
        static constexpr size_t MAX_MATCHES = 200;
    };
    mutable std::mutex matchMutex_;
    std::unordered_map<std::wstring, MatchTracker> matchTrackers_;
};

} // namespace AgentRedactor
