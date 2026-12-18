#include "log_manager.h"
#include "utils.h"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <nlohmann/json.hpp>
#include <sstream>

namespace AgentRedactor {
namespace {
constexpr const wchar_t* kCurrentDiagnosticsFile = L"support_diagnostics.json";
constexpr const wchar_t* kPreviousDiagnosticsFile = L"support_diagnostics.previous.json";

std::wstring CurrentTime() {
    auto now = std::chrono::system_clock::now();
    auto time = std::chrono::system_clock::to_time_t(now);
    std::wstring timeStr(64, L'\0');
    struct tm timeinfo;
    localtime_s(&timeinfo, &time);
    wcsftime(timeStr.data(), timeStr.size(), L"%H:%M:%S", &timeinfo);
    timeStr.resize(wcslen(timeStr.c_str()));
    return timeStr;
}

std::wstring CurrentUtcTimestamp() {
    auto now = std::chrono::system_clock::now();
    auto time = std::chrono::system_clock::to_time_t(now);
    struct tm timeinfo {};
#ifdef _WIN32
    gmtime_s(&timeinfo, &time);
#else
    gmtime_r(&time, &timeinfo);
#endif
    std::wstring result(64, L'\0');
    wcsftime(result.data(), result.size(), L"%Y-%m-%dT%H:%M:%SZ", &timeinfo);
    result.resize(wcslen(result.c_str()));
    return result;
}

std::wstring Bounded(const std::wstring& value, size_t maximum) {
    if (value.size() <= maximum) return value;
    return value.substr(0, maximum) + L"...[truncated]";
}
}

LogManager::LogManager(const std::filesystem::path& diagnosticsDir) {
    if (!diagnosticsDir.empty()) InitializeDiagnostics(diagnosticsDir);
}

void LogManager::InitializeDiagnostics(const std::filesystem::path& directory) {
    diagnosticsDir_ = directory;
    std::error_code ec;
    std::filesystem::create_directories(diagnosticsDir_, ec);
    const auto current = diagnosticsDir_ / kCurrentDiagnosticsFile;
    const auto previous = diagnosticsDir_ / kPreviousDiagnosticsFile;
    if (std::filesystem::exists(current, ec)) {
        std::filesystem::remove(previous, ec);
        ec.clear();
        std::filesystem::rename(current, previous, ec);
    }
    LoadPreviousDiagnostics(previous);
}

void LogManager::LoadPreviousDiagnostics(const std::filesystem::path& path) {
    try {
        std::ifstream input(path);
        if (!input) return;
        nlohmann::json saved;
        input >> saved;
        if (!saved.is_array()) return;
        for (const auto& item : saved) {
            if (!item.is_object()) continue;
            LogEntry entry;
            entry.id = Utils::Utf8ToWide(item.value("id", std::string()));
            entry.timestamp = Utils::Utf8ToWide(item.value("timestamp", std::string()));
            entry.session = L"previous";
            entry.direction = LogDirection::Diagnostic;
            entry.summary = Bounded(Utils::Utf8ToWide(item.value("summary", std::string())), 256);
            entry.details = Bounded(Utils::Utf8ToWide(item.value("details", std::string())), 512);
            entry.sensitivity = LogSensitivity::Shareable;
            if (entry.id.empty()) entry.id = Utils::GenerateUUID();
            if (entry.timestamp.empty()) entry.timestamp = CurrentUtcTimestamp();
            diagnostics_.push_back(std::move(entry));
        }
        TrimDiagnosticsLocked();
    } catch (...) {
        diagnostics_.clear();
    }
}

void LogManager::AddLog(const std::wstring& profileAlias, LogDirection direction, const std::wstring& summary, const std::wstring& details) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!loggingEnabled_) return;

    LogEntry entry;
    entry.id = Utils::GenerateUUID();
    entry.timestamp = CurrentTime();
    entry.session = L"current";
    entry.profileAlias = profileAlias;
    entry.direction = direction;
    entry.summary = summary;
    entry.details = details;

    logs_.push_back(std::move(entry));
    while (logs_.size() > MAX_LOGS) {
        logs_.pop_front();
    }
}

void LogManager::AddDiagnostic(const std::wstring& summary, const std::wstring& details) {
    std::lock_guard<std::mutex> lock(mutex_);
    LogEntry entry;
    entry.id = Utils::GenerateUUID();
    entry.timestamp = CurrentUtcTimestamp();
    entry.session = L"current";
    entry.direction = LogDirection::Diagnostic;
    entry.summary = Bounded(summary, 256);
    entry.details = Bounded(details, 512);
    entry.sensitivity = LogSensitivity::Shareable;
    diagnostics_.push_back(entry);
    TrimDiagnosticsLocked();
    SaveDiagnosticsLocked();
    Utils::LogShareableMessage(entry.summary + (entry.details.empty() ? L"" : L"\n" + entry.details));
}

size_t LogManager::DiagnosticsBytesLocked() const {
    size_t total = 0;
    for (const auto& entry : diagnostics_) {
        total += Utils::WideToUtf8(entry.summary).size();
        total += Utils::WideToUtf8(entry.details).size();
    }
    return total;
}

void LogManager::TrimDiagnosticsLocked() {
    while (diagnostics_.size() > MAX_DIAGNOSTICS ||
           (!diagnostics_.empty() && DiagnosticsBytesLocked() > MAX_DIAGNOSTIC_BYTES)) {
        diagnostics_.pop_front();
    }
}

void LogManager::SaveDiagnosticsLocked() const {
    if (diagnosticsDir_.empty()) return;
    try {
        nlohmann::json saved = nlohmann::json::array();
        for (const auto& entry : diagnostics_) {
            if (entry.session != L"current") continue;
            saved.push_back({
                {"id", Utils::WideToUtf8(entry.id)},
                {"timestamp", Utils::WideToUtf8(entry.timestamp)},
                {"summary", Utils::WideToUtf8(entry.summary)},
                {"details", Utils::WideToUtf8(entry.details)},
                {"sensitivity", "shareable"}
            });
        }
        const auto destination = diagnosticsDir_ / kCurrentDiagnosticsFile;
        auto temporary = destination;
        temporary += L".tmp";
        {
            std::ofstream output(temporary, std::ios::trunc);
            output << saved.dump(2);
            if (!output) {
                output.close();
                std::error_code ec;
                std::filesystem::remove(temporary, ec);
                return;
            }
        }
        std::error_code ec;
        std::filesystem::rename(temporary, destination, ec);
        if (ec) {
            ec.clear();
            std::filesystem::remove(destination, ec);
            ec.clear();
            std::filesystem::rename(temporary, destination, ec);
            if (ec) std::filesystem::remove(temporary, ec);
        }
    } catch (...) {
    }
}

std::vector<LogEntry> LogManager::GetRecentLogs(size_t count) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<LogEntry> result;
    size_t start = logs_.size() > count ? logs_.size() - count : 0;
    for (size_t i = start; i < logs_.size(); ++i) {
        result.push_back(logs_[i]);
    }
    return result;
}

std::vector<LogEntry> LogManager::GetLogsForProfile(const std::wstring& alias, size_t count) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<LogEntry> result;
    for (auto it = logs_.rbegin(); it != logs_.rend() && result.size() < count; ++it) {
        if (it->profileAlias == alias) {
            result.push_back(*it);
        }
    }
    std::reverse(result.begin(), result.end());
    return result;
}

std::vector<LogEntry> LogManager::GetShareableLogs(size_t count) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<LogEntry> result;
    const size_t start = diagnostics_.size() > count ? diagnostics_.size() - count : 0;
    for (size_t i = start; i < diagnostics_.size(); ++i) {
        if (diagnostics_[i].sensitivity == LogSensitivity::Shareable) {
            result.push_back(diagnostics_[i]);
        }
    }
    return result;
}

void LogManager::ClearLogs() {
    std::lock_guard<std::mutex> lock(mutex_);
    logs_.clear();
    diagnostics_.clear();
    if (!diagnosticsDir_.empty()) {
        std::error_code ec;
        std::filesystem::remove(diagnosticsDir_ / kCurrentDiagnosticsFile, ec);
        std::filesystem::remove(diagnosticsDir_ / kPreviousDiagnosticsFile, ec);
    }
}

void LogManager::SetLoggingEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    loggingEnabled_ = enabled;
    if (!enabled) showSensitive_ = false;
    // Keep the file-logging gate in sync (single source of truth is here).
    Utils::SetFileLoggingEnabled(enabled);
}

bool LogManager::IsLoggingEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return loggingEnabled_;
}

void LogManager::SetShowSensitive(bool show) {
    std::lock_guard<std::mutex> lock(mutex_);
    showSensitive_ = show;
}

bool LogManager::IsShowSensitive() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return showSensitive_;
}

} // namespace AgentRedactor
