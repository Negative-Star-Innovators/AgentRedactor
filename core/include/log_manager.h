#pragma once

#include <string>
#include <vector>
#include <mutex>
#include <deque>
#include <filesystem>
// On Windows this must come before the class: windows.h (via winevent.h)
// defines IsLoggingEnabled -> IsLoggingEnabledW under UNICODE, and the
// declaration, definition and every call site must all see the macro.
#include "platform_compat.h"

namespace AgentRedactor {

enum class LogDirection {
    UserToProxy,
    ProxyToLLM,
    LLMToProxy,
    ProxyToUser,
    Diagnostic
};

enum class LogSensitivity {
    Shareable,
    Sensitive
};

struct LogEntry {
    std::wstring id;
    std::wstring timestamp;
    std::wstring session;
    std::wstring profileAlias;
    LogDirection direction;
    std::wstring summary;
    std::wstring details;
    LogSensitivity sensitivity = LogSensitivity::Sensitive;
};

class LogManager {
public:
    explicit LogManager(const std::filesystem::path& diagnosticsDir = L"");
    void AddLog(const std::wstring& profileAlias, LogDirection direction, const std::wstring& summary, const std::wstring& details = L"");
    void AddDiagnostic(const std::wstring& summary, const std::wstring& details = L"");
    std::vector<LogEntry> GetRecentLogs(size_t count = 100) const;
    std::vector<LogEntry> GetLogsForProfile(const std::wstring& alias, size_t count = 100) const;
    std::vector<LogEntry> GetShareableLogs(size_t count = 100) const;
    void ClearLogs();

    void SetLoggingEnabled(bool enabled);
    bool IsLoggingEnabled() const;
    void SetShowSensitive(bool show);
    bool IsShowSensitive() const;

private:
    void InitializeDiagnostics(const std::filesystem::path& directory);
    void LoadPreviousDiagnostics(const std::filesystem::path& path);
    void SaveDiagnosticsLocked() const;
    void TrimDiagnosticsLocked();
    size_t DiagnosticsBytesLocked() const;

    mutable std::mutex mutex_;
    std::deque<LogEntry> logs_;
    std::deque<LogEntry> diagnostics_;
    std::filesystem::path diagnosticsDir_;
    bool loggingEnabled_ = false;
    bool showSensitive_ = false;
    static constexpr size_t MAX_LOGS = 1000;
    static constexpr size_t MAX_DIAGNOSTICS = 100;
    static constexpr size_t MAX_DIAGNOSTIC_BYTES = 40 * 1024;
};

} // namespace AgentRedactor
