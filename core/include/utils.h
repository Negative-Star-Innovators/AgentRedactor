#pragma once

#include <string>
#include <vector>
#include <filesystem>
#include <functional>
#include <optional>
#include "platform_compat.h"
#include "logging.h"

namespace AgentRedactor {
namespace Utils {

void InitializeLogging(const std::filesystem::path& logDir = L"", bool rotatePrevious = true);
void LogMessage(const std::wstring& message);
// Always-written lifecycle diagnostics (no user content allowed).
void LogLifecycleMessage(const std::wstring& message);
// Raw/unredacted values: tagged [sensitive], written only when both Enable logging and Show sensitive are on.
void LogSensitiveMessage(const std::wstring& message);
// Verbose non-report diagnostics: tagged [local-only], written only when Enable logging is on.
void LogLocalMessage(const std::wstring& message);
void SetSensitiveLoggingEnabled(bool enabled);
bool IsSensitiveLoggingEnabled();
void ClearLogFiles();

struct StandardLogRecord {
    std::wstring timestamp;
    std::wstring session;
    std::wstring summary;
    std::wstring details;
};
std::vector<StandardLogRecord> ReadStandardLogs(size_t maxCount = 100);
std::wstring MaskUrlQueryValues(const std::wstring& value);
std::wstring MaskHeadersForLog(const std::wstring& rawHeaders);

// Runtime flag backing LOG/LOGF/LOG_TRAFFIC. LogManager is the single
// source of truth and pushes changes here via SetFileLoggingEnabled.
void SetFileLoggingEnabled(bool enabled);
bool IsFileLoggingEnabled();

// Separate development debug traffic log.
void InitializeDebugTrafficLogging(const std::filesystem::path& logDir = L"");
void LogTrafficMessage(const std::wstring& direction, const std::wstring& message);

std::wstring Utf8ToWide(const std::string& utf8);
std::string WideToUtf8(const std::wstring& wide);
std::wstring ToLower(const std::wstring& str);
std::wstring Trim(const std::wstring& str);
bool StartsWith(const std::wstring& str, const std::wstring& prefix);
bool EndsWith(const std::wstring& str, const std::wstring& suffix);
std::vector<std::wstring> Split(const std::wstring& str, wchar_t delimiter);
std::wstring Join(const std::vector<std::wstring>& parts, const std::wstring& delimiter);
std::wstring ReplaceAll(const std::wstring& str, const std::wstring& from, const std::wstring& to);
std::wstring ReplaceAllCaseInsensitive(const std::wstring& str, const std::wstring& from, const std::wstring& to);

// Rewrites the "{,N}" / "{,}" quantifier shorthand (common user input; valid
// in .NET/PCRE/JS Annex-B, invalid in std::regex ECMAScript) into "{0,N}" /
// "{0,}" so validation and the runtime engine agree. Escaped braces are left
// alone. Anything else is returned unchanged.
std::wstring NormalizeRegexBraces(const std::wstring& pattern);

size_t HashCombine(size_t seed, size_t value);
size_t HashWString(const std::wstring& str);

// System memory report (observability only). Returns the total physical RAM
// and the bytes currently available to the process, or 0 when the value could
// not be determined. Linux reads MemTotal/MemAvailable from /proc/meminfo;
// macOS reads hw.memsize + host_statistics64; Windows reads
// GlobalMemoryStatusEx. Used to size the ONNX Runtime CPU
// memory arena, which otherwise grows (power-of-two) toward the machine's
// total RAM and can request ~RAMSIZE in one go that overcommit refuses.
struct SystemMemory {
    size_t totalBytes = 0;     // total physical RAM
    size_t availableBytes = 0; // currently available to commit
};
SystemMemory GetSystemMemory();
size_t GetProcessRssBytes();

// Number of physical CPU cores (SMT siblings counted once), or 0 if it
// cannot be determined. Windows: GetLogicalProcessorInformationEx;
// macOS: hw.physicalcpu; Linux: unique (physical id, core id) pairs from
// /proc/cpuinfo. Used to budget inference threads politeness-style (~75% of
// physical cores) — SMT siblings add almost nothing to the bandwidth-bound
// inference workload while raising its scratch-memory footprint.
int GetPhysicalCoreCount();

std::optional<std::wstring> ReadFileAsString(const std::filesystem::path& path);
bool WriteStringToFile(const std::filesystem::path& path, const std::wstring& content);
bool FileExists(const std::filesystem::path& path);
bool CreateDirectoryRecursive(const std::filesystem::path& path);
std::filesystem::path GetAppDataPath();
std::filesystem::path GetExecutablePath();
std::filesystem::path GetCurrentLogFilePath();
// MSIX/Store sandboxes virtualize %APPDATA%: the app's own file I/O is
// translated to Local\Packages\<pkg>\LocalCache\Roaming\..., so the literal
// path passed to a NON-sandboxed child process (Notepad/Explorer via
// ShellExecuteW) does not exist there even though the app's own
// exists()/file I/O passes. Opens the handle through the app's own
// (translated) I/O and asks Windows for the final on-disk path, so host
// tools can actually find it. Returns an empty path when it cannot be
// opened/resolved. A no-op (path unchanged) on non-Windows builds.
std::filesystem::path GetHostVisiblePath(const std::filesystem::path& path);
void LogShutdown();

std::wstring GetCurrentMonth();
int64_t GetCurrentTimestamp();
std::wstring GenerateUUID();
std::wstring FormatSize(size_t size);

// Locale-aware formatting helpers
std::wstring FormatLocalizedFloat(double value, int precision = 6);
double ParseLocalizedFloat(const std::wstring& text);
std::wstring FormatLocalizedTime(const std::time_t& time);
std::wstring FormatLocalizedDateTime(const std::time_t& time);

// User-Agent sent on app-originated HTTP. When AGENTREDACTOR_CI is set (CI
// and test runs), the "(CI)" suffix marks the traffic so the analytics
// pipeline can exclude it from download/model statistics.
const wchar_t* HttpUserAgentW();
const char* HttpUserAgentA();

// Simple synchronous HTTP(S) GET helpers, shared by the update
// manager and the first-run model downloader. Follow redirects across hosts
// (the update feed and GitHub release assets both 302). Never throw.
bool HttpGetString(const std::wstring& url, std::string& outBody);
// Resumes from an existing non-empty `destPath` via a Range request when the
// server honors it (206); a 200 restarts from zero. Fails when the server
// reports a total size and fewer bytes arrive (truncated transfer).
bool HttpDownloadFile(const std::wstring& url, const std::filesystem::path& destPath,
    const std::function<void(uint64_t downloaded, uint64_t total)>& progress = nullptr);
// Parallel variant for large files: probes the total size and range support,
// then downloads up to `maxSegments` ranges concurrently into `<destPath>.partN`
// files (each resumable) and concatenates them into `destPath`, verifying the
// final size. Part files are kept on failure so the next call resumes. Falls
// back to HttpDownloadFile when ranges are unsupported or the file is small.
bool HttpDownloadFileSegmented(const std::wstring& url, const std::filesystem::path& destPath,
    const std::function<void(uint64_t downloaded, uint64_t total)>& progress = nullptr,
    size_t maxSegments = 8);

} // namespace Utils
} // namespace AgentRedactor
