#pragma once

#include <nlohmann/json.hpp>
#include <string>

namespace AgentRedactor {
struct SupportReportResult {
    bool success = false;
    long statusCode = 0;
    std::wstring reference;
    std::wstring error;
};

class SupportReportClient {
public:
    static SupportReportResult Submit(const nlohmann::json& report);
    static void WarmUp();
    static std::wstring Endpoint();
};
}
