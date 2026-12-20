#pragma once

#include <string>
#include "platform_compat.h"

// Runtime-gated logging (controlled by the app's logging options):
//   LOG / LOGF               - tagged [standard]; written when "Enable logging" is on.
//                              Default for non-sensitive / redacted diagnostics; eligible
//                              for problem reports.
//   LOG_SENSITIVE / ...F     - tagged [sensitive]; written only when BOTH "Enable logging"
//                              and "Show sensitive" are on. Never included in reports.
//   LOG_LOCAL / LOG_LOCALF   - tagged [local-only]; written when "Enable logging" is on,
//                              but excluded from reports (verbose token/label dumps).
//   LOG_LIFECYCLE / LOGF_... - tagged [local-only]; always written; reserved for
//                              app-lifecycle diagnostics (no user request content).
#define LOG(msg) ::AgentRedactor::Utils::LogMessage(msg)
#define LOGF(fmt, ...) ::AgentRedactor::Utils::LogMessage(::AgentRedactor::Utils::FormatString(fmt, __VA_ARGS__))
#define LOG_SENSITIVE(msg) ::AgentRedactor::Utils::LogSensitiveMessage(msg)
#define LOG_SENSITIVEF(fmt, ...) ::AgentRedactor::Utils::LogSensitiveMessage(::AgentRedactor::Utils::FormatString(fmt, __VA_ARGS__))
#define LOG_LOCAL(msg) ::AgentRedactor::Utils::LogLocalMessage(msg)
#define LOG_LOCALF(fmt, ...) ::AgentRedactor::Utils::LogLocalMessage(::AgentRedactor::Utils::FormatString(fmt, __VA_ARGS__))
#define LOG_LIFECYCLE(msg) ::AgentRedactor::Utils::LogLifecycleMessage(msg)
#define LOGF_LIFECYCLE(fmt, ...) ::AgentRedactor::Utils::LogLifecycleMessage(::AgentRedactor::Utils::FormatString(fmt, __VA_ARGS__))
#define LOG_TRAFFIC(direction, data) ::AgentRedactor::Utils::LogTrafficMessage(direction, data)

namespace AgentRedactor {
namespace Utils {
    template<typename... Args>
    std::wstring FormatString(const wchar_t* fmt, Args... args) {
#ifdef _WIN32
        int size = _snwprintf(nullptr, 0, fmt, args...);
        if (size <= 0) return L"";
        std::wstring result(size, L'\0');
        _snwprintf(result.data(), result.size() + 1, fmt, args...);
        return result;
#else
        // glibc swprintf reports no would-be size on truncation; grow instead.
        // Cap the growth so a malformed format/arg (e.g. a wide `%s` where `%ls`
        // was needed, or an invalid multibyte) cannot drive an allocation up to
        // the machine's whole RAM and crash with std::bad_alloc. ~16 MiB of log
        // text is far beyond any legitimate line this helper is asked to format.
        const size_t kMaxBufferBytes = 16ull * 1024 * 1024;
        for (size_t size = 256; size <= kMaxBufferBytes; size *= 2) {
            std::wstring result(size, L'\0');
            int n = swprintf(result.data(), result.size(), fmt, args...);
            if (n >= 0 && static_cast<size_t>(n) < result.size()) {
                result.resize(static_cast<size_t>(n));
                return result;
            }
        }
        // swprintf kept failing (bad specifier / invalid multibyte). Return a
        // fixed placeholder rather than allocate without bound.
        return L"[format error]";
#endif
    }
}
}
