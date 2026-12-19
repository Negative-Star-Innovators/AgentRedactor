#include "pch.h"
#include "SupportReportClient.h"
#include "utils.h"
#include <winhttp.h>

namespace AgentRedactor {
namespace {
struct WinHttpHandle {
    HINTERNET value = nullptr;
    ~WinHttpHandle() { if (value) WinHttpCloseHandle(value); }
    operator HINTERNET() const { return value; }
};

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

SupportReportResult SupportReportClient::Submit(const nlohmann::json& report) {
    const std::wstring url = Endpoint();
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
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) {
        return Failure(0, L"Invalid support endpoint.");
    }
    const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
    if (!secure && parts.nScheme != INTERNET_SCHEME_HTTP) {
        return Failure(0, L"Unsupported support endpoint.");
    }

    WinHttpHandle session{ WinHttpOpen(L"AgentRedactor/SupportReport", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0) };
    if (!session) return Failure(0, L"Could not initialize the network connection.");
    WinHttpSetTimeouts(session, 15000, 15000, 15000, 15000);
    WinHttpHandle connect{ WinHttpConnect(session, host, parts.nPort, 0) };
    if (!connect) return Failure(0, L"Could not connect to the support service.");

    const std::wstring target = std::wstring(path) + extra;
    WinHttpHandle request{ WinHttpOpenRequest(connect, L"POST", target.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0) };
    if (!request) return Failure(0, L"Could not create the support request.");
    const std::string body = report.dump();
    const wchar_t headers[] = L"Content-Type: application/json; charset=utf-8";
    if (!WinHttpSendRequest(request, headers, static_cast<DWORD>(-1L),
            const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
            static_cast<DWORD>(body.size()), 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        return Failure(0, L"The support service could not be reached.");
    }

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
