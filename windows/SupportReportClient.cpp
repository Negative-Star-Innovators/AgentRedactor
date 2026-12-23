#include "pch.h"
#include "SupportReportClient.h"
#include "utils.h"
#include <winhttp.h>
#include <atomic>
#include <memory>
#include <thread>

namespace AgentRedactor {
namespace {
struct WinHttpHandle {
    HINTERNET value = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle) : value(handle) {}
    ~WinHttpHandle() { if (value) WinHttpCloseHandle(value); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    operator HINTERNET() const { return value; }
};

struct SharedHttp {
    HINTERNET session = nullptr;
    HINTERNET connect = nullptr;
    std::wstring target;
    bool secure = false;
    ~SharedHttp() {
        if (connect) WinHttpCloseHandle(connect);
        if (session) WinHttpCloseHandle(session);
    }
};

std::shared_ptr<SharedHttp> GetSharedHttp() {
    static std::shared_ptr<SharedHttp> shared = [] {
        auto state = std::make_shared<SharedHttp>();
        const std::wstring url = SupportReportClient::Endpoint();
        URL_COMPONENTS parts = {};
        parts.dwStructSize = sizeof(parts);
        wchar_t host[256] = {};
        wchar_t path[2048] = {};
        wchar_t extra[256] = {};
        parts.lpszHostName = host;
        parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
        parts.lpszUrlPath = path;
        parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
        parts.lpszExtraInfo = extra;
        parts.dwExtraInfoLength = static_cast<DWORD>(std::size(extra));
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return state;
        if (parts.nScheme != INTERNET_SCHEME_HTTPS && parts.nScheme != INTERNET_SCHEME_HTTP) return state;
        state->secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
        state->target = std::wstring(path) + extra;

        state->session = WinHttpOpen(L"AgentRedactor/SupportReport", WINHTTP_ACCESS_TYPE_NO_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (state->session) {
            WinHttpSetTimeouts(state->session, 10000, 15000, 15000, 30000);
            state->connect = WinHttpConnect(state->session, host, parts.nPort, 0);
        }
        return state;
    }();
    return shared;
}

SupportReportResult Failure(long status, const std::wstring& message) {
    SupportReportResult result;
    result.statusCode = status;
    result.error = message;
    return result;
}
}

std::wstring SupportReportClient::Endpoint() {
    if (const wchar_t* override = _wgetenv(L"AGENTREDACTOR_SUPPORT_URL")) {
        if (*override) return override;
    }
    return L"https://api.agentredactor.negativestarinnovators.com/support/report";
}

void SupportReportClient::WarmUp() {
    static std::atomic<long long> lastWarmupMs{ 0 };
    const long long now = static_cast<long long>(GetTickCount64());
    long long prev = lastWarmupMs.load(std::memory_order_relaxed);
    if (now - prev < 60000) return;
    if (!lastWarmupMs.compare_exchange_strong(prev, now, std::memory_order_relaxed)) return;

    std::thread([] {
        auto state = GetSharedHttp();
        if (!state || !state->session || !state->connect) return;
        const std::wstring suffix = L"/support/report";
        std::wstring warmTarget = L"/";
        if (state->target.size() >= suffix.size() &&
            state->target.compare(state->target.size() - suffix.size(), suffix.size(), suffix) == 0) {
            warmTarget = state->target.substr(0, state->target.size() - suffix.size()) + L"/health";
        }
        WinHttpHandle request{ WinHttpOpenRequest(state->connect, L"GET", warmTarget.c_str(), nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, state->secure ? WINHTTP_FLAG_SECURE : 0) };
        if (!request) return;
        WinHttpSetTimeouts(request, 10000, 10000, 10000, 15000);
        if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request, nullptr)) {
            return;
        }
        for (;;) {
            DWORD available = 0;
            if (!WinHttpQueryDataAvailable(request, &available) || available == 0) break;
            char buffer[4096];
            const DWORD toRead = available < sizeof(buffer) ? available : static_cast<DWORD>(sizeof(buffer));
            DWORD read = 0;
            if (!WinHttpReadData(request, buffer, toRead, &read) || read == 0) break;
        }
    }).detach();
}

SupportReportResult SupportReportClient::Submit(const nlohmann::json& report) {
    const auto t0 = GetTickCount64();
    LOGF(L"[SupportReport] Submit entered");
    auto state = GetSharedHttp();
    if (!state || !state->session) return Failure(0, L"Could not initialize the network connection.");
    if (!state->connect) return Failure(0, L"Could not connect to the support service.");

    WinHttpHandle request{ WinHttpOpenRequest(state->connect, L"POST", state->target.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, state->secure ? WINHTTP_FLAG_SECURE : 0) };
    if (!request) return Failure(0, L"Could not create the support request.");
    LOGF(L"[SupportReport] request opened (t=%llums)", GetTickCount64() - t0);
    WinHttpSetTimeouts(request, 10000, 15000, 15000, 30000);
    const std::string body = report.dump();
    const wchar_t headers[] = L"Content-Type: application/json; charset=utf-8";
    LOGF(L"[SupportReport] sending %zuby body (t=%llums)", body.size(), GetTickCount64() - t0);
    if (!WinHttpSendRequest(request, headers, static_cast<DWORD>(-1L),
            const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
            static_cast<DWORD>(body.size()), 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        LOGF(L"[SupportReport] send/receive failed (t=%llums, le=%lu)", GetTickCount64() - t0, GetLastError());
        return Failure(0, L"The support service could not be reached.");
    }
    LOGF(L"[SupportReport] response received (t=%llums)", GetTickCount64() - t0);

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    std::string responseBody;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available)) break;
        if (available == 0) break;
        if (responseBody.size() + available > 64 * 1024) {
            return Failure(status, L"The support service returned an invalid response.");
        }
        std::string chunk(available, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(request, chunk.data(), available, &read)) break;
        responseBody.append(chunk.data(), read);
    }

    try {
        const auto response = nlohmann::json::parse(responseBody);
        LOGF(L"[SupportReport] Submit done: status=%lu (t=%llums)", status, GetTickCount64() - t0);
        if (status == 201 && response.contains("reference") && response["reference"].is_string()) {
            SupportReportResult result;
            result.success = true;
            result.statusCode = static_cast<long>(status);
            result.reference = Utils::Utf8ToWide(response["reference"].get<std::string>());
            return result;
        }
        if (response.contains("error") && response["error"].is_string()) {
            return Failure(status, Utils::Utf8ToWide(response["error"].get<std::string>()));
        }
    } catch (...) {
    }
    return Failure(status, L"The support service returned an unexpected response.");
}
}
