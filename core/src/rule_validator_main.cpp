// Standalone rule-package validator for CI prechecks (community and official).
// Links only rule_core.cpp + nlohmann_json — no ONNX Runtime, network, or storage deps.
#include "rule_core.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace AgentRedactor;

namespace {

bool ReadTextFile(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

std::wstring DeterministicRedact(const std::wstring& text, const CompiledRuleSet& cs, std::wstring* roundTrip = nullptr) {
    auto sel = FindRedactionSpans(text, cs, {}, false);
    std::wstring out;
    std::vector<std::wstring> originals;
    size_t cursor = 0;
    int idx = 0;
    for (const auto& s : sel.selected) {
        if (s.start < cursor || s.end > text.size()) continue;
        out.append(text, cursor, s.start - cursor);
        std::wstring label = L"<<REDACTED_" + std::to_wstring(idx++) + L">>";
        out += label;
        originals.push_back(text.substr(s.start, s.end - s.start));
        cursor = s.end;
    }
    out.append(text, cursor, std::wstring::npos);
    if (roundTrip) {
        std::wstring rt = out;
        for (size_t i = 0; i < originals.size(); ++i) {
            std::wstring label = L"<<REDACTED_" + std::to_wstring(i) + L">>";
            size_t p = 0;
            while ((p = rt.find(label, p)) != std::wstring::npos) {
                rt.replace(p, label.size(), originals[i]);
                p += originals[i].size();
            }
        }
        *roundTrip = rt;
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "--selftest" || mode == "selftest") {
        bool ok = RunRuleSelfTest();
        std::cout << (ok ? "RULE_SELFTEST_OK\n" : "RULE_SELFTEST_FAIL\n");
        return ok ? 0 : 1;
    }
    if ((mode == "validate" || mode == "check" || mode == "--validate") && argc >= 3) {
        std::string path = argv[2];
        std::string raw;
        if (!ReadTextFile(path, raw)) {
            std::cout << "RULES_FILE_UNREADABLE " << path << "\n";
            return 1;
        }
        RuleJson doc;
        try { doc = RuleJson::parse(raw); }
        catch (const std::exception& e) {
            std::cout << "RULES_JSON_INVALID " << e.what() << "\n";
            return 1;
        }
        RulePackage pkg;
        RuleJson errors;
        std::string topErr;
        int topStatus = 0;
        bool ok = ValidateAndParsePackage(doc, pkg, errors, topErr, topStatus);
        RuleJson report = {{"valid", ok}, {"package", topStatus}};
        if (ok) {
            report["id"] = RuleWideToUtf8(pkg.id);
            report["name"] = RuleWideToUtf8(pkg.name);
            report["ruleCount"] = pkg.rules.size();
            report["defaultEnabled"] = pkg.defaultEnabled;
            std::cout << report.dump(2) << "\n";
        } else {
            report["message"] = topErr;
            if (!errors.empty() && errors.is_object()) {
                report["errors"] = errors.value("errors", RuleJson::array());
                report["totalErrors"] = errors.value("totalErrors", 0);
            }
            std::cout << report.dump(2) << "\n";
            return 1;
        }

        bool runFuzz = false;
        std::string testsPath;
        if (mode == "check") {
            runFuzz = true;
            if (argc >= 4) testsPath = argv[3];
        }
        if (!testsPath.empty()) {
            std::string traw;
            if (!ReadTextFile(testsPath, traw)) { std::cerr << "tests file unreadable\n"; return 1; }
            RuleJson tdoc = RuleJson::parse(traw);
            int failures = 0;
            size_t totalCases = 0;
            auto runCaseList = [&](const RuleJson& list, const std::vector<PackRule>& activeRules, const std::string& label) {
                for (const auto& c : list) {
                    std::string inputUtf8;
                    bool hasInput = false;
                    if (c.contains("input") && c["input"].is_string()) {
                        inputUtf8 = c["input"].get<std::string>();
                        hasInput = true;
                    } else if (c.contains("input_parts") && c["input_parts"].is_array()) {
                        hasInput = true;
                        for (const auto& part : c["input_parts"]) {
                            if (!part.is_string()) { hasInput = false; break; }
                            inputUtf8 += part.get<std::string>();
                        }
                    }
                    if (!hasInput || (c.contains("expected") && !c["expected"].is_string())) {
                        ++failures;
                        std::cerr << "invalid test case missing string input/expected in " << label << "\n";
                        continue;
                    }
                    ++totalCases;
                    std::wstring input = RuleUtf8ToWide(inputUtf8);
                    std::wstring expected = c.contains("expected") ? RuleUtf8ToWide(c["expected"].get<std::string>()) : input;
                    auto cs = CompiledRuleSet::Build(activeRules);
                    std::wstring roundTrip;
                    std::wstring got = DeterministicRedact(input, *cs, &roundTrip);
                    if (got != expected || roundTrip != input) {
                        ++failures;
                        std::cerr << "FAIL case in " << label << ": input='" << inputUtf8
                                  << "' expected='" << RuleWideToUtf8(expected)
                                  << "' got='" << RuleWideToUtf8(got) << "'\n";
                    }
                }
            };
            if (tdoc.contains("rule_cases") && tdoc["rule_cases"].is_array()) {
                for (const auto& rc : tdoc["rule_cases"]) {
                    std::wstring rid = RuleUtf8ToWide(rc.value("rule_id", std::string()));
                    std::vector<PackRule> one;
                    for (auto r : pkg.rules) if (r.id == rid) {
                        r.enabled = true;
                        one.push_back(r);
                    }
                    if (one.empty()) { std::cerr << "test references unknown rule_id\n"; ++failures; continue; }
                    if (rc.contains("cases") && rc["cases"].is_array()) runCaseList(rc["cases"], one, RuleWideToUtf8(rid));
                }
            }
            if (tdoc.contains("package_cases") && tdoc["package_cases"].is_array()) {
                std::vector<PackRule> active;
                for (const auto& r : pkg.rules) if (r.enabled) active.push_back(r);
                runCaseList(tdoc["package_cases"], active, "package_cases");
            }
            std::cout << "TESTS_RUN total=" << totalCases << " failures=" << failures << "\n";
            if (failures > 0) return 1;
        }

        if (runFuzz) {
            const std::vector<std::wstring> probes = {
                std::wstring(8000, L'a'), std::wstring(8000, L'0'), std::wstring(8000, L' '),
                std::wstring(L"sk-") + std::wstring(8000, L'A'), std::wstring(L"api_key=") + std::wstring(8000, L'x'),
                std::wstring(L"-----BEGIN RSA PRIVATE KEY-----") + std::wstring(8000, L'a'),
                std::wstring(8000, L'1') + std::wstring(L".") + std::wstring(8000, L'2'),
                std::wstring(L"password=") + std::wstring(8000, L'x') + std::wstring(L"()"),
                std::wstring(L"secret_access_key=") + std::wstring(8000, L'a') + std::wstring(L"!"),
            };
            int slowCount = 0;
            for (const auto& r : pkg.rules) {
                if (r.type != L"regex") continue;
                std::cerr << "[fuzz] rule " << RuleWideToUtf8(r.id) << std::endl;
                std::vector<PackRule> single{r};
                auto ct0 = std::chrono::steady_clock::now();
                auto one = CompiledRuleSet::Build(single);
                auto ct1 = std::chrono::steady_clock::now();
                double compileMs = std::chrono::duration<double, std::milli>(ct1 - ct0).count();
                std::cout << "COMPILE_MS rule=" << RuleWideToUtf8(r.id) << " ms=" << compileMs << "\n";
                for (const auto& probe : probes) {
                    auto t0 = std::chrono::steady_clock::now();
                    volatile size_t sink = 0;
                    SpanSelection sel = FindRedactionSpans(probe, *one, {}, false);
                    sink = sink + sel.selected.size();
                    (void)sink;
                    auto t1 = std::chrono::steady_clock::now();
                    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
                    if (ms > 500.0) {
                        ++slowCount;
                        std::cerr << "REDOS_SLOW rule=" << RuleWideToUtf8(r.id) << " ms=" << ms << "\n";
                    }
                }
            }
            std::cout << "FUZZ_DONE slowRules=" << slowCount << "\n";
            if (slowCount > 0) return 1;
        }
        return 0;
    }
    std::cerr << "usage: rule-validator validate <pkg.arpkg.json> | check <pkg.arpkg.json> [tests.json] | --selftest\n";
    return 2;
}
