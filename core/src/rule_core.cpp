#include "rule_core.h"
#include "builtin_rules_data.h"

#include <algorithm>
#include <cwctype>
#include <iomanip>
#include <random>
#include <sstream>

namespace AgentRedactor {
namespace {

bool ValidLocaleTagString(const std::string& tag) {
    if (tag.empty() || tag.size() > 35) return false;
    bool prevHyphen = true;
    for (unsigned char c : tag) {
        if (c == '-') {
            if (prevHyphen) return false;
            prevHyphen = true;
        } else {
            bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
            if (!alnum) return false;
            prevHyphen = false;
        }
    }
    return !prevHyphen;
}

bool ValidateI18nLabels(const RuleJson& i18n, bool isRule, std::wstring& defName,
    std::wstring& defDesc, std::string& err) {
    if (!i18n.is_object() || i18n.empty()) {
        err = "i18n must be a non-empty object";
        return false;
    }
    int defaultCount = 0;
    size_t maxName = isRule ? 120 : 100;
    size_t maxDesc = isRule ? 500 : 2000;
    for (auto it = i18n.begin(); it != i18n.end(); ++it) {
        if (!ValidLocaleTagString(it.key())) {
            err = "invalid locale tag in i18n: " + it.key();
            return false;
        }
        const auto& entry = it.value();
        if (!entry.is_object()) {
            err = "i18n entries must be objects";
            return false;
        }
        static const std::set<std::string> allowed = {"name", "description", "default"};
        for (auto k = entry.begin(); k != entry.end(); ++k) {
            if (!allowed.count(k.key())) {
                err = "i18n entries may only contain name, description, and default";
                return false;
            }
        }
        if (entry.contains("default")) {
            if (!entry["default"].is_boolean() || !entry["default"].get<bool>()) {
                err = "i18n default must be true when present";
                return false;
            }
            ++defaultCount;
            defName.clear();
            defDesc.clear();
        }
        if (!entry.contains("name") || !entry["name"].is_string()) {
            err = "each i18n entry requires a non-empty string name";
            return false;
        }
        std::wstring name = RuleTrim(RuleUtf8ToWide(entry["name"].get<std::string>()));
        if (name.empty() || name.size() > maxName || name.find(L'\0') != std::wstring::npos) {
            err = std::string("i18n name must be 1-") + std::to_string(maxName) + " characters without NUL";
            return false;
        }
        std::wstring desc;
        if (entry.contains("description")) {
            if (!entry["description"].is_string()) {
                err = "i18n description must be a string";
                return false;
            }
            desc = RuleUtf8ToWide(entry["description"].get<std::string>());
            if (desc.size() > maxDesc || desc.find(L'\0') != std::wstring::npos) {
                err = "i18n description exceeds length limit or contains NUL";
                return false;
            }
        }
        if (entry.value("default", false)) {
            defName = name;
            defDesc = desc;
        }
    }
    if (defaultCount != 1) {
        err = "i18n must have exactly one entry with default: true";
        return false;
    }
    return true;
}

} // namespace
} // namespace AgentRedactor

namespace AgentRedactor {
namespace {

std::wstring DecodeUtf8(const std::string& s) {
    std::vector<uint32_t> cps;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0;
        size_t need = 1;
        if (c < 0x80) { cp = c; need = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; need = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; need = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; need = 4; }
        else { cps.push_back(0xFFFD); ++i; continue; }
        if (i + need > s.size()) { cps.push_back(0xFFFD); break; }
        bool valid = true;
        for (size_t k = 1; k < need; ++k) {
            unsigned char cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0) != 0x80) { valid = false; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (!valid) { cps.push_back(0xFFFD); ++i; continue; }
        cps.push_back(cp);
        i += need;
    }
    std::wstring out;
    for (uint32_t cp : cps) {
        if (sizeof(wchar_t) == 2 && cp > 0xFFFF) {
            cp -= 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(static_cast<wchar_t>(cp));
        }
    }
    return out;
}

std::string EncodeUtf8(const std::wstring& w) {
    std::string out;
    for (size_t i = 0; i < w.size(); ++i) {
        uint32_t cp = static_cast<uint32_t>(w[i]);
        if (sizeof(wchar_t) == 2 && cp >= 0xD800 && cp <= 0xDBFF && i + 1 < w.size()) {
            uint32_t lo = static_cast<uint32_t>(w[i + 1]);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        if (cp < 0x80) out.push_back(static_cast<char>(cp));
        else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

bool HasNul(const std::wstring& s) { return s.find(L'\0') != std::wstring::npos; }

std::string JsonStr(const RuleJson& j, const char* key, const std::string& def = "") {
    auto it = j.find(key);
    if (it != j.end() && it->is_string()) return it->get<std::string>();
    return def;
}

bool IsAsciiWord(wchar_t c) {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'_';
}

bool KeywordOccurrenceValid(const std::wstring& text, size_t pos, const PackRule& kw) {
    if (kw.wholeWord) {
        if (pos > 0 && IsAsciiWord(text[pos - 1])) return false;
        if (pos + kw.value.size() < text.size() && IsAsciiWord(text[pos + kw.value.size()])) return false;
    }
    return true;
}

template <typename F>
void FindKeywordSpans(const std::wstring& text, const std::wstring& needle, bool caseSensitive, bool wholeWord, F emit) {
    PackRule probe;
    probe.value = needle;
    probe.wholeWord = wholeWord;
    if (needle.empty() || text.empty() || needle.size() > text.size()) return;
    if (caseSensitive) {
        size_t pos = 0;
        while ((pos = text.find(needle, pos)) != std::wstring::npos) {
            if (KeywordOccurrenceValid(text, pos, probe)) emit(pos, pos + needle.size());
            ++pos;
        }
    } else {
        for (size_t pos = 0; pos + needle.size() <= text.size(); ++pos) {
            bool match = true;
            for (size_t k = 0; k < needle.size(); ++k) {
                if (std::towlower(text[pos + k]) != std::towlower(needle[k])) { match = false; break; }
            }
            if (match && KeywordOccurrenceValid(text, pos, probe)) emit(pos, pos + needle.size());
        }
    }
}

} // namespace

std::wstring RuleTrim(const std::wstring& s) {
    size_t b = s.find_first_not_of(L" \t\r\n");
    if (b == std::wstring::npos) return L"";
    size_t e = s.find_last_not_of(L" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::wstring RuleNormalizeBraces(const std::wstring& pattern) {
    std::wstring result = pattern;
    for (size_t i = 0; i + 1 < result.size(); ++i) {
        if (result[i] != L'{' || result[i + 1] != L',') continue;
        if (i > 0 && result[i - 1] == L'\\') continue;
        size_t j = i + 2;
        while (j < result.size() && std::iswdigit(result[j])) ++j;
        if (j < result.size() && result[j] == L'}') {
            result.insert(i + 1, L"0");
            ++i;
        }
    }
    return result;
}

std::wstring RuleUtf8ToWide(const std::string& s) { return DecodeUtf8(s); }
std::string RuleWideToUtf8(const std::wstring& w) { return EncodeUtf8(w); }

std::wstring RuleGenerateUuid() {
    unsigned char b[16];
    std::random_device rd;
    for (auto& byte : b) byte = static_cast<unsigned char>(rd());
    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    std::wostringstream oss;
    oss << std::hex << std::setfill(L'0');
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) oss << L'-';
        oss << std::setw(2) << static_cast<int>(b[i]);
    }
    return oss.str();
}

std::wstring RuleLowerAscii(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

bool RuleValidIdString(const std::wstring& id) {
    if (id.empty() || id.size() > 128) return false;
    auto alnum = [](wchar_t c) { return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9'); };
    if (!alnum(id[0])) return false;
    for (wchar_t c : id) {
        if (!alnum(c) && c != L'.' && c != L'_' && c != L'-') return false;
    }
    return true;
}

bool RuleValidSlug(const std::wstring& slug) {
    if (slug.size() < 3 || slug.size() > 64) return false;
    if (slug[0] < L'a' || slug[0] > L'z') return false;
    for (wchar_t c : slug) {
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-')) return false;
    }
    return true;
}

ParsedRegex ParseRegexPattern(const std::wstring& raw) {
    ParsedRegex out;
    std::wstring trimmed = RuleTrim(raw);
    if (trimmed.empty()) { out.error = "regex pattern must not be empty"; return out; }
    if (trimmed.compare(0, 4, L"(?i)") == 0) {
        out.icase = true;
        out.body = RuleTrim(trimmed.substr(4));
    } else {
        out.body = trimmed;
    }
    if (out.body.find(L"(?i") != std::wstring::npos) {
        out.error = "inline (?i) is only supported at the very start of the pattern"; return out;
    }
    out.body = RuleNormalizeBraces(out.body);
    if (out.body.empty()) { out.error = "regex pattern must not be empty"; return out; }
    out.ok = true;
    return out;
}

std::wstring CanonicalRuleKey(const PackRule& r) {
    if (r.type == L"keyword") {
        return std::wstring(L"K\x1f") + r.value + (r.caseSensitive ? L"\x1f1" : L"\x1f0") + (r.wholeWord ? L"\x1f1" : L"\x1f0");
    }
    ParsedRegex p = ParseRegexPattern(r.value);
    std::wstring body = p.ok ? p.body : RuleNormalizeBraces(RuleTrim(r.value));
    std::wstring prefix = (p.ok && p.icase) || (!p.ok && RuleTrim(r.value).compare(0, 4, L"(?i)") == 0) ? L"(?i)" : L"";
    return std::wstring(L"R\x1f") + prefix + body;
}

RuleJson PackRuleToJson(const PackRule& r, bool forExport) {
    RuleJson j = r.extra.is_object() ? r.extra : RuleJson::object();
    j["id"] = RuleWideToUtf8(r.id);
    j["type"] = RuleWideToUtf8(r.type);
    j["value"] = RuleWideToUtf8(r.value);
    bool hasI18n = j.contains("i18n") && j["i18n"].is_object();
    if (forExport && hasI18n) {
        j.erase("name");
        j.erase("description");
    } else {
        j["name"] = RuleWideToUtf8(r.name);
        if (!r.description.empty()) j["description"] = RuleWideToUtf8(r.description);
        else j.erase("description");
    }
    j["enabled"] = r.enabled;
    if (r.type == L"keyword") {
        j["case_sensitive"] = r.caseSensitive;
        j["whole_word"] = r.wholeWord;
        j.erase("group");
        j.erase("validator");
    } else {
        j.erase("case_sensitive");
        j.erase("whole_word");
        if (r.group > 0 || !forExport) j["group"] = r.group;
        else j.erase("group");
        if (!r.validator.empty()) j["validator"] = RuleWideToUtf8(r.validator);
        else j.erase("validator");
    }
    return j;
}

RuleJson PackRuleToRuleJsonWithExtra(const PackRule& r) { return PackRuleToJson(r, false); }

bool PackRuleFromJson(const RuleJson& j, PackRule& out, std::string& err, bool requireId) {
    if (!j.is_object()) { err = "rule must be an object"; return false; }
    if (j.contains("id") && !j["id"].is_string()) { err = "id must be a string"; return false; }
    std::wstring id = JsonStr(j, "id").empty() ? L"" : RuleUtf8ToWide(JsonStr(j, "id"));
    if (requireId && id.empty()) { err = "rule id is required"; return false; }
    if (!j.contains("type") || !j["type"].is_string()) { err = "type must be 'regex' or 'keyword'"; return false; }
    std::wstring type = RuleUtf8ToWide(j["type"].get<std::string>());
    if (type != L"regex" && type != L"keyword") { err = "type must be 'regex' or 'keyword'"; return false; }
    if (!j.contains("value") || !j["value"].is_string()) { err = "value must be a string"; return false; }

    if (type == L"regex" && (j.contains("case_sensitive") || j.contains("whole_word"))) {
        err = "regex rules do not use case_sensitive/whole_word; use (?i) prefix or pattern classes"; return false;
    }
    if (type == L"keyword" && (j.contains("group") || j.contains("validator"))) {
        err = "keyword rules do not support group/validator"; return false;
    }
    for (const char* bkey : {"enabled", "case_sensitive", "whole_word"}) {
        if (j.contains(bkey) && !j[bkey].is_boolean()) { err = std::string(bkey) + " must be boolean"; return false; }
    }
    if (j.contains("group") && (!j["group"].is_number_integer() || j["group"].get<long long>() < 0 || j["group"].get<long long>() > 1000)) {
        err = "group must be a non-negative integer"; return false;
    }
    for (const char* skey : {"name", "description", "validator"}) {
        if (j.contains(skey) && !j[skey].is_null() && !j[skey].is_string()) {
            err = std::string(skey) + " must be a string"; return false;
        }
    }

    PackRule r;
    r.id = id;
    r.type = type;
    r.value = RuleTrim(RuleUtf8ToWide(j["value"].get<std::string>()));
    bool hasI18n = j.contains("i18n");
    if (hasI18n) {
        if (j.contains("name") || j.contains("description")) {
            err = "provide either name/description or i18n on a rule, not both";
            return false;
        }
        std::string ierr;
        if (!ValidateI18nLabels(j["i18n"], true, r.name, r.description, ierr)) {
            err = "invalid rule i18n: " + ierr;
            return false;
        }
    } else {
        r.name = JsonStr(j, "name").empty() ? L"" : RuleUtf8ToWide(JsonStr(j, "name"));
        r.description = JsonStr(j, "description").empty() ? L"" : RuleUtf8ToWide(JsonStr(j, "description"));
    }
    r.enabled = j.value("enabled", true);
    if (type == L"keyword") {
        r.caseSensitive = j.value("case_sensitive", true);
        r.wholeWord = j.value("whole_word", false);
    } else {
        r.group = j.value("group", 0);
        if (j.contains("validator") && j["validator"].is_string()) r.validator = RuleUtf8ToWide(j["validator"].get<std::string>());
    }
    r.extra = j;
    static const std::set<std::string> known = {
        "id", "type", "value", "name", "description", "enabled",
        "case_sensitive", "whole_word", "group", "validator"
    };
    if (!hasI18n) r.extra.erase("i18n");
    for (auto it = r.extra.begin(); it != r.extra.end();) {
        if (known.count(it.key())) it = r.extra.erase(it);
        else ++it;
    }
    out = std::move(r);
    return true;
}

bool ValidatePackRuleFields(const PackRule& r, std::string& err, bool checkRegexCompile) {
    if (r.type != L"regex" && r.type != L"keyword") { err = "type must be 'regex' or 'keyword'"; return false; }
    if (r.value.empty()) { err = "value must not be empty"; return false; }
    if (HasNul(r.value) || HasNul(r.name) || HasNul(r.description)) { err = "strings must not contain NUL"; return false; }
    if (r.type == L"keyword" && r.value.size() > 1024) { err = "keyword exceeds 1024 character limit"; return false; }
    if (r.type == L"regex" && r.value.size() > 4096) { err = "regex exceeds 4096 character limit"; return false; }
    if (r.name.size() > 120) { err = "name exceeds 120 character limit"; return false; }
    if (r.description.size() > 500) { err = "description exceeds 500 character limit"; return false; }
    if (r.type == L"keyword") {
        if (r.group != 0 || !r.validator.empty()) { err = "keyword rules do not support group/validator"; return false; }
        return true;
    }
    if (!r.validator.empty() && !IsSupportedRuleValidator(r.validator)) {
        err = "unsupported validator name"; return false;
    }
    if (!checkRegexCompile) return true;
    ParsedRegex p = ParseRegexPattern(r.value);
    if (!p.ok) { err = p.error; return false; }
    auto flags = std::regex_constants::ECMAScript | std::regex_constants::optimize;
    if (p.icase) flags |= std::regex_constants::icase;
    std::wregex re;
    try { re = std::wregex(p.body, flags); }
    catch (const std::regex_error&) { err = "invalid regex syntax for Agent Redactor ECMAScript dialect"; return false; }
    if (r.group > static_cast<int>(re.mark_count())) { err = "group index exceeds pattern capture group count"; return false; }
    static const std::vector<std::wstring> probes = {L"", L"a", L" ", L"123"};
    for (const auto& probe : probes) {
        for (std::wsregex_iterator it(probe.begin(), probe.end(), re), end; it != end; ++it) {
            if (it->length(0) == 0) { err = "regex can produce empty matches (e.g. zero-width or a* patterns)"; return false; }
        }
    }
    return true;
}

bool ValidateLuhn(const std::wstring& s) {
    std::vector<int> digits;
    for (wchar_t c : s) {
        if (c == L' ' || c == L'-') continue;
        if (c < L'0' || c > L'9') return false;
        digits.push_back(c - L'0');
    }
    if (digits.size() < 13 || digits.size() > 19) return false;
    int sum = 0;
    bool doubleIt = false;
    for (int i = static_cast<int>(digits.size()) - 1; i >= 0; --i) {
        int d = digits[i];
        if (doubleIt) { d *= 2; if (d > 9) d -= 9; }
        sum += d;
        doubleIt = !doubleIt;
    }
    return sum % 10 == 0;
}

bool ValidateIban(const std::wstring& s) {
    std::string clean;
    for (wchar_t c : s) {
        if (c == L' ') continue;
        if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
        if (!((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9'))) return false;
        clean.push_back(static_cast<char>(c));
    }
    if (clean.size() < 15 || clean.size() > 34) return false;
    clean = clean.substr(4) + clean.substr(0, 4);
    int rem = 0;
    for (char c : clean) {
        if (c >= '0' && c <= '9') rem = (rem * 10 + (c - '0')) % 97;
        else rem = (rem * 100 + (c - 'A' + 10)) % 97;
    }
    return rem == 1;
}

bool IsSupportedRuleValidator(const std::wstring& name) {
    if (name.empty()) return false;
    for (const auto& v : SupportedRuleValidators()) if (v == name) return true;
    return false;
}

std::vector<std::wstring> SupportedRuleValidators() {
    return {L"luhn", L"iban", L"br-cpf", L"fr-nir", L"it-codice-fiscale",
            L"kr-rrn", L"cn-resident-id", L"de-svnr"};
}

namespace {

std::wstring CompactDigits(const std::wstring& s, bool allowDotDash) {
    std::wstring out;
    for (wchar_t c : s) {
        if (c == L' ') continue;
        if (allowDotDash && (c == L'.' || c == L'-')) continue;
        out.push_back(c);
    }
    return out;
}

bool AllDigits(const std::wstring& s) {
    if (s.empty()) return false;
    for (wchar_t c : s) if (c < L'0' || c > L'9') return false;
    return true;
}

bool ValidateBrCpf(const std::wstring& input) {
    std::wstring d = CompactDigits(input, true);
    if (d.size() != 11 || !AllDigits(d)) return false;
    bool allSame = true;
    for (wchar_t c : d) if (c != d[0]) { allSame = false; break; }
    if (allSame) return false;
    int s1 = 0;
    for (int i = 0; i < 9; ++i) s1 += (10 - i) * (d[i] - L'0');
    int d1 = (11 - (s1 % 11)) % 11 % 10;
    int s2 = 2 * d1;
    for (int i = 0; i < 9; ++i) s2 += (11 - i) * (d[i] - L'0');
    int d2 = (11 - (s2 % 11)) % 11 % 10;
    return (d[9] - L'0') == d1 && (d[10] - L'0') == d2;
}

bool ValidateFrNir(const std::wstring& input) {
    std::wstring s = CompactDigits(input, true);
    for (auto& c : s) if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
    if (s.size() != 15) return false;
    std::wstring dept = s.substr(5, 2);
    if (dept == L"2A") s = s.substr(0, 5) + L"19" + s.substr(7);
    else if (dept == L"2B") s = s.substr(0, 5) + L"18" + s.substr(7);
    std::wstring first5 = s.substr(0, 5), last8 = s.substr(7), tail2 = s.substr(13, 2);
    if (!AllDigits(first5) || !AllDigits(s.substr(5, 2)) || !AllDigits(last8)) return false;
    long long mod = 0;
    for (size_t i = 0; i < 13; ++i) mod = (mod * 10 + (s[i] - L'0')) % 97;
    int key = 97 - static_cast<int>(mod);
    wchar_t expected[3] = {static_cast<wchar_t>(L'0' + (key / 10) % 10), static_cast<wchar_t>(L'0' + key % 10), L'\0'};
    return tail2 == expected;
}

bool ValidateItCodiceFiscale(const std::wstring& input) {
    std::wstring s = input;
    for (auto& c : s) if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
    if (s.size() != 16) return false;
    static const int oddTable[26] = {1,0,5,7,9,13,15,17,19,21,2,4,18,20,11,3,6,8,12,14,16,10,22,25,24,23};
    auto oddVal = [&](wchar_t ch, bool& ok) -> int {
        if (ch >= L'0' && ch <= L'9') return oddTable[ch - L'0'];
        if (ch >= L'A' && ch <= L'Z') return oddTable[ch - L'A'];
        ok = false; return 0;
    };
    auto evenVal = [&](wchar_t ch, bool& ok) -> int {
        if (ch >= L'0' && ch <= L'9') return ch - L'0';
        if (ch >= L'A' && ch <= L'Z') return ch - L'A';
        ok = false; return 0;
    };
    bool ok = true;
    int sum = 0;
    for (int i = 0; i < 15; ++i) {
        sum += (i % 2 == 0) ? oddVal(s[i], ok) : evenVal(s[i], ok);
        if (!ok) return false;
    }
    return s[15] == (L'A' + (sum % 26));
}

bool ValidateKrRrn(const std::wstring& input) {
    std::wstring s = CompactDigits(input, true);
    if (s.size() != 13 || !AllDigits(s)) return false;
    static const int weights[12] = {2,3,4,5,6,7,8,9,2,3,4,5};
    int sum = 0;
    for (int i = 0; i < 12; ++i) sum += weights[i] * (s[i] - L'0');
    int expected = (11 - (sum % 11)) % 10;
    return (s[12] - L'0') == expected;
}

bool ValidateCnResidentId(const std::wstring& input) {
    std::wstring s = input;
    for (auto& c : s) if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
    if (s.size() != 18 || !AllDigits(s.substr(0, 17))) return false;
    static const int weights[17] = {7,9,10,5,8,4,2,1,6,3,7,9,10,5,8,4,2};
    static const wchar_t table[12] = L"10X98765432";
    int sum = 0;
    for (int i = 0; i < 17; ++i) sum += weights[i] * (s[i] - L'0');
    return s[17] == table[sum % 11];
}

bool ValidateDeSvnr(const std::wstring& input) {
    std::wstring s = CompactDigits(input, false);
    if (s.size() != 12 || !AllDigits(s.substr(0, 8))) return false;
    if (s[8] < L'A' || s[8] > L'Z') return false;
    if (!AllDigits(s.substr(9, 3))) return false;
    int lv = (s[8] - L'A') + 1;
    int eff[12] = {s[0]-L'0', s[1]-L'0', s[2]-L'0', s[3]-L'0', s[4]-L'0', s[5]-L'0', s[6]-L'0', s[7]-L'0',
                   lv / 10, lv % 10, s[9]-L'0', s[10]-L'0'};
    static const int weights[12] = {2,1,2,5,7,1,2,1,2,1,2,1};
    int sum = 0;
    for (int i = 0; i < 12; ++i) {
        int p = eff[i] * weights[i];
        sum += (p / 10) + (p % 10);
    }
    return sum % 10 == (s[11] - L'0');
}

} // namespace

bool ApplyRuleValidator(const std::wstring& validator, const std::wstring& s) {
    if (validator.empty()) return true;
    if (validator == L"luhn") return ValidateLuhn(s);
    if (validator == L"iban") return ValidateIban(s);
    if (validator == L"br-cpf") return ValidateBrCpf(s);
    if (validator == L"fr-nir") return ValidateFrNir(s);
    if (validator == L"it-codice-fiscale") return ValidateItCodiceFiscale(s);
    if (validator == L"kr-rrn") return ValidateKrRrn(s);
    if (validator == L"cn-resident-id") return ValidateCnResidentId(s);
    if (validator == L"de-svnr") return ValidateDeSvnr(s);
    return false;
}

RuleJson AllowEntryToJson(const AllowEntry& e) {
    RuleJson j = {
        {"id", RuleWideToUtf8(e.id)},
        {"type", RuleWideToUtf8(e.type)},
        {"value", RuleWideToUtf8(e.value)},
        {"enabled", e.enabled},
    };
    if (!e.name.empty()) j["name"] = RuleWideToUtf8(e.name);
    if (e.type == L"keyword") {
        j["case_sensitive"] = e.caseSensitive;
        j["whole_word"] = e.wholeWord;
    }
    return j;
}

bool AllowEntryFromJson(const RuleJson& j, AllowEntry& out, std::string& err, bool requireId) {
    if (!j.is_object()) { err = "allowlist entry must be an object"; return false; }
    for (const char* skey : {"id", "type", "value", "name"}) {
        if (j.contains(skey) && !j[skey].is_string()) { err = std::string(skey) + " must be a string"; return false; }
    }
    for (const char* bkey : {"enabled", "case_sensitive", "whole_word"}) {
        if (j.contains(bkey) && !j[bkey].is_boolean()) { err = std::string(bkey) + " must be boolean"; return false; }
    }
    std::wstring type = RuleUtf8ToWide(j.value("type", std::string()));
    if (type != L"keyword" && type != L"regex") { err = "type must be 'keyword' or 'regex'"; return false; }
    if (type == L"regex" && (j.contains("case_sensitive") || j.contains("whole_word") || j.contains("group"))) {
        err = "allow regex entries use (?i) prefix and whole match; case_sensitive/whole_word/group are keyword-only"; return false;
    }
    AllowEntry e;
    e.id = JsonStr(j, "id").empty() ? L"" : RuleUtf8ToWide(JsonStr(j, "id"));
    if (requireId && e.id.empty()) { err = "allowlist entry id is required"; return false; }
    e.type = type;
    e.value = RuleTrim(RuleUtf8ToWide(JsonStr(j, "value")));
    e.name = JsonStr(j, "name").empty() ? L"" : RuleUtf8ToWide(JsonStr(j, "name"));
    e.enabled = j.value("enabled", true);
    e.caseSensitive = type == L"keyword" ? j.value("case_sensitive", false) : true;
    e.wholeWord = type == L"keyword" ? j.value("whole_word", true) : false;
    out = std::move(e);
    return true;
}

bool ValidateAllowFields(const AllowEntry& e, std::string& err) {
    if (e.type != L"keyword" && e.type != L"regex") { err = "type must be 'keyword' or 'regex'"; return false; }
    if (e.value.empty()) { err = "value must not be empty"; return false; }
    if (e.value.size() > 4096 || HasNul(e.value) || HasNul(e.name)) { err = "value too long or contains NUL"; return false; }
    if (e.name.size() > 120) { err = "name exceeds 120 character limit"; return false; }
    if (e.type == L"regex") {
        PackRule r;
        r.type = L"regex";
        r.value = e.value;
        return ValidatePackRuleFields(r, err, true);
    }
    return true;
}

bool IsBroadAllowEntry(const AllowEntry& e) {
    if (e.type == L"keyword") return e.value.size() < 2;
    PackRule r;
    r.type = L"regex";
    r.value = e.value;
    std::string err;
    if (!ValidatePackRuleFields(r, err, true)) return false;
    ParsedRegex p = ParseRegexPattern(e.value);
    auto flags = std::regex_constants::ECMAScript | std::regex_constants::optimize;
    if (p.icase) flags |= std::regex_constants::icase;
    std::wregex re(p.body, flags);
    for (const auto& probe : {std::wstring(L"a"), std::wstring(L"1"), std::wstring(L" ")}) {
        std::wsmatch m;
        if (std::regex_search(probe, m, re)) return true;
    }
    return false;
}

bool ValidateAndParsePackage(const RuleJson& doc, RulePackage& out, RuleJson& errorsOut, std::string& topErr, int& topStatus) {
    errorsOut = RuleJson::array();
    topStatus = 400;
    if (!doc.is_object()) { topErr = "package document must be a JSON object"; return false; }
    if (!doc.contains("format") || !doc["format"].is_string() || doc["format"].get<std::string>() != RULESET_FORMAT) {
        topErr = "not an Agent Redactor ruleset (format must be 'agent-redactor-ruleset')"; return false;
    }
    int fv = 1;
    if (doc.contains("format_version")) {
        if (!doc["format_version"].is_number_integer()) { topErr = "format_version must be an integer"; return false; }
        fv = doc["format_version"].get<int>();
    }
    if (fv > RULESET_FORMAT_VERSION || fv < 1) {
        topErr = fv > RULESET_FORMAT_VERSION ? "package requires a newer Agent Redactor version" : "invalid format_version";
        return false;
    }
    std::string dialect = JsonStr(doc, "regex_dialect", "ecmascript");
    if (dialect != "ecmascript") {
        if (dialect == "re2" || dialect == "pcre" || dialect == "pcre2" || dialect == "go") {
            topErr = "Package uses regex dialect '" + dialect + "'; this version supports 'ecmascript' only";
        } else {
            topErr = "Unsupported regex_dialect '" + dialect + "'";
        }
        return false;
    }
    bool hasI18n = doc.contains("i18n");
    std::wstring name, nameDesc;
    if (hasI18n) {
        if (doc.contains("name") || doc.contains("description")) {
            topErr = "provide either name/description or i18n on a package, not both"; return false;
        }
        std::string ierr;
        if (!ValidateI18nLabels(doc["i18n"], false, name, nameDesc, ierr)) {
            topErr = "invalid package i18n: " + ierr; return false;
        }
    } else {
        if (!doc.contains("name") || !doc["name"].is_string() || RuleTrim(RuleUtf8ToWide(doc["name"].get<std::string>())).empty()) {
            topErr = "package name is required"; return false;
        }
        name = RuleTrim(RuleUtf8ToWide(doc["name"].get<std::string>()));
        if (name.size() > 100 || HasNul(name)) { topErr = "package name exceeds 100 character limit or contains NUL"; return false; }
    }
    for (const char* bkey : {"default_enabled", "default_installed"}) {
        if (doc.contains(bkey) && !doc[bkey].is_boolean()) { topErr = std::string(bkey) + " must be boolean"; return false; }
    }
    if (!hasI18n && doc.contains("description") && !doc["description"].is_string()) { topErr = "description must be a string"; return false; }
    if (doc.contains("version") && !doc["version"].is_string()) { topErr = "version must be a string"; return false; }
    if (!doc.contains("rules") || !doc["rules"].is_array()) { topErr = "rules must be an array"; return false; }
    if (doc["rules"].size() > 10000) { topErr = "package exceeds 10000 rule limit"; return false; }

    RulePackage p;
    p.extra = doc;
    static const std::set<std::string> knownTop = {
        "format", "format_version", "id", "version", "name", "description", "regex_dialect", "default_enabled",
        "default_installed", "rules"
    };
    for (auto it = p.extra.begin(); it != p.extra.end();) {
        if (knownTop.count(it.key())) it = p.extra.erase(it); else ++it;
    }
    if (doc.contains("id") && !doc["id"].is_string()) { topErr = "package id must be a string"; return false; }
    std::string rawId = JsonStr(doc, "id");
    p.id = rawId.empty() ? RuleGenerateUuid() : RuleUtf8ToWide(rawId);
    if (!RuleValidIdString(p.id)) { topErr = "invalid package id"; return false; }
    p.name = name;
    p.description = hasI18n ? nameDesc : (JsonStr(doc, "description").empty() ? L"" : RuleUtf8ToWide(JsonStr(doc, "description")));
    if (p.description.size() > 2000 || HasNul(p.description)) { topErr = "package description exceeds limit or contains NUL"; return false; }
    std::string ver = doc.contains("version") ? JsonStr(doc, "version") : std::string("1.0.0");
    if (ver.empty() || ver.size() > 32 || HasNul(RuleUtf8ToWide(ver))) { topErr = "invalid package version"; return false; }
    p.version = RuleUtf8ToWide(ver);
    p.defaultEnabled = doc.value("default_enabled", true);
    p.defaultInstalled = doc.value("default_installed", true);

    std::set<std::wstring> seenIds;
    std::map<std::wstring, size_t> seenCanonical;
    int totalErrors = 0;
    RuleJson errs = RuleJson::array();
    const auto& arr = doc["rules"];
    for (size_t i = 0; i < arr.size(); ++i) {
        std::string err;
        PackRule r;
        if (!PackRuleFromJson(arr[i], r, err, false)) {
            ++totalErrors;
            if (errs.size() < 100) errs.push_back({{"index", i}, {"reason", err}});
            continue;
        }
        if (r.id.empty()) r.id = RuleGenerateUuid();
        if (!RuleValidIdString(r.id)) err = "invalid rule id";
        else if (!seenIds.insert(r.id).second) err = "duplicate rule id '" + RuleWideToUtf8(r.id) + "' in package";
        else {
            std::wstring ck = CanonicalRuleKey(r);
            auto it = seenCanonical.find(ck);
            if (it != seenCanonical.end()) {
                err = "duplicate rule (same pattern/keyword and flags as rule #" + std::to_string(it->second + 1) + ")";
            } else {
                seenCanonical[ck] = i;
                if (!ValidatePackRuleFields(r, err)) {}
            }
        }
        if (!err.empty()) {
            ++totalErrors;
            if (errs.size() < 100) errs.push_back({{"index", i}, {"id", RuleWideToUtf8(r.id)}, {"reason", err}});
            continue;
        }
        p.rules.push_back(std::move(r));
    }
    if (totalErrors > 0) {
        errorsOut = {{"totalErrors", totalErrors}, {"errors", errs}};
        topErr = "invalid_package";
        return false;
    }
    out = std::move(p);
    return true;
}

RuleJson PackageToFileJson(const RulePackage& p) {
    RuleJson j = p.extra.is_object() ? p.extra : RuleJson::object();
    j["format"] = RULESET_FORMAT;
    j["format_version"] = RULESET_FORMAT_VERSION;
    j["id"] = RuleWideToUtf8(p.id);
    j["version"] = RuleWideToUtf8(p.version.empty() ? L"1.0.0" : p.version);
    bool hasI18n = j.contains("i18n") && j["i18n"].is_object();
    if (hasI18n) {
        j.erase("name");
        j.erase("description");
    } else {
        j["name"] = RuleWideToUtf8(p.name);
        if (!p.description.empty()) j["description"] = RuleWideToUtf8(p.description);
        else j.erase("description");
    }
    j["regex_dialect"] = "ecmascript";
    j["default_enabled"] = p.defaultEnabled;
    j.erase("default_installed");
    j["rules"] = RuleJson::array();
    for (const auto& r : p.rules) j["rules"].push_back(PackRuleToJson(r, true));
    return j;
}

const std::vector<RulePackage>& GetBuiltinPackages() {
    static const std::vector<RulePackage> builtins = [] {
        std::vector<RulePackage> list;
        for (size_t i = 0; i < kBuiltinRulePackagesCount; ++i) {
            try {
                RuleJson doc = RuleJson::parse(kBuiltinRulePackages[i]);
                RulePackage p;
                RuleJson errors;
                std::string topErr;
                int topStatus = 0;
                if (ValidateAndParsePackage(doc, p, errors, topErr, topStatus)) {
                    p.builtin = true;
                    list.push_back(std::move(p));
                }
            } catch (...) {}
        }
        return list;
    }();
    return builtins;
}

std::vector<RulePackage> BuildLibraryPackages(const RuleJson& settings) {
    std::set<std::wstring> installedOfficial;
    bool explicitInstalledList = settings.contains("installed_official_package_ids") &&
        settings["installed_official_package_ids"].is_array();
    if (explicitInstalledList) {
        for (const auto& v : settings["installed_official_package_ids"]) {
            if (v.is_string()) installedOfficial.insert(RuleUtf8ToWide(v.get<std::string>()));
        }
    }
    std::vector<RulePackage> out;
    for (const auto& b : GetBuiltinPackages()) {
        if (explicitInstalledList) {
            if (!installedOfficial.count(b.id)) continue;
        } else if (!b.defaultInstalled) {
            continue;
        }
        RulePackage eff = b;
        eff.builtin = true;
        out.push_back(std::move(eff));
    }
    std::vector<RulePackage> customs;
    if (settings.contains("custom_packages") && settings["custom_packages"].is_array()) {
        for (const auto& cj : settings["custom_packages"]) {
            if (!cj.is_object()) continue;
            RulePackage cp;
            cp.builtin = false;
            cp.id = JsonStr(cj, "id").empty() ? RuleGenerateUuid() : RuleUtf8ToWide(JsonStr(cj, "id"));
            cp.name = JsonStr(cj, "name").empty() ? L"Package" : RuleUtf8ToWide(JsonStr(cj, "name"));
            cp.description = JsonStr(cj, "description").empty() ? L"" : RuleUtf8ToWide(JsonStr(cj, "description"));
            cp.version = JsonStr(cj, "version").empty() ? L"1.0.0" : RuleUtf8ToWide(JsonStr(cj, "version"));
            cp.defaultEnabled = cj.value("default_enabled", true);
            cp.extra = cj;
            static const std::set<std::string> known = {"id", "name", "description", "version", "default_enabled", "rules"};
            for (auto it = cp.extra.begin(); it != cp.extra.end();) {
                if (known.count(it.key())) it = cp.extra.erase(it); else ++it;
            }
            if (cj.contains("rules") && cj["rules"].is_array()) {
                for (const auto& rj : cj["rules"]) {
                    PackRule r;
                    std::string err;
                    if (PackRuleFromJson(rj, r, err, false)) {
                        if (r.id.empty()) r.id = RuleGenerateUuid();
                        cp.rules.push_back(std::move(r));
                    }
                }
            }
            customs.push_back(std::move(cp));
        }
    }
    for (const auto& cp : customs) out.push_back(cp);
    return out;
}

std::vector<RulePackage> OrderLibraryPackages(std::vector<RulePackage> packages, const RuleJson& packageOrder) {
    std::vector<RulePackage> ordered;
    std::set<std::wstring> used;
    if (packageOrder.is_array()) {
        for (const auto& idj : packageOrder) {
            if (!idj.is_string()) continue;
            std::wstring id = RuleUtf8ToWide(idj.get<std::string>());
            for (auto& p : packages) {
                if (p.id == id && !used.count(p.id)) {
                    ordered.push_back(p);
                    used.insert(id);
                    break;
                }
            }
        }
    }
    for (const auto& p : packages) {
        if (!used.count(p.id)) ordered.push_back(p);
    }
    return ordered;
}

std::shared_ptr<const CompiledRuleSet> CompiledRuleSet::Build(const std::vector<PackRule>& rules) {
    auto cs = std::make_shared<CompiledRuleSet>();
    std::set<std::wstring> seen;
    for (const auto& r : rules) {
        if (!r.enabled) continue;
        std::wstring ck = CanonicalRuleKey(r);
        if (!seen.insert(ck).second) continue;
        if (r.type == L"keyword") {
            PackRule kw = r;
            kw.value = RuleTrim(kw.value);
            if (!kw.value.empty()) cs->keywords_.push_back(kw);
            continue;
        }
        ParsedRegex p = ParseRegexPattern(r.value);
        if (!p.ok) continue;
        auto flags = std::regex_constants::ECMAScript | std::regex_constants::optimize;
        if (p.icase) flags |= std::regex_constants::icase;
        try {
            CompiledRegex cr;
            cr.rule = r;
            cr.body = p.body;
            cr.re = std::wregex(p.body, flags);
            if (cr.rule.group > static_cast<int>(cr.re.mark_count())) continue;
            cs->regexes_.push_back(std::move(cr));
            cs->sourceRules_.push_back(r);
        } catch (const std::regex_error&) {
            // Invalid stored rules are skipped defensively; UI/API validation rejects them on write.
        }
    }
    return cs;
}

SpanSelection FindRedactionSpans(const std::wstring& text, const CompiledRuleSet& rules,
    const std::vector<AllowEntry>& allowlist, bool allowlistEnabled,
    const std::vector<CandidateSpan>& aiCandidates,
    const std::vector<CandidateSpan>& forwardCandidates) {

    struct Interval { size_t s, e; std::wstring entryId, entryName, text; };
    std::vector<Interval> rawAllow;
    if (allowlistEnabled) {
        for (const auto& a : allowlist) {
            if (!a.enabled) continue;
            auto push = [&](size_t s, size_t e) { rawAllow.push_back({s, e, a.id, a.name, text.substr(s, e - s)}); };
            if (a.type == L"keyword") {
                FindKeywordSpans(text, a.value, a.caseSensitive, a.wholeWord, [&](size_t s, size_t e) { push(s, e); });
            } else {
                ParsedRegex pr = ParseRegexPattern(a.value);
                if (!pr.ok) continue;
                auto flags = std::regex_constants::ECMAScript | std::regex_constants::optimize;
                if (pr.icase) flags |= std::regex_constants::icase;
                try {
                    std::wregex re(pr.body, flags);
                    for (std::wsregex_iterator it(text.begin(), text.end(), re), end; it != end; ++it) {
                        if (it->length(0) == 0) continue;
                        push(static_cast<size_t>(it->position(0)), static_cast<size_t>(it->position(0) + it->length(0)));
                    }
                } catch (const std::regex_error&) {}
            }
        }
    }

    std::sort(rawAllow.begin(), rawAllow.end(), [](const Interval& a, const Interval& b) {
        return a.s != b.s ? a.s < b.s : a.e < b.e;
    });
    std::vector<Interval> mergedAllow;
    for (const auto& iv : rawAllow) {
        if (iv.e <= iv.s) continue;
        if (!mergedAllow.empty() && iv.s < mergedAllow.back().e) {
            if (iv.e > mergedAllow.back().e) {
                mergedAllow.back().e = iv.e;
                mergedAllow.back().text = text.substr(mergedAllow.back().s, mergedAllow.back().e - mergedAllow.back().s);
            }
        } else {
            mergedAllow.push_back(iv);
        }
    }

    struct Cand { size_t s, e; int tier, kind; std::wstring ruleId, pkgId, name, detail, presetLabel; size_t order; };
    std::vector<Cand> cands;
    std::vector<std::pair<size_t, size_t>> vetoedSpans;
    size_t orderCounter = 0;
    auto overlapsVeto = [&](size_t s, size_t e) {
        for (const auto& iv : mergedAllow) {
            if (iv.s >= e) break;
            if (s < iv.e && iv.s < e) return true;
        }
        return false;
    };

    auto addCand = [&](size_t s, size_t e, int tier, int kind, const std::wstring& rid, const std::wstring& pid, const std::wstring& name, const std::wstring& detail, const std::wstring& presetLabel = L"") {
        if (e <= s) return;
        if (overlapsVeto(s, e)) { vetoedSpans.push_back({s, e}); return; }
        cands.push_back({s, e, tier, kind, rid, pid, name, detail, presetLabel, orderCounter++});
    };

    for (const auto& a : aiCandidates) addCand(a.start, a.end, 0, 0, a.ruleId, a.packageId, a.ruleName, a.detail);
    for (const auto& cr : rules.regexes_) {
        try {
            for (std::wsregex_iterator it(text.begin(), text.end(), cr.re), end; it != end; ++it) {
                size_t g = static_cast<size_t>(cr.rule.group);
                if (g >= it->size() || !(*it)[g].matched) continue;
                size_t len = (*it)[g].length();
                if (len == 0) continue;
                size_t start = static_cast<size_t>((*it)[g].first - text.cbegin());
                std::wstring matched = (*it)[g].str();
                if (!ApplyRuleValidator(cr.rule.validator, matched)) continue;
                addCand(start, start + len, 0, 1, cr.rule.id, cr.rule.packageId, cr.rule.name, L"");
            }
        } catch (const std::regex_error&) {}
    }
    for (const auto& kw : rules.keywords_) {
        FindKeywordSpans(text, kw.value, kw.caseSensitive, kw.wholeWord, [&](size_t s, size_t e) {
            addCand(s, e, 0, 2, kw.id, kw.packageId, kw.name, kw.value);
        });
    }
    for (const auto& f : forwardCandidates) {
        addCand(f.start, f.end, 1, f.kind, f.ruleId, f.packageId, f.ruleName, f.detail, f.presetLabel);
    }

    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
        size_t la = a.e - a.s, lb = b.e - b.s;
        if (la != lb) return la > lb;
        if (a.tier != b.tier) return a.tier < b.tier;
        if (a.kind != b.kind) return a.kind < b.kind;
        if (a.s != b.s) return a.s < b.s;
        return a.order < b.order;
    });

    std::vector<Cand> accepted;
    for (const auto& c : cands) {
        bool overlap = false;
        for (const auto& a : accepted) {
            if (c.s < a.e && a.s < c.e) { overlap = true; break; }
        }
        if (!overlap) accepted.push_back(c);
    }
    std::sort(accepted.begin(), accepted.end(), [](const Cand& a, const Cand& b) {
        if (a.s != b.s) return a.s < b.s;
        return (a.e - a.s) > (b.e - b.s);
    });

    SpanSelection out;
    for (const auto& a : accepted) {
        CandidateSpan s;
        s.start = a.s; s.end = a.e; s.kind = a.kind;
        s.ruleId = a.ruleId; s.packageId = a.pkgId; s.ruleName = a.name; s.detail = a.detail;
        s.presetLabel = a.presetLabel;
        out.selected.push_back(std::move(s));
    }
    for (const auto& iv : mergedAllow) {
        AllowMatchSpan am;
        am.start = iv.s; am.end = iv.e; am.text = iv.text;
        am.entryId = iv.entryId; am.entryName = iv.entryName;
        for (const auto& vs : vetoedSpans) {
            if (vs.first < iv.e && iv.s < vs.second) ++am.suppressedCount;
        }
        out.allowMatches.push_back(std::move(am));
    }
    return out;
}

bool RunRuleSelfTest() {
    // Case parsing & defaults
    PackRule kw;
    kw.type = L"keyword";
    kw.value = L"SecretCodename";
    kw.caseSensitive = false;
    kw.wholeWord = true;
    auto cs1 = CompiledRuleSet::Build({kw});
    {
        auto r = FindRedactionSpans(L"see SECRETCODENAME here, not SecretCodenameExtra", *cs1, {}, false);
        if (r.selected.size() != 1 || r.selected[0].start != 4) return false;
    }
    PackRule rx;
    rx.type = L"regex";
    rx.value = L"sk-[a-z]{6}";
    rx.enabled = true;
    {
        auto cs = CompiledRuleSet::Build({rx});
        auto r = FindRedactionSpans(L"sk-abcdef SK-abcdef sk-ABCDEF", *cs, {}, false);
        if (r.selected.size() != 1 || r.selected[0].start != 0) return false;
    }
    rx.value = L"(?i)sk-[a-z]{6}";
    {
        auto cs = CompiledRuleSet::Build({rx});
        auto r = FindRedactionSpans(L"SK-ABCDEF", *cs, {}, false);
        if (r.selected.size() != 1) return false;
    }
    // Group 1 replacement span selection
    PackRule g;
    g.type = L"regex";
    g.value = L"api_key=([A-Za-z0-9]{6})";
    g.group = 1;
    {
        auto cs = CompiledRuleSet::Build({g});
        std::wstring text = L"api_key=Ab12Cd rest";
        auto sel = FindRedactionSpans(text, *cs, {}, false);
        if (sel.selected.size() != 1 || sel.selected[0].start != 8 || sel.selected[0].end != 14) return false;
        std::wstring result = text.substr(0, sel.selected[0].start) + L"<<LABEL>>" + text.substr(sel.selected[0].end);
        if (result != L"api_key=<<LABEL>> rest") return false;
    }
    // Allowlist vetoes overlapping candidate and never mutates placeholders
    {
        AllowEntry a;
        a.id = L"a1";
        a.type = L"keyword";
        a.value = L"mycompany.com";
        a.caseSensitive = false;
        a.wholeWord = false;
        PackRule em;
        em.type = L"regex";
        em.value = L"[A-Za-z0-9]+@[A-Za-z0-9.]+";
        auto cs = CompiledRuleSet::Build({em});
        auto sel = FindRedactionSpans(L"bob@mycompany.com and x@other.org", *cs, {a}, true);
        if (sel.selected.size() != 1) return false;
        PackRule evil;
        evil.type = L"keyword";
        evil.value = L"PII";
        evil.caseSensitive = true;
        auto cs2 = CompiledRuleSet::Build({evil});
        auto sel2 = FindRedactionSpans(L"PII PII", *cs2, {}, false);
        if (sel2.selected.size() != 2 || sel2.selected[0].start != 0 || sel2.selected[1].start != 4) return false;
    }
    auto checkValidator = [](const wchar_t* validator, const wchar_t* input, bool expected) {
        return ApplyRuleValidator(validator, input) == expected;
    };
    if (!checkValidator(L"luhn", L"4111111111111111", true)) return false;
    if (!checkValidator(L"luhn", L"4111111111111112", false)) return false;
    if (!checkValidator(L"iban", L"GB82 WEST 1234 5698 7654 32", true)) return false;
    if (!checkValidator(L"iban", L"GB82 WEST 1234 5698 7654 33", false)) return false;
    if (!checkValidator(L"br-cpf", L"390.533.447-05", true)) return false;
    if (!checkValidator(L"br-cpf", L"231.002.999-00", false)) return false;
    if (!checkValidator(L"br-cpf", L"111.111.111-11", false)) return false;
    if (!checkValidator(L"br-cpf", L"000.000.000-00", false)) return false;
    if (!checkValidator(L"fr-nir", L"2 95 10 99 126 111 93", true)) return false;
    if (!checkValidator(L"fr-nir", L"2 53 07 2A 073 004 43", true)) return false;
    if (!checkValidator(L"fr-nir", L"2 53 07 2B 073 004 70", true)) return false;
    if (!checkValidator(L"fr-nir", L"253072C07300443", false)) return false;
    if (!checkValidator(L"fr-nir", L"295109912611199", false)) return false;
    if (!checkValidator(L"it-codice-fiscale", L"RCCMNL83S18D969H", true)) return false;
    if (!checkValidator(L"it-codice-fiscale", L"CNTCHR83T41D969D", true)) return false;
    if (!checkValidator(L"it-codice-fiscale", L"RCCMNL83S18D969A", false)) return false;
    if (!checkValidator(L"kr-rrn", L"971013-9019902", true)) return false;
    if (!checkValidator(L"kr-rrn", L"971013-9019903", false)) return false;
    if (!checkValidator(L"cn-resident-id", L"11010519491231002X", true)) return false;
    if (!checkValidator(L"cn-resident-id", L"11010519491231002x", true)) return false;
    if (!checkValidator(L"cn-resident-id", L"360426199101010071", true)) return false;
    if (!checkValidator(L"cn-resident-id", L"110105194912310029", false)) return false;
    if (!checkValidator(L"de-svnr", L"15 070649 C 103", true)) return false;
    if (!checkValidator(L"de-svnr", L"15070649C103", true)) return false;
    if (!checkValidator(L"de-svnr", L"50 150256 W493", true)) return false;
    if (!checkValidator(L"de-svnr", L"15 070649 C 102", false)) return false;

    PackRule badValidator;
    badValidator.type = L"regex";
    badValidator.value = L"abc[0-9]+";
    badValidator.validator = L"made-up-validator";
    std::string err;
    if (ValidatePackRuleFields(badValidator, err)) return false;
    badValidator.validator = L"br-cpf";
    if (!ValidatePackRuleFields(badValidator, err)) return false;

    PackRule badEmpty;
    badEmpty.type = L"regex";
    badEmpty.value = L"a*";
    if (ValidatePackRuleFields(badEmpty, err)) return false;
    PackRule badMidI;
    badMidI.type = L"regex";
    badMidI.value = L"foo(?i)bar";
    if (ValidatePackRuleFields(badMidI, err)) return false;

    RuleJson doc = {
        {"format", RULESET_FORMAT},
        {"format_version", 1},
        {"i18n", {{"en", {{"name", "Test Pack"}, {"description", "Desc"}, {"default", true}}}}},
        {"rules", RuleJson::array({
            {{"id", "rule-one"}, {"type", "keyword"}, {"value", "Alpha"},
             {"i18n", {{"en", {{"name", "Rule One"}, {"default", true}}}}}},
            {{"id", "rule-two"}, {"type", "keyword"}, {"value", "Beta"}}
        })}
    };
    RulePackage pkg;
    RuleJson errors;
    std::string topErr;
    int topStatus = 0;
    if (!ValidateAndParsePackage(doc, pkg, errors, topErr, topStatus)) return false;
    if (pkg.name != L"Test Pack" || pkg.description != L"Desc") return false;
    if (pkg.rules.size() != 2 || pkg.rules[0].name != L"Rule One" || pkg.rules[1].name != L"") return false;
    if (!PackageToFileJson(pkg).contains("i18n") || PackageToFileJson(pkg).contains("name")) return false;

    RuleJson badBoth = doc;
    badBoth["name"] = "Duplicate root";
    if (ValidateAndParsePackage(badBoth, pkg, errors, topErr, topStatus)) return false;
    RuleJson badTwoDefaults = doc;
    badTwoDefaults["i18n"]["de"] = {{"name", "Zwei"}, {"default", true}};
    if (ValidateAndParsePackage(badTwoDefaults, pkg, errors, topErr, topStatus)) return false;
    RuleJson badNoDefault = doc;
    badNoDefault["i18n"]["en"].erase("default");
    if (ValidateAndParsePackage(badNoDefault, pkg, errors, topErr, topStatus)) return false;
    RuleJson badRuleI18nKey = doc;
    badRuleI18nKey["rules"][0]["i18n"]["en"]["value"] = "evil";
    if (ValidateAndParsePackage(badRuleI18nKey, pkg, errors, topErr, topStatus)) return false;

    if (GetBuiltinPackages().size() != 4) return false;
    size_t builtinRuleTotal = 0;
    for (const auto& b : GetBuiltinPackages()) builtinRuleTotal += b.rules.size();
    if (builtinRuleTotal != 37) return false;
    return true;
}

} // namespace AgentRedactor
