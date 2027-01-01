#include "pch.h"
#include "RulesPage.h"
#include "RulesPage.xaml.g.hpp"
#include "AppState.h"
#include "localization.h"
#include "utils.h"
#include "rule_core.h"
#include <shobjidl.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Pickers.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <sstream>
#include <cwctype>
#include <winrt/Windows.UI.Text.h>

#pragma comment(lib, "ole32.lib")

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;
using namespace Microsoft::UI::Xaml::Automation;
using namespace Microsoft::UI::Xaml::Input;

namespace {

std::wstring LS(const wchar_t* key) {
    return ::AgentRedactor::LocString(key);
}

std::wstring LF(const wchar_t* key, std::initializer_list<std::wstring_view> args) {
    return ::AgentRedactor::LocFormat(key, args);
}

std::wstring JStr(const nlohmann::json& j, const char* k) {
    auto it = j.find(k);
    if (it != j.end() && it->is_string()) return ::AgentRedactor::Utils::Utf8ToWide(it->get<std::string>());
    return L"";
}

nlohmann::json MakeBody(std::initializer_list<std::pair<const std::string, nlohmann::json>> kv) {
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [k, v] : kv) j[k] = v;
    return j;
}

void SetAutoId(DependencyObject const& d, const std::wstring& id) {
    AutomationProperties::SetAutomationId(d, hstring(id));
}

SolidColorBrush BrushFrom(unsigned char r, unsigned char g, unsigned char b, unsigned char a = 255) {
    return SolidColorBrush(Windows::UI::ColorHelper::FromArgb(a, r, g, b));
}

void ThemeTb(TextBox const& tb, bool dark) {
    auto bg = BrushFrom(dark ? 24 : 255, dark ? 24 : 255, dark ? 24 : 255);
    auto fg = BrushFrom(dark ? 245 : 26, dark ? 245 : 26, dark ? 245 : 26);
    auto border = BrushFrom(dark ? 95 : 190, dark ? 95 : 190, dark ? 95 : 190);
    auto accentBorder = BrushFrom(dark ? 80 : 0, dark ? 150 : 120, dark ? 220 : 215);
    tb.Background(bg);
    tb.Foreground(fg);
    tb.BorderBrush(border);
    auto res = tb.Resources();
    res.Insert(box_value(L"TextControlBackground"), bg);
    res.Insert(box_value(L"TextControlBackgroundPointerOver"), bg);
    res.Insert(box_value(L"TextControlBackgroundFocused"), bg);
    res.Insert(box_value(L"TextControlForeground"), fg);
    res.Insert(box_value(L"TextControlForegroundPointerOver"), fg);
    res.Insert(box_value(L"TextControlForegroundFocused"), fg);
    res.Insert(box_value(L"TextControlBorderBrush"), border);
    res.Insert(box_value(L"TextControlBorderBrushPointerOver"), border);
    res.Insert(box_value(L"TextControlBorderBrushFocused"), accentBorder);
}

std::wstring SanitizeFileStem(std::wstring s) {
    std::wstring out;
    bool lastDash = false;
    for (wchar_t c : s) {
        if (std::iswalnum(c) && c < 128) { out.push_back(static_cast<wchar_t>(std::towlower(c))); lastDash = false; }
        else if (!lastDash && !out.empty()) { out.push_back(L'-'); lastDash = true; }
    }
    while (!out.empty() && out.back() == L'-') out.pop_back();
    if (out.empty()) out = L"ruleset";
    return out;
}

void SetAccentButton(Button const& btn, bool accent, bool dark) {
    auto bg = accent
        ? BrushFrom(dark ? 60 : 210, dark ? 95 : 228, dark ? 150 : 255)
        : BrushFrom(dark ? 48 : 255, dark ? 48 : 255, dark ? 48 : 255);
    auto fg = BrushFrom(accent ? (dark ? 255 : 20) : (dark ? 240 : 26),
                        accent ? (dark ? 255 : 20) : (dark ? 240 : 26),
                        accent ? (dark ? 255 : 20) : (dark ? 240 : 26));
    btn.Background(bg);
    btn.Foreground(fg);
    btn.BorderBrush(BrushFrom(accent ? (dark ? 95 : 70) : (dark ? 85 : 200), accent ? (dark ? 140 : 120) : (dark ? 85 : 200), accent ? (dark ? 210 : 215) : (dark ? 85 : 200)));
    btn.BorderThickness(ThicknessHelper::FromUniformLength(1));
    btn.HorizontalContentAlignment(HorizontalAlignment::Center);
}

std::wstring I18nField(const nlohmann::json& obj, const char* field) {
    auto it = obj.find("i18n");
    if (it == obj.end() || !it->is_object()) return L"";
    const auto& map = *it;
    std::string tag = ::AgentRedactor::Utils::WideToUtf8(::AgentRedactor::GetCurrentLanguage());
    auto readField = [&](const std::string& k) -> std::wstring {
        auto e = map.find(k);
        if (e == map.end() || !e->is_object()) return L"";
        auto f = e->find(field);
        if (f == e->end() || !f->is_string() || f->get<std::string>().empty()) return L"";
        return ::AgentRedactor::Utils::Utf8ToWide(f->get<std::string>());
    };
    std::wstring out = readField(tag);
    if (!out.empty()) return out;
    size_t dash = tag.find('-');
    if (dash != std::string::npos) {
        out = readField(tag.substr(0, dash));
        if (!out.empty()) return out;
    }
    for (auto m = map.begin(); m != map.end(); ++m) {
        if (m.value().is_object() && m.value().value("default", false)) {
            out = readField(m.key());
            if (!out.empty()) return out;
        }
    }
    return L"";
}

std::wstring FormatImportErrors(const nlohmann::json& out) {
    std::wstring msg = JStr(out, "message");
    if (msg.empty()) msg = LS(L"Rules_ImportFailedTitle");
    if (out.contains("errors") && out["errors"].is_array()) {
        std::wstring lines;
        int shown = 0;
        for (const auto& e : out["errors"]) {
            if (++shown > 30) break;
            lines += L"\n- #" + std::to_wstring(e.value("index", 0) + 1) + L": " + JStr(e, "reason");
        }
        msg += lines;
    }
    return msg;
}

} // namespace

namespace winrt::AgentRedactor::implementation
{
    RulesPage::RulesPage()
    {
        InitializeComponent();
        ::AgentRedactor::ApplyCurrentFlowDirection(*this);

        PackagesSubTabBtn().Click({ this, &RulesPage::PackagesTab_Click });
        AllowlistSubTabBtn().Click({ this, &RulesPage::AllowlistTab_Click });
        NewPackageBtn().Click({ this, &RulesPage::NewPackage_Click });
        AddBuiltinPackagesBtn().Click({ this, &RulesPage::AddBuiltinPackages_Click });
        ImportPackageBtn().Click({ this, &RulesPage::ImportPackage_Click });
        ExportPackageBtn().Click({ this, &RulesPage::ExportPackage_Click });

        PackagesPanel().Visibility(Visibility::Visible);
        AllowlistPanel().Visibility(Visibility::Collapsed);

        PkgSearchBox().TextChanged([this](IInspectable const&, TextChangedEventArgs const&) {
            if (!loadingUi_) RenderPackageList();
        });
        DisabledGroupHeaderBtn().Click([this](IInspectable const&, RoutedEventArgs const&) {
            disabledExpanded_ = !disabledExpanded_;
            nlohmann::json body = MakeBody({{"disabled_packages_expanded", disabledExpanded_}});
            nlohmann::json out;
            ApiSend(L"PUT", L"/settings/ui", body, out);
            RenderPackageList();
        });

        DetailRenameBtn().Click([this](IInspectable const&, RoutedEventArgs const&) {
            for (const auto& m : packagesJson_) {
                if (JStr(m, "id") == selectedPackageId_) {
                    ShowPackageDialogAsync(true, selectedPackageId_, PackageDisplayName(m), JStr(m, "description"));
                    return;
                }
            }
        });
        DetailDuplicateBtn().Click([this](IInspectable const&, RoutedEventArgs const&) {
            DuplicatePackageAsync(selectedPackageId_);
        });
        DetailDeletePkgBtn().Click([this](IInspectable const&, RoutedEventArgs const&) {
            for (const auto& m : packagesJson_) {
                if (JStr(m, "id") == selectedPackageId_) {
                    ConfirmDeletePackageAsync(selectedPackageId_, PackageDisplayName(m));
                    return;
                }
            }
        });
        DetailPkgDescBox().LostFocus([this](IInspectable const&, RoutedEventArgs const&) {
            if (loadingUi_ || detailDescReadonly_) return;
            std::wstring txt = DetailPkgDescBox().Text().c_str();
            if (txt == detailDescOrig_) return;
            nlohmann::json out;
            int status = 0;
            if (!ApiSend(L"PUT", L"/packages/" + selectedPackageId_, MakeBody({{"description", ::AgentRedactor::Utils::WideToUtf8(txt)}}), out, status)) {
                ShowRuleErrorDialogAsync(LS(L"Dialog_Error_Title"), JStr(out, "message"));
                loadingUi_ = true;
                DetailPkgDescBox().Text(detailDescOrig_);
                loadingUi_ = false;
            } else {
                detailDescOrig_ = txt;
                ShowStatus(LS(L"Common_Saved"));
            }
        });

        NewTypeKeywordRadio().Checked([this](IInspectable const&, RoutedEventArgs const&) {
            if (loadingUi_) return;
            newIsRegex_ = false;
            UpdateAddFormForType();
        });
        NewTypeRegexRadio().Checked([this](IInspectable const&, RoutedEventArgs const&) {
            if (loadingUi_) return;
            newIsRegex_ = true;
            UpdateAddFormForType();
        });
        AddRuleBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { AddRuleFromForm(); });
        AddRuleToggleBtn().Click([this](IInspectable const&, RoutedEventArgs const&) {
            if (selectedIsBuiltin_) return;
            addRuleExpanded_ = !addRuleExpanded_;
            UpdateAddRuleToggleUi();
        });
        NewRuleValueBox().KeyDown([this](IInspectable const&, KeyRoutedEventArgs const& e) {
            if (e.Key() == Windows::System::VirtualKey::Enter) AddRuleFromForm();
        });

        AllowTypeKeywordRadio().Checked([this](IInspectable const&, RoutedEventArgs const&) {
            if (loadingUi_) return;
            allowIsRegex_ = false;
            UpdateAllowAddFormForType();
        });
        AllowTypeRegexRadio().Checked([this](IInspectable const&, RoutedEventArgs const&) {
            if (loadingUi_) return;
            allowIsRegex_ = true;
            UpdateAllowAddFormForType();
        });
        AllowAddBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { AllowAddFlowAsync(); });
        AllowNewValueBox().KeyDown([this](IInspectable const&, KeyRoutedEventArgs const& e) {
            if (e.Key() == Windows::System::VirtualKey::Enter) AllowAddFlowAsync();
        });
        AllowMasterCheck().Click([this](IInspectable const&, RoutedEventArgs const&) {
            bool on = AllowMasterCheck().IsChecked().GetBoolean();
            nlohmann::json out;
            int status = 0;
            if (ApiSend(L"PUT", L"/profiles/" + profileId_ + L"/allowlist-enabled", MakeBody({{"enabled", on}}), out, status)) {
                AllowOffStatusText().Visibility(on ? Visibility::Collapsed : Visibility::Visible);
            }
        });


        ApplyTheme();
        LocalizeStaticUI();
        UpdateAddFormForType();
        UpdateAllowAddFormForType();
    }

    bool RulesPage::IsDarkMode() const
    {
        HKEY hKey;
        DWORD value = 1;
        DWORD size = sizeof(value);
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            RegQueryValueExW(hKey, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&value), &size);
            RegCloseKey(hKey);
        }
        return value == 0;
    }

    void RulesPage::ApplyTheme()
    {
        bool dark = IsDarkMode();
        RootGrid().Background(BrushFrom(dark ? 26 : 245, dark ? 26 : 245, dark ? 26 : 245));
        for (auto& b : { PkgListCardBorder(), PkgDetailHeaderCard(), AddRuleCard(), AllowIntroCard(), AllowAddCard() }) {
            b.Background(BrushFrom(dark ? 32 : 255, dark ? 32 : 255, dark ? 32 : 255));
            b.BorderBrush(BrushFrom(dark ? 68 : 224, dark ? 68 : 224, dark ? 68 : 224));
        }
        for (auto& tb : { PkgSearchBox(), NewRuleValueBox(), NewRuleNameBox(), AllowNewValueBox(), AllowNewNameBox() }) {
            ThemeTb(tb, dark);
        }
        RefreshDescBoxTheme();
        UpdateAddRuleToggleUi();
        SetAccentButton(PackagesSubTabBtn(), rulesSubTab_ == 0, dark);
        SetAccentButton(AllowlistSubTabBtn(), rulesSubTab_ == 1, dark);
    }

    bool RulesPage::ApiGet(std::wstring path, nlohmann::json& out)
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return false;
        int status = 0;
        return app->Engine()->Call(L"GET", path, nullptr, out, status);
    }

    bool RulesPage::ApiSend(std::wstring method, std::wstring path, const nlohmann::json& body, nlohmann::json& out, int& status)
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return false;
        return app->Engine()->Call(method, path, &body, out, status);
    }

    bool RulesPage::ApiSend(std::wstring method, std::wstring path, const nlohmann::json& body, nlohmann::json& out)
    {
        int status = 0;
        return ApiSend(method, path, body, out, status);
    }

    std::wstring RulesPage::SelectedProfileAlias()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app || profileId_.empty()) return L"";
        auto opt = app->Settings()->GetProfileById(profileId_);
        if (!opt) return L"";
        return opt->alias.empty() ? LS(L"Profile_Unnamed") : opt->alias;
    }

    std::wstring RulesPage::PackageDisplayName(const nlohmann::json& meta) const
    {
        if (meta.contains("i18n")) {
            std::wstring s = I18nField(meta, "name");
            if (!s.empty()) return s;
        }
        if (JStr(meta, "id") == L"user.custom.default" && JStr(meta, "name") == L"Custom rules") {
            return LS(L"Rules_CustomRulesName");
        }
        std::wstring n = JStr(meta, "name");
        return n.empty() ? LS(L"Rules_UnnamedLabel") : n;
    }

    std::wstring RulesPage::PackageDisplayDesc(const nlohmann::json& meta) const
    {
        if (meta.contains("i18n")) {
            std::wstring s = I18nField(meta, "description");
            if (!s.empty()) return s;
        }
        return JStr(meta, "description");
    }

    std::wstring RulesPage::RuleDisplayName(const nlohmann::json& r) const
    {
        if (r.contains("i18n")) {
            std::wstring s = I18nField(r, "name");
            if (!s.empty()) return s;
        }
        return JStr(r, "name");
    }

    void RulesPage::SetProfileId(hstring value)
    {
        std::wstring nv = value.c_str();
        if (nv != profileId_) {
            profileId_ = nv;
            selectedPackageId_ = L"";
            addRuleExpanded_ = false;
        }
        RefreshFromEngine();
    }

    void RulesPage::RefreshFromEngine()
    {
        if (profileId_.empty()) {
            auto app = ::AgentRedactor::AppState::Instance();
            if (!app) return;
            auto ps = app->Settings()->GetProfiles();
            if (ps.empty()) return;
            profileId_ = ps[0].id;
        }
        nlohmann::json settingsJ;
        if (ApiGet(L"/settings", settingsJ)) {
            if (settingsJ.contains("ui") && settingsJ["ui"].is_object()) {
                const auto& ui = settingsJ["ui"];
                disabledExpanded_ = ui.value("disabled_packages_expanded", false);
            }
        }
        ApplyTheme();
        LocalizeStaticUI();
        LoadPackages(true);
        LoadAllowlist();
    }

    void RulesPage::LocalizeStaticUI()
    {
        ::AgentRedactor::ApplyCurrentFlowDirection(*this);
        PackagesSubTabBtn().Content(box_value(LS(L"Rules_PackagesTab")));
        AllowlistSubTabBtn().Content(box_value(LS(L"Rules_AllowlistTab")));
        NewPackageBtn().Content(box_value(LS(L"Rules_NewShortBtn")));
        ToolTipService::SetToolTip(NewPackageBtn(), box_value(LS(L"Rules_NewPackageButton")));
        AutomationProperties::SetName(NewPackageBtn(), LS(L"Rules_NewPackageButton"));
        AddBuiltinPackagesBtn().Content(box_value(LS(L"Rules_BuiltinBadge")));
        ToolTipService::SetToolTip(AddBuiltinPackagesBtn(), box_value(LS(L"Rules_AddBuiltinPackagesBtn")));
        AutomationProperties::SetName(AddBuiltinPackagesBtn(), LS(L"Rules_AddBuiltinPackagesBtn"));
        ImportPackageBtn().Content(box_value(LS(L"Rules_ImportShortBtn")));
        ToolTipService::SetToolTip(ImportPackageBtn(), box_value(LS(L"Rules_ImportButton")));
        AutomationProperties::SetName(ImportPackageBtn(), LS(L"Rules_ImportButton"));
        ExportPackageBtn().Content(box_value(LS(L"Rules_ExportShortBtn")));
        ToolTipService::SetToolTip(ExportPackageBtn(), box_value(LS(L"Rules_ExportButton")));
        AutomationProperties::SetName(ExportPackageBtn(), LS(L"Rules_ExportButton"));
        PkgSearchBox().PlaceholderText(LS(L"Rules_SearchPlaceholder"));
        DetailPkgDescBox().PlaceholderText(LS(L"Rules_PackageDescriptionLabel"));
        DetailRenameBtn().Content(box_value(LS(L"Rules_RenameLabel")));
        DetailDuplicateBtn().Content(box_value(LS(L"Rules_DuplicateAsCustomLabel")));
        DetailDeletePkgBtn().Content(box_value(LS(L"Rules_DeletePackageLabel")));
        RulesSectionTitle().Text(LF(L"Rules_RuleCountFormat", { std::to_wstring(detailRulesJson_.size()) }));
        NewTypeKeywordRadio().Content(box_value(LS(L"Rules_KeywordType")));
        NewTypeRegexRadio().Content(box_value(LS(L"Rules_RegexType")));
        NewRuleNameBox().PlaceholderText(LS(L"Rules_NameOptionalPlaceholder"));
        AddRuleBtn().Content(box_value(LS(L"HomePage_Regex_AddButton/Content")));

        AllowIntroText().Text(LS(L"Allowlist_Intro"));
        AllowOverlapHintText().Text(LS(L"Allowlist_OverlapHint"));
        AllowMasterCheck().Content(box_value(LS(L"Allowlist_EnableMasterLabel")));
        AllowOffStatusText().Text(LS(L"Allowlist_OffStatus"));
        AllowTypeKeywordRadio().Content(box_value(LS(L"Rules_KeywordType")));
        AllowTypeRegexRadio().Content(box_value(LS(L"Rules_RegexType")));
        AllowNewValueBox().PlaceholderText(LS(L"Allowlist_ValuePlaceholder"));
        AllowNewNameBox().PlaceholderText(LS(L"Allowlist_NotePlaceholder"));
        AllowNewWholeCheck().Content(box_value(LS(L"Rules_WholeWordLabel")));
        AllowAddBtn().Content(box_value(LS(L"HomePage_Regex_AddButton/Content")));
        UpdateAddRuleToggleUi();

        ScopeText().Text(LF(L"Rules_ProfileScopeFormat", { SelectedProfileAlias() }));
        UpdateSubTabVisibility();
        UpdateAddFormForType();
        UpdateAllowAddFormForType();
        RenderPackageList();
        LoadPackageDetail();
    }

    void RulesPage::PackagesTab_Click(IInspectable const&, RoutedEventArgs const&)
    {
        rulesSubTab_ = 0;
        UpdateSubTabVisibility();
    }

    void RulesPage::AllowlistTab_Click(IInspectable const&, RoutedEventArgs const&)
    {
        rulesSubTab_ = 1;
        UpdateSubTabVisibility();
    }

    void RulesPage::UpdateSubTabVisibility()
    {
        PackagesPanel().Visibility(rulesSubTab_ == 0 ? Visibility::Visible : Visibility::Collapsed);
        AllowlistPanel().Visibility(rulesSubTab_ == 1 ? Visibility::Visible : Visibility::Collapsed);
        PackageActionFooter().Visibility(rulesSubTab_ == 0 ? Visibility::Visible : Visibility::Collapsed);
        bool dark = IsDarkMode();
        SetAccentButton(PackagesSubTabBtn(), rulesSubTab_ == 0, dark);
        SetAccentButton(AllowlistSubTabBtn(), rulesSubTab_ == 1, dark);
    }

    void RulesPage::UpdateAddRuleToggleUi()
    {
        bool dark = IsDarkMode();
        AddRuleToggleBtn().Visibility(selectedIsBuiltin_ ? Visibility::Collapsed : Visibility::Visible);
        AddRuleCard().Visibility((addRuleExpanded_ && !selectedIsBuiltin_) ? Visibility::Visible : Visibility::Collapsed);
        const wchar_t* arrow = addRuleExpanded_ ? L"\u25BC  "
            : (::AgentRedactor::IsCurrentLanguageRtl() ? L"\u25C0  " : L"\u25B6  ");
        AddRuleToggleBtn().Content(box_value(std::wstring(arrow) + LS(L"Rules_AddRuleToggleLabel")));
        AddRuleToggleBtn().Background(BrushFrom(dark ? 40 : 250, dark ? 40 : 250, dark ? 40 : 250));
        AddRuleToggleBtn().Foreground(BrushFrom(dark ? 240 : 26, dark ? 240 : 26, dark ? 240 : 26));
        AddRuleToggleBtn().BorderBrush(BrushFrom(dark ? 70 : 215, dark ? 70 : 215, dark ? 70 : 215));
        AddRuleToggleBtn().BorderThickness(ThicknessHelper::FromUniformLength(1));
    }

    void RulesPage::RefreshDescBoxTheme()
    {
        bool dark = IsDarkMode();
        DetailPkgDescBox().IsReadOnly(detailDescReadonly_);
        if (detailDescReadonly_) {
            auto transparent = BrushFrom(0, 0, 0, 0);
            DetailPkgDescBox().Background(transparent);
            DetailPkgDescBox().BorderBrush(transparent);
            DetailPkgDescBox().BorderThickness(ThicknessHelper::FromUniformLength(0));
            DetailPkgDescBox().Padding(ThicknessHelper::FromLengths(0, 2, 0, 2));
            auto res = DetailPkgDescBox().Resources();
            for (auto key : { L"TextControlBackground", L"TextControlBackgroundPointerOver", L"TextControlBackgroundFocused",
                              L"TextControlBorderBrush", L"TextControlBorderBrushPointerOver", L"TextControlBorderBrushFocused" }) {
                res.Insert(box_value(key), transparent);
            }
        } else {
            DetailPkgDescBox().Padding(ThicknessHelper::FromLengths(10, 6, 10, 6));
            ThemeTb(DetailPkgDescBox(), dark);
        }
    }

    void RulesPage::LoadPackages(bool keepSelection)
    {
        nlohmann::json out;
        if (!ApiGet(L"/packages?profile=" + profileId_, out)) return;
        packagesJson_ = out.value("packages", nlohmann::json::array());
        bool found = false;
        if (keepSelection && !selectedPackageId_.empty()) {
            for (const auto& m : packagesJson_) if (JStr(m, "id") == selectedPackageId_) found = true;
        }
        std::wstring prevSelection = selectedPackageId_;
        if (!found) {
            selectedPackageId_.clear();
            for (const auto& m : packagesJson_) {
                if (JStr(m, "id") == L"user.custom.default") {
                    selectedPackageId_ = L"user.custom.default";
                    break;
                }
            }
            if (selectedPackageId_.empty() && !packagesJson_.empty()) selectedPackageId_ = JStr(packagesJson_[0], "id");
        }
        if (selectedPackageId_ != prevSelection) addRuleExpanded_ = false;
        RenderPackageList();
        LoadPackageDetail();
    }

    void RulesPage::RenderPackageList()
    {
        EnabledPackagesPanel().Children().Clear();
        DisabledPackagesPanel().Children().Clear();
        if (packagesJson_.empty()) return;

        std::wstring q = PkgSearchBox().Text().c_str();
        auto matchesQuery = [&](const nlohmann::json& m) {
            if (q.empty()) return true;
            std::wstring hay = ::AgentRedactor::RuleLowerAscii(PackageDisplayName(m) + L" " + PackageDisplayDesc(m) + L" " + JStr(m, "name"));
            return hay.find(::AgentRedactor::RuleLowerAscii(q)) != std::wstring::npos;
        };

        int enabledCount = 0, disabledCount = 0;
        for (const auto& m : packagesJson_) {
            if (m.value("enabledForProfile", false)) enabledCount++; else disabledCount++;
        }
        EnabledGroupHeader().Text(LF(L"Rules_EnabledGroupFormat", { std::to_wstring(enabledCount) }));
        const wchar_t* disabledArrow = disabledExpanded_ ? L"\u25BC  "
            : (::AgentRedactor::IsCurrentLanguageRtl() ? L"\u25C0  " : L"\u25B6  ");
        DisabledGroupHeaderBtn().Content(box_value(std::wstring(disabledArrow) +
            LF(L"Rules_DisabledGroupFormat", { std::to_wstring(disabledCount) })));
        DisabledPackagesPanel().Visibility(disabledExpanded_ ? Visibility::Visible : Visibility::Collapsed);

        bool dark = IsDarkMode();
        for (const auto& m : packagesJson_) {
            if (!matchesQuery(m)) continue;
            bool isEnabled = m.value("enabledForProfile", false);
            std::wstring pkgId = JStr(m, "id");
            bool selected = (pkgId == selectedPackageId_);

            Grid rowGrid;
            rowGrid.Padding(ThicknessHelper::FromLengths(4, 2, 2, 2));
            rowGrid.Background(BrushFrom(dark ? 45 : 248, dark ? 45 : 248, dark ? 45 : 248));
            rowGrid.CornerRadius(Microsoft::UI::Xaml::CornerRadius(6));
            rowGrid.HorizontalAlignment(HorizontalAlignment::Stretch);
            rowGrid.ColumnSpacing(4);

            auto c0 = ColumnDefinition(); c0.Width(GridLength{ 0, GridUnitType::Auto }); rowGrid.ColumnDefinitions().Append(c0);
            auto c1 = ColumnDefinition(); c1.Width(GridLength{ 1, GridUnitType::Star }); rowGrid.ColumnDefinitions().Append(c1);
            auto c2 = ColumnDefinition(); c2.Width(GridLength{ 0, GridUnitType::Auto }); rowGrid.ColumnDefinitions().Append(c2);

            CheckBox enableCb;
            enableCb.IsChecked(isEnabled);
            enableCb.VerticalAlignment(VerticalAlignment::Center);
            enableCb.MinWidth(28);
            SetAutoId(enableCb, L"PkgEnable_" + pkgId);
            bool builtin = m.value("builtin", false);
            enableCb.Click([this, pkgId](IInspectable const& s, RoutedEventArgs const&) {
                auto cb = s.try_as<CheckBox>();
                if (!cb) return;
                TogglePackageEnabled(pkgId, cb.IsChecked().GetBoolean());
            });
            Grid::SetColumn(enableCb, 0);
            rowGrid.Children().Append(enableCb);

            Button row;
            row.Padding(ThicknessHelper::FromLengths(6, 4, 6, 4));
            row.Margin(ThicknessHelper::FromUniformLength(0));
            row.HorizontalAlignment(HorizontalAlignment::Stretch);
            row.HorizontalContentAlignment(HorizontalAlignment::Stretch);
            row.CornerRadius(Microsoft::UI::Xaml::CornerRadius(6));
            row.Background(selected
                ? BrushFrom(dark ? 55 : 220, dark ? 85 : 232, dark ? 135 : 255, 255)
                : BrushFrom(dark ? 45 : 248, dark ? 45 : 248, dark ? 45 : 248));
            row.BorderBrush(BrushFrom(dark ? 80 : 210, dark ? 80 : 210, dark ? 80 : 210));
            row.BorderThickness(ThicknessHelper::FromUniformLength(1));

            StackPanel textCol;
            textCol.Spacing(1);
            TextBlock title;
            std::wstring dispName = PackageDisplayName(m);
            title.Text(dispName);
            title.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
            title.FontSize(13);
            title.TextWrapping(TextWrapping::Wrap);
            title.Foreground(BrushFrom(dark ? 255 : 26, dark ? 255 : 26, dark ? 255 : 26));
            textCol.Children().Append(title);

            std::wstring badges = builtin ? LS(L"Rules_BuiltinBadge") : LS(L"Rules_CustomBadge");
    
            TextBlock sub;
            sub.Text(LF(L"Rules_UsedByFormat", { std::to_wstring(m.value("enabledProfileCount", 0)) }) + L"  |  " + badges);
            sub.FontSize(10);
            sub.Opacity(0.7);
            sub.TextWrapping(TextWrapping::Wrap);
            sub.Foreground(BrushFrom(dark ? 230 : 40, dark ? 230 : 40, dark ? 230 : 40));
            textCol.Children().Append(sub);

            SetAutoId(row, L"PkgRow_" + pkgId);
            row.Content(textCol);
            ToolTipService::SetToolTip(row, box_value(hstring(dispName)));
            row.Click([this, pkgId](IInspectable const&, RoutedEventArgs const&) {
                if (selectedPackageId_ == pkgId) return;
                if (selectedPackageId_ != pkgId) addRuleExpanded_ = false;
                selectedPackageId_ = pkgId;
                RenderPackageList();
                LoadPackageDetail();
            });
            Grid::SetColumn(row, 1);
            rowGrid.Children().Append(row);

            StackPanel arrows;
            arrows.Orientation(Orientation::Vertical);
            arrows.Spacing(2);
            Button upBtn;
            upBtn.FontSize(10);
            upBtn.Padding(ThicknessHelper::FromLengths(4, 0, 4, 0));
            upBtn.Content(box_value(L"\u25B2"));
            upBtn.MinWidth(24); upBtn.MaxWidth(26); upBtn.MinHeight(18);
            SetAutoId(upBtn, L"PkgMoveUp_" + pkgId);
            upBtn.Click([this, pkgId](IInspectable const&, RoutedEventArgs const&) { MovePackage(pkgId, -1); });
            Button downBtn;
            downBtn.FontSize(10);
            downBtn.Padding(ThicknessHelper::FromLengths(4, 0, 4, 0));
            downBtn.Content(box_value(L"\u25BC"));
            downBtn.MinWidth(24); downBtn.MaxWidth(26); downBtn.MinHeight(18);
            SetAutoId(downBtn, L"PkgMoveDown_" + pkgId);
            downBtn.Click([this, pkgId](IInspectable const&, RoutedEventArgs const&) { MovePackage(pkgId, 1); });
            arrows.Children().Append(upBtn);
            arrows.Children().Append(downBtn);
            Grid::SetColumn(arrows, 2);
            rowGrid.Children().Append(arrows);

            if (isEnabled) EnabledPackagesPanel().Children().Append(rowGrid);
            else DisabledPackagesPanel().Children().Append(rowGrid);
        }
    }

    void RulesPage::LoadPackageDetail()
    {
        RulesRowsPanel().Children().Clear();
        ruleValueOrig_.clear();
        ruleNameOrig_.clear();
        if (selectedPackageId_.empty()) {
            selectedIsBuiltin_ = false;
            DetailPkgTitle().Text(L"");
            DetailPkgMetaText().Text(L"");
            DetailPkgDescBox().Text(L"");
            UpdateAddRuleToggleUi();
            return;
        }
        nlohmann::json detail;
        if (!ApiGet(L"/packages/" + selectedPackageId_ + L"?profile=" + profileId_, detail)) return;
        nlohmann::json meta = detail.value("package", nlohmann::json::object());
        detailRulesJson_ = detail.value("rules", nlohmann::json::array());

        DetailPkgTitle().Text(PackageDisplayName(meta));
        std::wstring badges = meta.value("builtin", false) ? LS(L"Rules_BuiltinBadge") : LS(L"Rules_CustomBadge");
        DetailPkgMetaText().Text(LF(L"Rules_UsedByFormat", { std::to_wstring(meta.value("enabledProfileCount", 0)) }) +
            L"  |  " + badges + L"  |  " + LF(L"Rules_RuleCountFormat", { std::to_wstring(meta.value("ruleCount", 0)) }));

        loadingUi_ = true;
        bool builtin = meta.value("builtin", false);
        selectedIsBuiltin_ = builtin;
        detailDescOrig_ = PackageDisplayDesc(meta);
        detailDescReadonly_ = builtin;
        DetailPkgDescBox().Text(detailDescOrig_);
        RefreshDescBoxTheme();
        if (builtin) addRuleExpanded_ = false;
        loadingUi_ = false;

        DetailRenameBtn().Visibility(builtin ? Visibility::Collapsed : Visibility::Visible);
        DetailDeletePkgBtn().Visibility(Visibility::Visible);
        DetailDuplicateBtn().Visibility(builtin ? Visibility::Visible : Visibility::Collapsed);

        AddToLabel().Text(LF(L"Rules_AddToLabelFormat", { PackageDisplayName(meta) }));
        RulesSectionTitle().Text(LF(L"Rules_RuleCountFormat", { std::to_wstring(detailRulesJson_.size()) }));
        UpdateAddRuleToggleUi();
        RenderRuleRows();
    }

    void RulesPage::RenderRuleRows()
    {
        RulesRowsPanel().Children().Clear();
        ruleValueOrig_.clear();
        ruleNameOrig_.clear();
        bool dark = IsDarkMode();
        std::wstring q = ::AgentRedactor::RuleLowerAscii(PkgSearchBox().Text().c_str());

        for (const auto& r : detailRulesJson_) {
            std::wstring rid = JStr(r, "id");
            std::wstring val = JStr(r, "value");
            bool isKw = (JStr(r, "type") == L"keyword");
            std::wstring nm = selectedIsBuiltin_ ? RuleDisplayName(r) : JStr(r, "name");

            if (!q.empty()) {
                std::wstring hay = ::AgentRedactor::RuleLowerAscii(nm + L" " + JStr(r, "name") + L" " + val);
                if (hay.find(q) == std::wstring::npos) continue;
            }

            ruleValueOrig_[rid] = val;
            ruleNameOrig_[rid] = nm;

            Border card;
            card.CornerRadius(Microsoft::UI::Xaml::CornerRadius(0));
            card.Padding(ThicknessHelper::FromLengths(2, 8, 2, 10));
            card.HorizontalAlignment(HorizontalAlignment::Stretch);
            card.Background(BrushFrom(0, 0, 0, 0));
            card.BorderBrush(BrushFrom(dark ? 56 : 214, dark ? 56 : 214, dark ? 56 : 214));
            card.BorderThickness(ThicknessHelper::FromLengths(0, 0, 0, 1));

            Grid g;
            auto r0 = RowDefinition(); r0.Height(GridLength{ 0, GridUnitType::Auto }); g.RowDefinitions().Append(r0);
            auto r1 = RowDefinition(); r1.Height(GridLength{ 0, GridUnitType::Auto }); g.RowDefinitions().Append(r1);

            Grid topGrid;
            topGrid.ColumnSpacing(8);
            topGrid.VerticalAlignment(VerticalAlignment::Center);
            for (GridUnitType t : { GridUnitType::Auto, GridUnitType::Auto, GridUnitType::Star, GridUnitType::Auto, GridUnitType::Auto }) {
                auto cd = ColumnDefinition();
                cd.Width(GridLength{ t == GridUnitType::Star ? 1.0 : 0.0, t });
                topGrid.ColumnDefinitions().Append(cd);
            }

            CheckBox enCb;
            enCb.IsChecked(r.value("enabledForProfile", r.value("enabled", true)));
            enCb.VerticalAlignment(VerticalAlignment::Center);
            enCb.MinWidth(26);
            SetAutoId(enCb, isKw ? L"KeywordCheckBox_" + rid : L"RegexCheckBox_" + rid);
            if (r.value("overriddenForProfile", false)) {
                ToolTipService::SetToolTip(enCb, box_value(LS(L"Rules_OverrideHint")));
            }
            enCb.Click([this, rid](IInspectable const& s, RoutedEventArgs const&) {
                auto cb = s.try_as<CheckBox>();
                if (!cb) return;
                bool on = cb.IsChecked().GetBoolean();
                nlohmann::json out;
                int status = 0;
                bool ok = ApiSend(L"POST", L"/packages/" + selectedPackageId_ + L"/rules/" + rid + L"/enabled",
                    MakeBody({{"enabled", on}, {"profileId", ::AgentRedactor::Utils::WideToUtf8(profileId_)}}), out, status);
                if (!ok) {
                    cb.IsChecked(!on);
                    ShowStatus(JStr(out, "message"));
                }
            });
            Grid::SetColumn(enCb, 0);
            topGrid.Children().Append(enCb);

            TextBlock typeTb;
            typeTb.Text(isKw ? LS(L"Rules_KeywordType") : LS(L"Rules_RegexType"));
            typeTb.FontSize(12);
            typeTb.Opacity(0.75);
            typeTb.VerticalAlignment(VerticalAlignment::Center);
            typeTb.MinWidth(54);
            typeTb.Foreground(BrushFrom(dark ? 240 : 40, dark ? 240 : 40, dark ? 240 : 40));
            Grid::SetColumn(typeTb, 1);
            topGrid.Children().Append(typeTb);

            TextBox nameBox;
            nameBox.HorizontalAlignment(HorizontalAlignment::Stretch);
            nameBox.MinWidth(80);
            nameBox.Margin(ThicknessHelper::FromUniformLength(0));
            nameBox.Text(nm);
            nameBox.IsReadOnly(selectedIsBuiltin_);
            nameBox.PlaceholderText(LS(L"Rules_NameOptionalPlaceholder"));
            nameBox.MinHeight(28);
            nameBox.VerticalAlignment(VerticalAlignment::Center);
            SetAutoId(nameBox, L"RuleName_" + rid);
            ThemeTb(nameBox, dark);
            if (!selectedIsBuiltin_) {
                nameBox.LostFocus([this, rid, nameBox](IInspectable const&, RoutedEventArgs const&) {
                    if (loadingUi_) return;
                    std::wstring nv = nameBox.Text().c_str();
                    auto it = ruleNameOrig_.find(rid);
                    if (it != ruleNameOrig_.end() && it->second == nv) return;
                    nlohmann::json out;
                    int status = 0;
                    if (ApiSend(L"PUT", L"/packages/" + selectedPackageId_ + L"/rules/" + rid, MakeBody({{"name", ::AgentRedactor::Utils::WideToUtf8(nv)}}), out, status)) {
                        ruleNameOrig_[rid] = nv;
                    } else {
                        ShowStatus(JStr(out, "message"));
                        loadingUi_ = true;
                        nameBox.Text(ruleNameOrig_[rid]);
                        loadingUi_ = false;
                    }
                });
            }
            Grid::SetColumn(nameBox, 2);
            topGrid.Children().Append(nameBox);

            StackPanel optionsPanel;
            optionsPanel.Orientation(Orientation::Horizontal);
            optionsPanel.Spacing(10);
            optionsPanel.VerticalAlignment(VerticalAlignment::Center);

            if (selectedIsBuiltin_) {
                optionsPanel.Visibility(Visibility::Collapsed);
            } else if (isKw) {
                Button caseBtn;
                bool cs = r.value("case_sensitive", true);
                caseBtn.Content(box_value(cs ? LS(L"Common_Yes") : LS(L"Common_No")));
                caseBtn.MinHeight(28);
                caseBtn.Padding(ThicknessHelper::FromLengths(8, 2, 8, 2));
                SetAutoId(caseBtn, L"KeywordCaseButton_" + rid);
                ToolTipService::SetToolTip(caseBtn, box_value(LS(L"Rules_CaseSensitiveLabel")));
                caseBtn.Click([this, rid, caseBtn](IInspectable const&, RoutedEventArgs const&) {
                    std::wstring cur = std::wstring(unbox_value<hstring>(caseBtn.Content()).c_str());
                    bool next = (cur != LS(L"Common_Yes"));
                    nlohmann::json out;
                    int status = 0;
                    if (ApiSend(L"PUT", L"/packages/" + selectedPackageId_ + L"/rules/" + rid, MakeBody({{"case_sensitive", next}}), out, status)) {
                        caseBtn.Content(box_value(next ? LS(L"Common_Yes") : LS(L"Common_No")));
                    } else {
                        ShowStatus(JStr(out, "message"));
                    }
                });
                optionsPanel.Children().Append(caseBtn);

                CheckBox ww;
                ww.Content(box_value(LS(L"Rules_WholeWordLabel")));
                ww.IsChecked(r.value("whole_word", false));
                ww.VerticalAlignment(VerticalAlignment::Center);
                ww.Foreground(BrushFrom(dark ? 240 : 40, dark ? 240 : 40, dark ? 240 : 40));
                SetAutoId(ww, L"KeywordWholeWord_" + rid);
                ww.Click([this, rid, ww](IInspectable const&, RoutedEventArgs const&) {
                    bool on = ww.IsChecked().GetBoolean();
                    nlohmann::json out;
                    int status = 0;
                    if (!ApiSend(L"PUT", L"/packages/" + selectedPackageId_ + L"/rules/" + rid, MakeBody({{"whole_word", on}}), out, status)) {
                        ww.IsChecked(!on);
                        ShowStatus(JStr(out, "message"));
                    }
                });
                optionsPanel.Children().Append(ww);
            } else {
                CheckBox ic;
                ic.Content(box_value(LS(L"Rules_IgnoreCaseLabel")));
                ic.IsChecked(::AgentRedactor::RuleTrim(val).compare(0, 4, L"(?i)") == 0);
                ic.VerticalAlignment(VerticalAlignment::Center);
                ic.Foreground(BrushFrom(dark ? 240 : 40, dark ? 240 : 40, dark ? 240 : 40));
                SetAutoId(ic, L"RuleIgnoreCase_" + rid);
                ic.Click([this, rid, ic](IInspectable const&, RoutedEventArgs const&) {
                    bool on = ic.IsChecked().GetBoolean();
                    auto it = ruleValueOrig_.find(rid);
                    std::wstring cur = it != ruleValueOrig_.end() ? it->second : L"";
                    std::wstring trimmed = ::AgentRedactor::RuleTrim(cur);
                    std::wstring bare = trimmed.compare(0, 4, L"(?i)") == 0 ? ::AgentRedactor::RuleTrim(trimmed.substr(4)) : trimmed;
                    std::wstring nextPat = on ? (std::wstring(L"(?i)") + bare) : bare;
                    nlohmann::json out;
                    int status = 0;
                    if (ApiSend(L"PUT", L"/packages/" + selectedPackageId_ + L"/rules/" + rid, MakeBody({{"value", ::AgentRedactor::Utils::WideToUtf8(nextPat)}}), out, status)) {
                        std::wstring serverVal = JStr(out.value("rule", nlohmann::json::object()), "value");
                        if (serverVal.empty()) serverVal = nextPat;
                        ruleValueOrig_[rid] = serverVal;
                        RefreshRuleValueBox(rid, serverVal);
                    } else {
                        ic.IsChecked(!on);
                        ShowStatus(JStr(out, "message"));
                    }
                });
                optionsPanel.Children().Append(ic);
            }
            Grid::SetColumn(optionsPanel, 3);
            topGrid.Children().Append(optionsPanel);

            Button delBtn;
            delBtn.Content(box_value(L"\uE74D"));
            delBtn.FontFamily(Microsoft::UI::Xaml::Media::FontFamily(L"Segoe Fluent Icons"));
            delBtn.MinWidth(32); delBtn.MinHeight(28);
            delBtn.Padding(ThicknessHelper::FromLengths(4, 2, 4, 2));
            SetAutoId(delBtn, isKw ? L"KeywordDeleteButton_" + rid : L"RegexDeleteButton_" + rid);
            delBtn.Visibility(selectedIsBuiltin_ ? Visibility::Collapsed : Visibility::Visible);
            if (!selectedIsBuiltin_) {
                delBtn.Click([this, rid](IInspectable const&, RoutedEventArgs const&) {
                    nlohmann::json out;
                    int status = 0;
                    if (ApiSend(L"DELETE", L"/packages/" + selectedPackageId_ + L"/rules/" + rid, nlohmann::json::object(), out, status)) {
                        LoadPackageDetail();
                        LoadPackages(true);
                        ShowStatus(LS(L"Rules_StatusRuleRemoved"));
                    } else {
                        ShowStatus(JStr(out, "message"));
                    }
                });
            }
            Grid::SetColumn(delBtn, 4);
            topGrid.Children().Append(delBtn);

            Grid::SetRow(topGrid, 0);
            g.Children().Append(topGrid);

            TextBox valBox;
            valBox.HorizontalAlignment(HorizontalAlignment::Stretch);
            valBox.TextWrapping(TextWrapping::Wrap);
            valBox.Text(val);
            valBox.FontFamily(Microsoft::UI::Xaml::Media::FontFamily(L"Consolas"));
            valBox.FontSize(13);
            if (!isKw) {
                valBox.FlowDirection(FlowDirection::LeftToRight);
                valBox.TextAlignment(TextAlignment::Left);
            }
            valBox.Margin(ThicknessHelper::FromLengths(0, 8, 0, 0));
            SetAutoId(valBox, isKw ? L"KeywordTextBox_" + rid : L"RegexTextBox_" + rid);
            ThemeTb(valBox, dark);
            valBox.IsReadOnly(selectedIsBuiltin_);
            if (!selectedIsBuiltin_) valBox.LostFocus([this, rid, valBox](IInspectable const&, RoutedEventArgs const&) {
                if (loadingUi_) return;
                std::wstring nv = ::AgentRedactor::RuleTrim(valBox.Text().c_str());
                auto it = ruleValueOrig_.find(rid);
                if (it != ruleValueOrig_.end() && it->second == nv) return;
                nlohmann::json out;
                int status = 0;
                if (ApiSend(L"PUT", L"/packages/" + selectedPackageId_ + L"/rules/" + rid, MakeBody({{"value", ::AgentRedactor::Utils::WideToUtf8(nv)}}), out, status)) {
                    std::wstring sv = JStr(out.value("rule", nlohmann::json::object()), "value");
                    if (sv.empty()) sv = nv;
                    ruleValueOrig_[rid] = sv;
                    loadingUi_ = true;
                    valBox.Text(sv);
                    loadingUi_ = false;
                } else {
                    std::wstring msg = JStr(out, "message");
                    if (JStr(out, "error") == L"duplicate_rule") msg = LS(L"Validation_DuplicateEntry");
                    ShowRuleErrorDialogAsync(LS(L"Dialog_ValidationError_Title"), msg);
                    loadingUi_ = true;
                    valBox.Text(it != ruleValueOrig_.end() ? it->second : L"");
                    loadingUi_ = false;
                }
            });
            Grid::SetRow(valBox, 1);
            g.Children().Append(valBox);

            card.Child(g);
            RulesRowsPanel().Children().Append(card);
        }
    }

    void RulesPage::RefreshRuleValueBox(const std::wstring& rid, const std::wstring& value)
    {
        // Find row's value textbox by AutomationId via RulesRowsPanel descendants.
        for (uint32_t i = 0; i < RulesRowsPanel().Children().Size(); ++i) {
            auto card = RulesRowsPanel().Children().GetAt(i).try_as<Border>();
            if (!card) continue;
            auto g = card.Child().try_as<Grid>();
            if (!g) continue;
            for (uint32_t j = 0; j < g.Children().Size(); ++j) {
                auto tb = g.Children().GetAt(j).try_as<TextBox>();
                if (!tb) continue;
                if (std::wstring(AutomationProperties::GetAutomationId(tb).c_str()) == L"RegexTextBox_" + rid) {
                    loadingUi_ = true;
                    tb.Text(value);
                    loadingUi_ = false;
                    return;
                }
            }
        }
    }

    void RulesPage::TogglePackageEnabled(std::wstring pkgId, bool enabled)
    {
        nlohmann::json out;
        int status = 0;
        if (ApiSend(L"PUT", L"/profiles/" + profileId_ + L"/packages/" + pkgId,
            MakeBody({{"enabled", enabled}}), out, status)) {
            LoadPackages(true);
        } else {
            ShowStatus(JStr(out, "message"));
            LoadPackages(true);
        }
    }

    std::wstring RulesPage::PackageDisplayNameForId(const std::wstring& pkgId) const
    {
        for (const auto& m : packagesJson_) if (JStr(m, "id") == pkgId) return PackageDisplayName(m);
        return pkgId;
    }

    void RulesPage::MovePackage(std::wstring pkgId, int delta)
    {
        std::vector<std::wstring> enabledOrder, disabledOrder;
        for (const auto& m : packagesJson_) {
            std::wstring id = JStr(m, "id");
            if (m.value("enabledForProfile", false)) enabledOrder.push_back(id);
            else disabledOrder.push_back(id);
        }
        std::vector<std::wstring>* group = nullptr;
        for (auto& g : { &enabledOrder, &disabledOrder }) {
            for (size_t i = 0; i < g->size(); ++i) if ((*g)[i] == pkgId) group = &*g;
        }
        if (!group) return;
        size_t idx = 0;
        for (size_t i = 0; i < group->size(); ++i) if ((*group)[i] == pkgId) idx = i;
        if (delta < 0 && idx == 0) return;
        if (delta > 0 && idx + 1 >= group->size()) return;
        size_t target = (delta < 0) ? idx - 1 : idx + 1;
        std::swap((*group)[idx], (*group)[target]);

        nlohmann::json order = nlohmann::json::array();
        for (const auto& id : enabledOrder) order.push_back(::AgentRedactor::Utils::WideToUtf8(id));
        for (const auto& id : disabledOrder) order.push_back(::AgentRedactor::Utils::WideToUtf8(id));
        nlohmann::json out;
        int status = 0;
        if (ApiSend(L"POST", L"/packages/reorder", MakeBody({{"order", order}}), out, status)) LoadPackages(true);
    }

    void RulesPage::UpdateAddFormForType()
    {
        loadingUi_ = true;
        NewTypeKeywordRadio().IsChecked(!newIsRegex_);
        NewTypeRegexRadio().IsChecked(newIsRegex_);
        NewRuleCaseCheck().Content(box_value(newIsRegex_ ? LS(L"Rules_IgnoreCaseLabel") : LS(L"Rules_CaseSensitiveLabel")));
        NewRuleCaseCheck().IsChecked(false);
        NewRuleWholeWordCheck().Visibility(newIsRegex_ ? Visibility::Collapsed : Visibility::Visible);
        NewRuleValueBox().FlowDirection(newIsRegex_ || !::AgentRedactor::IsCurrentLanguageRtl()
            ? FlowDirection::LeftToRight : FlowDirection::RightToLeft);
        if (newIsRegex_) NewRuleValueBox().TextAlignment(TextAlignment::Left);
        NewRuleValueBox().PlaceholderText(newIsRegex_
            ? LS(L"HomePage_Regex_Placeholder/PlaceholderText")
            : LS(L"HomePage_Keywords_Placeholder/PlaceholderText"));
        loadingUi_ = false;
    }

    void RulesPage::AddRuleFromForm()
    {
        if (selectedPackageId_.empty() || selectedIsBuiltin_) return;
        std::wstring value = NewRuleValueBox().Text().c_str();
        if (::AgentRedactor::RuleTrim(value).empty()) {
            ShowRuleErrorDialogAsync(LS(L"Dialog_ValidationError_Title"), LS(L"Validation_InvalidRegexGeneric"));
            return;
        }
        nlohmann::json body = nlohmann::json::object();
        std::wstring v = value;
        if (newIsRegex_) {
            body["type"] = "regex";
            if (NewRuleCaseCheck().IsChecked().GetBoolean() && v.compare(0, 4, L"(?i)") != 0) v = L"(?i)" + v;
            body["value"] = ::AgentRedactor::Utils::WideToUtf8(v);
        } else {
            body["type"] = "keyword";
            body["case_sensitive"] = NewRuleCaseCheck().IsChecked().GetBoolean();
            body["whole_word"] = NewRuleWholeWordCheck().IsChecked().GetBoolean();
            body["value"] = ::AgentRedactor::Utils::WideToUtf8(value);
        }
        std::wstring nm = NewRuleNameBox().Text().c_str();
        if (!nm.empty()) body["name"] = ::AgentRedactor::Utils::WideToUtf8(nm);
        if (!profileId_.empty()) body["profileId"] = ::AgentRedactor::Utils::WideToUtf8(profileId_);

        nlohmann::json out;
        int status = 0;
        if (ApiSend(L"POST", L"/packages/" + selectedPackageId_ + L"/rules", body, out, status)) {
            loadingUi_ = true;
            NewRuleValueBox().Text(L"");
            NewRuleNameBox().Text(L"");
            loadingUi_ = false;
            LoadPackageDetail();
            LoadPackages(true);
        } else {
            std::wstring msg = JStr(out, "message");
            if (JStr(out, "error") == L"duplicate_rule") msg = LS(L"Validation_DuplicateEntry");
            ShowRuleErrorDialogAsync(LS(L"Dialog_ValidationError_Title"), msg);
        }
    }

    void RulesPage::ShowStatus(std::wstring text)
    {
        RulesStatusText().Text(text);
    }

    winrt::fire_and_forget RulesPage::ShowRuleErrorDialogAsync(std::wstring title, std::wstring message)
    {
        auto lifetime = get_strong();
        if (lifetime->activeDialog_) co_return;
        try {
            ContentDialog dlg;
            ::AgentRedactor::ApplyCurrentFlowDirection(dlg);
            dlg.XamlRoot(lifetime->XamlRoot());
            dlg.Title(box_value(title.empty() ? LS(L"Dialog_Error_Title") : title));
            dlg.Content(box_value(message));
            dlg.CloseButtonText(LS(L"Dialog_OKButton"));
            lifetime->activeDialog_ = dlg;
            co_await dlg.ShowAsync();
            lifetime->activeDialog_ = nullptr;
        } catch (...) {
            lifetime->activeDialog_ = nullptr;
        }
    }

    winrt::fire_and_forget RulesPage::ShowPackageDialogAsync(bool isRename, std::wstring pkgId, std::wstring initialName, std::wstring initialDesc)
    {
        auto lifetime = get_strong();
        if (lifetime->activeDialog_) co_return;
        try {
            ContentDialog dlg;
            ::AgentRedactor::ApplyCurrentFlowDirection(dlg);
            dlg.XamlRoot(lifetime->XamlRoot());
            dlg.Title(box_value(LS(isRename ? L"Rules_RenamePackageDialogTitle" : L"Rules_NewPackageDialogTitle")));
            dlg.PrimaryButtonText(LS(isRename ? L"Rules_RenameLabel" : L"Rules_NewPackageButton"));
            dlg.CloseButtonText(LS(L"Dialog_CancelButton"));
            dlg.DefaultButton(ContentDialogButton::Primary);

            StackPanel sp;
            sp.Spacing(8);
            TextBox nameBox;
            nameBox.PlaceholderText(LS(L"Rules_PackageNameLabel"));
            nameBox.Text(initialName);
            SetAutoId(nameBox, L"PackageNameDialogBox");
            sp.Children().Append(nameBox);
            TextBox descBox;
            if (!isRename) {
                descBox.PlaceholderText(LS(L"Rules_PackageDescriptionLabel"));
                descBox.Text(initialDesc);
                SetAutoId(descBox, L"PackageDescDialogBox");
                sp.Children().Append(descBox);
            }
            dlg.Content(sp);
            lifetime->activeDialog_ = dlg;
            auto result = co_await dlg.ShowAsync();
            lifetime->activeDialog_ = nullptr;
            if (result != ContentDialogResult::Primary) co_return;

            std::wstring name = nameBox.Text().c_str();
            if (::AgentRedactor::RuleTrim(name).empty()) {
                lifetime->ShowRuleErrorDialogAsync(LS(L"Dialog_ValidationError_Title"), LS(L"Rules_PackageNameLabel"));
                co_return;
            }
            nlohmann::json out;
            int status = 0;
            bool ok = false;
            if (isRename) {
                ok = lifetime->ApiSend(L"PUT", L"/packages/" + pkgId, MakeBody({{"name", ::AgentRedactor::Utils::WideToUtf8(name)}}), out, status);
            } else {
                nlohmann::json body = MakeBody({
                    {"name", ::AgentRedactor::Utils::WideToUtf8(name)},
                    {"description", ::AgentRedactor::Utils::WideToUtf8(descBox.Text().c_str())},
                    {"profileId", ::AgentRedactor::Utils::WideToUtf8(lifetime->profileId_)},
                    {"enableOnProfile", true}
                });
                ok = lifetime->ApiSend(L"POST", L"/packages", body, out, status);
            }
            if (ok) {
                std::wstring newId = isRename ? pkgId : JStr(out.value("package", nlohmann::json::object()), "id");
                lifetime->LoadPackages(true);
                if (!newId.empty()) {
                    lifetime->selectedPackageId_ = newId;
                    lifetime->LoadPackages(true);
                }
            } else {
                lifetime->ShowRuleErrorDialogAsync(LS(L"Dialog_Error_Title"), JStr(out, "message"));
            }
        } catch (...) {
            lifetime->activeDialog_ = nullptr;
        }
    }

    winrt::fire_and_forget RulesPage::ConfirmDeletePackageAsync(std::wstring pkgId, std::wstring pkgName)
    {
        auto lifetime = get_strong();
        if (lifetime->activeDialog_) co_return;
        ContentDialog dlg;
        ::AgentRedactor::ApplyCurrentFlowDirection(dlg);
        dlg.XamlRoot(lifetime->XamlRoot());
        bool isBuiltinPkg = false;
        for (const auto& m : lifetime->packagesJson_) if (JStr(m, "id") == pkgId) isBuiltinPkg = m.value("builtin", false);
        dlg.Title(box_value(LS(L"Rules_DeletePackageConfirmTitle")));
        dlg.Content(box_value(isBuiltinPkg ? LS(L"Rules_DeleteBuiltinConfirmMessage") : LS(L"Rules_DeletePackageConfirmMessage")));
        dlg.PrimaryButtonText(LS(L"Rules_DeletePackageLabel"));
        dlg.CloseButtonText(LS(L"Dialog_CancelButton"));
        dlg.DefaultButton(ContentDialogButton::Close);
        lifetime->activeDialog_ = dlg;
        auto result = co_await dlg.ShowAsync();
        lifetime->activeDialog_ = nullptr;
        if (result != ContentDialogResult::Primary) co_return;

        nlohmann::json out;
        int status = 0;
        if (lifetime->ApiSend(L"DELETE", L"/packages/" + pkgId, nlohmann::json::object(), out, status)) {
            lifetime->selectedPackageId_.clear();
            lifetime->LoadPackages(false);
        } else {
            lifetime->ShowRuleErrorDialogAsync(LS(L"Dialog_Error_Title"), JStr(out, "message"));
        }
    }

    winrt::fire_and_forget RulesPage::DuplicatePackageAsync(std::wstring pkgId)
    {
        auto lifetime = get_strong();
        std::wstring srcName;
        for (const auto& m : lifetime->packagesJson_) if (JStr(m, "id") == pkgId) srcName = lifetime->PackageDisplayName(m);
        nlohmann::json body = MakeBody({
            {"name", ::AgentRedactor::Utils::WideToUtf8(srcName + LS(L"Rules_CopySuffix"))},
            {"duplicateFromPackageId", ::AgentRedactor::Utils::WideToUtf8(pkgId)},
            {"profileId", ::AgentRedactor::Utils::WideToUtf8(lifetime->profileId_)},
            {"enableOnProfile", true}
        });
        nlohmann::json out;
        int status = 0;
        if (lifetime->ApiSend(L"POST", L"/packages", body, out, status)) {
            std::wstring newId = JStr(out.value("package", nlohmann::json::object()), "id");
            lifetime->LoadPackages(true);
            if (!newId.empty()) {
                lifetime->selectedPackageId_ = newId;
                lifetime->LoadPackages(true);
            }
        }
        co_return;
    }

    void RulesPage::NewPackage_Click(IInspectable const&, RoutedEventArgs const&)
    {
        ShowPackageDialogAsync(false, L"", L"", L"");
    }

    void RulesPage::AddBuiltinPackages_Click(IInspectable const&, RoutedEventArgs const&)
    {
        ShowAddBuiltinPackagesDialogAsync();
    }

    winrt::fire_and_forget RulesPage::ShowAddBuiltinPackagesDialogAsync()
    {
        auto lifetime = get_strong();
        if (lifetime->activeDialog_) co_return;
        nlohmann::json cat;
        if (!lifetime->ApiGet(L"/builtin-packages/catalog?profile=" + lifetime->profileId_, cat)) co_return;
        auto items = std::make_shared<std::vector<nlohmann::json>>();
        if (cat.contains("packages") && cat["packages"].is_array()) {
            for (const auto& item : cat["packages"]) items->push_back(item);
        }
        auto selected = std::make_shared<std::map<std::wstring, bool>>();
        auto showAll = std::make_shared<bool>(false);

        try {
            ContentDialog dlg;
            ::AgentRedactor::ApplyCurrentFlowDirection(dlg);
            dlg.XamlRoot(lifetime->XamlRoot());
            dlg.Title(box_value(LS(L"Rules_AddBuiltinPackagesBtn")));
            dlg.PrimaryButtonText(LS(L"HomePage_Regex_AddButton/Content"));
            dlg.CloseButtonText(LS(L"Dialog_CancelButton"));
            dlg.DefaultButton(ContentDialogButton::Primary);
            dlg.IsPrimaryButtonEnabled(false);
            dlg.MaxWidth(880);

            bool dark = lifetime->IsDarkMode();
            Grid root;
            root.MinWidth(660);
            for (int i = 0; i < 4; ++i) {
                RowDefinition rd;
                rd.Height(GridLength{ 0, GridUnitType::Auto });
                root.RowDefinitions().Append(rd);
            }

            StackPanel filterRow;
            filterRow.Orientation(Orientation::Horizontal);
            filterRow.Spacing(16);
            filterRow.Margin(ThicknessHelper::FromLengths(0, 0, 0, 8));
            Button availRb;
            availRb.Content(box_value(LS(L"Rules_BuiltinAvailableTab")));
            availRb.Padding(ThicknessHelper::FromLengths(12, 5, 12, 5));
            availRb.FontSize(13);
            SetAutoId(availRb, L"BuiltinAddFilterAvailable");
            Button allRb;
            allRb.Content(box_value(LS(L"Rules_BuiltinAllTab")));
            allRb.Padding(ThicknessHelper::FromLengths(12, 5, 12, 5));
            allRb.FontSize(13);
            SetAutoId(allRb, L"BuiltinAddFilterAll");
            filterRow.Children().Append(availRb);
            filterRow.Children().Append(allRb);
            Grid::SetRow(filterRow, 0);
            root.Children().Append(filterRow);

            TextBox searchBox;
            searchBox.PlaceholderText(LS(L"Rules_SearchPlaceholder"));
            searchBox.Margin(ThicknessHelper::FromLengths(0, 0, 0, 8));
            ThemeTb(searchBox, dark);
            SetAutoId(searchBox, L"BuiltinAddSearchBox");
            Grid::SetRow(searchBox, 1);
            root.Children().Append(searchBox);

            ScrollViewer sv;
            sv.MaxHeight(360);
            sv.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
            sv.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
            StackPanel rowsPanel;
            sv.Content(rowsPanel);
            Grid::SetRow(sv, 2);
            root.Children().Append(sv);

            CheckBox enableCb;
            enableCb.Margin(ThicknessHelper::FromLengths(0, 10, 0, 0));
            enableCb.Content(box_value(LF(L"Rules_EnableOnCurrentProfileFormat", { lifetime->SelectedProfileAlias() })));
            enableCb.Foreground(BrushFrom(dark ? 240 : 26, dark ? 240 : 26, dark ? 240 : 26));
            enableCb.IsChecked(true);
            SetAutoId(enableCb, L"BuiltinAddEnableProfileCheck");
            Grid::SetRow(enableCb, 3);
            root.Children().Append(enableCb);

            auto renderList = std::make_shared<std::function<void()>>();
            *renderList = [items, selected, showAll, searchBox, rowsPanel, dlg, enableCb, dark, availRb, allRb]() mutable {
                SetAccentButton(availRb, !*showAll, dark);
                SetAccentButton(allRb, *showAll, dark);
                rowsPanel.Children().Clear();
                std::wstring q = ::AgentRedactor::RuleLowerAscii(searchBox.Text().c_str());
                int shown = 0;
                for (const auto& it : *items) {
                    std::wstring id = JStr(it, "id");
                    bool installed = it.value("installed", false);
                    std::wstring dispName = it.contains("i18n") ? I18nField(it, "name") : L"";
                    if (dispName.empty()) dispName = JStr(it, "name");
                    std::wstring dispDesc = it.contains("i18n") ? I18nField(it, "description") : L"";
                    if (dispDesc.empty()) dispDesc = JStr(it, "description");
                    std::wstring hay = ::AgentRedactor::RuleLowerAscii(dispName + L" " + dispDesc + L" " + JStr(it, "name"));
                    if (!q.empty() && hay.find(q) == std::wstring::npos) continue;
                    if (!*showAll && installed) continue;
                    ++shown;

                    Grid rowGrid;
                    auto cd0 = ColumnDefinition(); cd0.Width(GridLength{ 1, GridUnitType::Star }); rowGrid.ColumnDefinitions().Append(cd0);
                    auto cd1 = ColumnDefinition(); cd1.Width(GridLength{ 0, GridUnitType::Auto }); rowGrid.ColumnDefinitions().Append(cd1);
                    rowGrid.ColumnSpacing(8);

                    StackPanel labelPanel;
                    TextBlock title;
                    title.Text(dispName);
                    title.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
                    title.FontSize(14);
                    title.TextWrapping(TextWrapping::Wrap);
                    labelPanel.Children().Append(title);
                    TextBlock desc;
                    desc.Text(dispDesc);
                    desc.FontSize(12);
                    desc.Opacity(0.78);
                    desc.TextWrapping(TextWrapping::Wrap);
                    labelPanel.Children().Append(desc);
                    TextBlock metaLine;
                    metaLine.Text(LF(L"Rules_RuleCountFormat", { std::to_wstring(it.value("ruleCount", it.value("rules", nlohmann::json::array()).size())) }) +
                        (installed ? L"  |  " + LS(L"Rules_BuiltinAddedBadge") : L""));
                    metaLine.FontSize(11);
                    metaLine.Opacity(0.65);
                    labelPanel.Children().Append(metaLine);

                    CheckBox cb;
                    cb.Content(labelPanel);
                    cb.IsEnabled(!installed);
                    cb.IsChecked(selected->count(id) && (*selected)[id]);
                    cb.HorizontalAlignment(HorizontalAlignment::Stretch);
                    cb.HorizontalContentAlignment(HorizontalAlignment::Stretch);
                    cb.Foreground(BrushFrom(dark ? 240 : 26, dark ? 240 : 26, dark ? 240 : 26));
                    cb.Margin(ThicknessHelper::FromLengths(0, 4, 0, 6));
                    SetAutoId(cb, L"BuiltinAddCheck_" + id);
                    bool defEnabled = it.value("defaultEnabled", true);
                    cb.Click([selected, id, defEnabled, cb, enableCb, dlg](IInspectable const&, RoutedEventArgs const&) mutable {
                        bool on = cb.IsChecked().GetBoolean();
                        (*selected)[id] = on;
                        if (on) enableCb.IsChecked(defEnabled);
                        bool anyOn = false;
                        for (const auto& kv : *selected) if (kv.second) { anyOn = true; break; }
                        dlg.IsPrimaryButtonEnabled(anyOn);
                    });
                    Grid::SetColumn(cb, 0);
                    rowGrid.Children().Append(cb);

                    Button previewBtn;
                    previewBtn.Content(box_value(LF(L"Rules_RuleCountFormat", { std::to_wstring(it.value("rules", nlohmann::json::array()).size()) })));
                    previewBtn.Padding(ThicknessHelper::FromLengths(8, 3, 8, 3));
                    previewBtn.FontSize(12);
                    previewBtn.VerticalAlignment(VerticalAlignment::Top);
                    previewBtn.Margin(ThicknessHelper::FromLengths(0, 4, 0, 0));
                    SetAutoId(previewBtn, L"BuiltinPreviewToggle_" + id);
                    Grid::SetColumn(previewBtn, 1);
                    rowGrid.Children().Append(previewBtn);

                    Border cardBorder;
                    cardBorder.BorderBrush(BrushFrom(dark ? 64 : 220, dark ? 64 : 220, dark ? 64 : 220));
                    cardBorder.BorderThickness(ThicknessHelper::FromLengths(0, 0, 0, 1));
                    StackPanel outer;
                    outer.Children().Append(rowGrid);

                    cardBorder.Child(outer);
                    rowsPanel.Children().Append(cardBorder);

                    previewBtn.Click([outer, it](IInspectable const&, RoutedEventArgs const&) mutable {
                        bool hasExtra = outer.Children().Size() > 1;
                        if (hasExtra) {
                            outer.Children().RemoveAt(1);
                            return;
                        }
                        StackPanel rulesPanel;
                        rulesPanel.Margin(ThicknessHelper::FromLengths(24, 0, 4, 8));
                        if (it.contains("rules") && it["rules"].is_array()) {
                            for (const auto& r : it["rules"]) {
                                TextBlock tb;
                                std::wstring rname = r.contains("i18n") ? I18nField(r, "name") : L"";
                                if (rname.empty()) rname = JStr(r, "name");
                                tb.Text(rname.empty() ? JStr(r, "value") : (rname + L"  —  " + JStr(r, "value")));
                                tb.FontSize(11);
                                tb.FontFamily(Microsoft::UI::Xaml::Media::FontFamily(L"Consolas"));
                                tb.TextWrapping(TextWrapping::Wrap);
                                tb.Margin(ThicknessHelper::FromLengths(0, 2, 0, 2));
                                rulesPanel.Children().Append(tb);
                            }
                        }
                        outer.Children().Append(rulesPanel);
                    });
                }
                if (shown == 0) {
                    TextBlock emptyTb;
                    emptyTb.Text(LS(L"Rules_NoBuiltinPackagesToAdd"));
                    emptyTb.Margin(ThicknessHelper::FromLengths(4, 14, 4, 14));
                    emptyTb.TextWrapping(TextWrapping::Wrap);
                    emptyTb.Opacity(0.8);
                    rowsPanel.Children().Append(emptyTb);
                }
            };

            availRb.Click([showAll, renderList](IInspectable const&, RoutedEventArgs const&) mutable { *showAll = false; (*renderList)(); });
            allRb.Click([showAll, renderList](IInspectable const&, RoutedEventArgs const&) mutable { *showAll = true; (*renderList)(); });
            searchBox.TextChanged([renderList](IInspectable const&, TextChangedEventArgs const&) mutable { (*renderList)(); });

            (*renderList)();
            dlg.Content(root);
            lifetime->activeDialog_ = dlg;
            auto result = co_await dlg.ShowAsync();
            lifetime->activeDialog_ = nullptr;
            if (result != ContentDialogResult::Primary) co_return;

            nlohmann::json ids = nlohmann::json::array();
            for (const auto& kv : *selected) if (kv.second) ids.push_back(::AgentRedactor::Utils::WideToUtf8(kv.first));
            if (ids.empty()) co_return;
            std::wstring firstAdded = ::AgentRedactor::Utils::Utf8ToWide(ids[0].get<std::string>());
            nlohmann::json body = MakeBody({
                {"packageIds", ids},
                {"profileId", ::AgentRedactor::Utils::WideToUtf8(lifetime->profileId_)},
                {"enableOnProfile", enableCb.IsChecked().GetBoolean()}
            });
            nlohmann::json out;
            int status = 0;
            if (lifetime->ApiSend(L"POST", L"/builtin-packages/install", body, out, status)) {
                lifetime->selectedPackageId_ = firstAdded;
                lifetime->LoadPackages(true);
                lifetime->ShowStatus(LS(L"Rules_BuiltinPackagesAddedStatus"));
            } else {
                lifetime->ShowRuleErrorDialogAsync(LS(L"Dialog_Error_Title"), JStr(out, "message"));
            }
        } catch (...) {
            lifetime->activeDialog_ = nullptr;
        }
    }

    void RulesPage::LoadAllowlist()
    {
        if (profileId_.empty()) return;
        nlohmann::json out;
        if (!ApiGet(L"/profiles/" + profileId_ + L"/allowlist", out)) return;
        loadingUi_ = true;
        bool master = out.value("enabled", true);
        AllowMasterCheck().IsChecked(master);
        AllowOffStatusText().Visibility(master ? Visibility::Collapsed : Visibility::Visible);
        loadingUi_ = false;
        allowEntriesJson_ = out.value("entries", nlohmann::json::array());
        RenderAllowlistRows();
    }

    void RulesPage::UpdateAllowAddFormForType()
    {
        loadingUi_ = true;
        AllowTypeKeywordRadio().IsChecked(!allowIsRegex_);
        AllowTypeRegexRadio().IsChecked(allowIsRegex_);
        AllowNewCaseCheck().Content(box_value(allowIsRegex_ ? LS(L"Rules_IgnoreCaseLabel") : LS(L"Rules_CaseSensitiveLabel")));
        AllowNewWholeCheck().Visibility(allowIsRegex_ ? Visibility::Collapsed : Visibility::Visible);
        AllowNewValueBox().FlowDirection(allowIsRegex_ || !::AgentRedactor::IsCurrentLanguageRtl()
            ? FlowDirection::LeftToRight : FlowDirection::RightToLeft);
        if (allowIsRegex_) AllowNewValueBox().TextAlignment(TextAlignment::Left);
        loadingUi_ = false;
    }

    void RulesPage::RenderAllowlistRows()
    {
        AllowRowsPanel().Children().Clear();
        allowValueOrig_.clear();
        allowNameOrig_.clear();
        bool dark = IsDarkMode();

        for (const auto& e : allowEntriesJson_) {
            std::wstring eid = JStr(e, "id");
            std::wstring val = JStr(e, "value");
            std::wstring nm = JStr(e, "name");
            bool isKw = JStr(e, "type") == L"keyword";
            allowValueOrig_[eid] = val;
            allowNameOrig_[eid] = nm;

            Border card;
            card.CornerRadius(Microsoft::UI::Xaml::CornerRadius(6));
            card.Padding(ThicknessHelper::FromUniformLength(10));
            card.HorizontalAlignment(HorizontalAlignment::Stretch);
            card.Background(BrushFrom(dark ? 40 : 250, dark ? 40 : 250, dark ? 40 : 250));
            card.BorderBrush(BrushFrom(dark ? 65 : 225, dark ? 65 : 225, dark ? 65 : 225));
            card.BorderThickness(ThicknessHelper::FromUniformLength(1));

            Grid g;
            auto r0 = RowDefinition(); r0.Height(GridLength{ 0, GridUnitType::Auto }); g.RowDefinitions().Append(r0);
            auto r1 = RowDefinition(); r1.Height(GridLength{ 0, GridUnitType::Auto }); g.RowDefinitions().Append(r1);

            Grid topGrid;
            topGrid.ColumnSpacing(8);
            topGrid.VerticalAlignment(VerticalAlignment::Center);
            for (GridUnitType t : { GridUnitType::Auto, GridUnitType::Auto, GridUnitType::Star, GridUnitType::Auto, GridUnitType::Auto }) {
                auto cd = ColumnDefinition();
                cd.Width(GridLength{ t == GridUnitType::Star ? 1.0 : 0.0, t });
                topGrid.ColumnDefinitions().Append(cd);
            }

            CheckBox enCb;
            enCb.IsChecked(e.value("enabled", true));
            enCb.MinWidth(26);
            enCb.VerticalAlignment(VerticalAlignment::Center);
            SetAutoId(enCb, L"AllowEnabled_" + eid);
            enCb.Click([this, eid](IInspectable const& s, RoutedEventArgs const&) {
                auto cb = s.try_as<CheckBox>();
                if (!cb) return;
                AllowUpdateFlowAsync(eid, MakeBody({{"enabled", cb.IsChecked().GetBoolean()}}), false);
            });
            Grid::SetColumn(enCb, 0);
            topGrid.Children().Append(enCb);

            TextBlock typeTb;
            typeTb.Text(isKw ? LS(L"Rules_KeywordType") : LS(L"Rules_RegexType"));
            typeTb.MinWidth(54);
            typeTb.Opacity(0.75);
            typeTb.VerticalAlignment(VerticalAlignment::Center);
            Grid::SetColumn(typeTb, 1);
            topGrid.Children().Append(typeTb);

            TextBox nameBox;
            nameBox.HorizontalAlignment(HorizontalAlignment::Stretch);
            nameBox.MinWidth(80);
            nameBox.Margin(ThicknessHelper::FromUniformLength(0));
            nameBox.Text(nm);
            nameBox.PlaceholderText(LS(L"Allowlist_NotePlaceholder"));
            nameBox.MinHeight(28);
            SetAutoId(nameBox, L"AllowName_" + eid);
            ThemeTb(nameBox, dark);
            nameBox.LostFocus([this, eid, nameBox](IInspectable const&, RoutedEventArgs const&) {
                if (loadingUi_) return;
                std::wstring nv = nameBox.Text().c_str();
                if (allowNameOrig_[eid] == nv) return;
                AllowUpdateFlowAsync(eid, MakeBody({{"name", ::AgentRedactor::Utils::WideToUtf8(nv)}}), false);
            });
            Grid::SetColumn(nameBox, 2);
            topGrid.Children().Append(nameBox);

            StackPanel optionsPanel;
            optionsPanel.Orientation(Orientation::Horizontal);
            optionsPanel.Spacing(10);
            optionsPanel.VerticalAlignment(VerticalAlignment::Center);

            if (isKw) {
                Button caseBtn;
                bool cs = e.value("case_sensitive", false);
                caseBtn.Content(box_value(cs ? LS(L"Common_Yes") : LS(L"Common_No")));
                caseBtn.MinHeight(28);
                SetAutoId(caseBtn, L"AllowCase_" + eid);
                ToolTipService::SetToolTip(caseBtn, box_value(LS(L"Rules_CaseSensitiveLabel")));
                caseBtn.Click([this, eid, caseBtn](IInspectable const&, RoutedEventArgs const&) {
                    bool next = unbox_value<hstring>(caseBtn.Content()) != LS(L"Common_Yes");
                    AllowUpdateFlowAsync(eid, MakeBody({{"case_sensitive", next}}), true);
                });
                optionsPanel.Children().Append(caseBtn);

                CheckBox ww;
                ww.Content(box_value(LS(L"Rules_WholeWordLabel")));
                ww.IsChecked(e.value("whole_word", true));
                ww.VerticalAlignment(VerticalAlignment::Center);
                ww.Foreground(BrushFrom(dark ? 240 : 40, dark ? 240 : 40, dark ? 240 : 40));
                SetAutoId(ww, L"AllowWhole_" + eid);
                ww.Click([this, eid, ww](IInspectable const&, RoutedEventArgs const&) {
                    AllowUpdateFlowAsync(eid, MakeBody({{"whole_word", ww.IsChecked().GetBoolean()}}), true);
                });
                optionsPanel.Children().Append(ww);
            } else {
                CheckBox ic;
                ic.Content(box_value(LS(L"Rules_IgnoreCaseLabel")));
                ic.IsChecked(::AgentRedactor::RuleTrim(val).compare(0, 4, L"(?i)") == 0);
                ic.VerticalAlignment(VerticalAlignment::Center);
                ic.Foreground(BrushFrom(dark ? 240 : 40, dark ? 240 : 40, dark ? 240 : 40));
                SetAutoId(ic, L"AllowIgnoreCase_" + eid);
                ic.Click([this, eid, ic](IInspectable const&, RoutedEventArgs const&) {
                    bool on = ic.IsChecked().GetBoolean();
                    std::wstring cur = allowValueOrig_[eid];
                    std::wstring trimmed = ::AgentRedactor::RuleTrim(cur);
                    std::wstring bare = trimmed.compare(0, 4, L"(?i)") == 0 ? ::AgentRedactor::RuleTrim(trimmed.substr(4)) : trimmed;
                    std::wstring nextPat = on ? (std::wstring(L"(?i)") + bare) : bare;
                    AllowUpdateFlowAsync(eid, MakeBody({{"value", ::AgentRedactor::Utils::WideToUtf8(nextPat)}}), true);
                });
                optionsPanel.Children().Append(ic);
            }
            Grid::SetColumn(optionsPanel, 3);
            topGrid.Children().Append(optionsPanel);

            Button delBtn;
            delBtn.Content(box_value(L"\uE74D"));
            delBtn.FontFamily(Microsoft::UI::Xaml::Media::FontFamily(L"Segoe Fluent Icons"));
            delBtn.MinWidth(32); delBtn.MinHeight(28);
            SetAutoId(delBtn, L"AllowDelete_" + eid);
            delBtn.Click([this, eid](IInspectable const&, RoutedEventArgs const&) {
                AllowDeleteFlowAsync(eid);
            });
            Grid::SetColumn(delBtn, 4);
            topGrid.Children().Append(delBtn);

            Grid::SetRow(topGrid, 0);
            g.Children().Append(topGrid);

            TextBox valBox;
            valBox.HorizontalAlignment(HorizontalAlignment::Stretch);
            valBox.TextWrapping(TextWrapping::Wrap);
            valBox.Text(val);
            valBox.FontFamily(Microsoft::UI::Xaml::Media::FontFamily(L"Consolas"));
            valBox.FontSize(13);
            if (!isKw) {
                valBox.FlowDirection(FlowDirection::LeftToRight);
                valBox.TextAlignment(TextAlignment::Left);
            }
            valBox.Margin(ThicknessHelper::FromLengths(8, 8, 0, 0));
            SetAutoId(valBox, L"AllowValue_" + eid);
            ThemeTb(valBox, dark);
            valBox.LostFocus([this, eid, valBox](IInspectable const&, RoutedEventArgs const&) {
                if (loadingUi_) return;
                std::wstring nv = ::AgentRedactor::RuleTrim(valBox.Text().c_str());
                if (allowValueOrig_[eid] == nv) return;
                AllowUpdateFlowAsync(eid, MakeBody({{"value", ::AgentRedactor::Utils::WideToUtf8(nv)}}), false);
            });
            Grid::SetRow(valBox, 1);
            g.Children().Append(valBox);

            card.Child(g);
            AllowRowsPanel().Children().Append(card);
        }
    }

    winrt::fire_and_forget RulesPage::AllowAddFlowAsync()
    {
        auto lifetime = get_strong();
        std::wstring rawVal = lifetime->AllowNewValueBox().Text().c_str();
        if (::AgentRedactor::RuleTrim(rawVal).empty()) co_return;
        nlohmann::json body;
        if (lifetime->allowIsRegex_) {
            std::wstring v = rawVal;
            if (lifetime->AllowNewCaseCheck().IsChecked().GetBoolean() && v.compare(0, 4, L"(?i)") != 0) v = L"(?i)" + v;
            body = MakeBody({{"type", "regex"}, {"value", ::AgentRedactor::Utils::WideToUtf8(v)}});
        } else {
            body = MakeBody({
                {"type", "keyword"},
                {"value", ::AgentRedactor::Utils::WideToUtf8(rawVal)},
                {"case_sensitive", lifetime->AllowNewCaseCheck().IsChecked().GetBoolean()},
                {"whole_word", lifetime->AllowNewWholeCheck().IsChecked().GetBoolean()}
            });
        }
        std::wstring nm = lifetime->AllowNewNameBox().Text().c_str();
        if (!nm.empty()) body["name"] = ::AgentRedactor::Utils::WideToUtf8(nm);

        nlohmann::json out;
        int status = 0;
        bool ok = lifetime->ApiSend(L"POST", L"/profiles/" + lifetime->profileId_ + L"/allowlist", body, out, status);
        if (!ok && JStr(out, "error") == L"broad_allow_entry" && !lifetime->activeDialog_) {
            ContentDialog dlg;
            ::AgentRedactor::ApplyCurrentFlowDirection(dlg);
            dlg.XamlRoot(lifetime->XamlRoot());
            dlg.Title(box_value(LS(L"Allowlist_BroadTitle")));
            dlg.Content(box_value(LS(L"Allowlist_BroadMessage")));
            dlg.PrimaryButtonText(LS(L"Common_Yes"));
            dlg.CloseButtonText(LS(L"Dialog_CancelButton"));
            lifetime->activeDialog_ = dlg;
            auto res = co_await dlg.ShowAsync();
            lifetime->activeDialog_ = nullptr;
            if (res == ContentDialogResult::Primary) {
                body["confirmBroad"] = true;
                ok = lifetime->ApiSend(L"POST", L"/profiles/" + lifetime->profileId_ + L"/allowlist", body, out, status);
            }
        }
        if (ok) {
            lifetime->loadingUi_ = true;
            lifetime->AllowNewValueBox().Text(L"");
            lifetime->AllowNewNameBox().Text(L"");
            lifetime->loadingUi_ = false;
            lifetime->LoadAllowlist();
        } else if (!JStr(out, "message").empty()) {
            lifetime->ShowRuleErrorDialogAsync(LS(L"Dialog_ValidationError_Title"), JStr(out, "message"));
        }
    }

    winrt::fire_and_forget RulesPage::AllowUpdateFlowAsync(std::wstring entryId, nlohmann::json patch, bool updateUiAfter)
    {
        auto lifetime = get_strong();
        nlohmann::json out;
        int status = 0;
        std::wstring path = L"/profiles/" + lifetime->profileId_ + L"/allowlist/" + entryId;
        bool ok = lifetime->ApiSend(L"PUT", path, patch, out, status);
        if (!ok && JStr(out, "error") == L"broad_allow_entry" && !lifetime->activeDialog_) {
            ContentDialog dlg;
            ::AgentRedactor::ApplyCurrentFlowDirection(dlg);
            dlg.XamlRoot(lifetime->XamlRoot());
            dlg.Title(box_value(LS(L"Allowlist_BroadTitle")));
            dlg.Content(box_value(LS(L"Allowlist_BroadMessage")));
            dlg.PrimaryButtonText(LS(L"Common_Yes"));
            dlg.CloseButtonText(LS(L"Dialog_CancelButton"));
            lifetime->activeDialog_ = dlg;
            auto res = co_await dlg.ShowAsync();
            lifetime->activeDialog_ = nullptr;
            if (res == ContentDialogResult::Primary) {
                patch["confirmBroad"] = true;
                ok = lifetime->ApiSend(L"PUT", path, patch, out, status);
            } else {
                co_return;
            }
        }
        if (ok) {
            if (patch.contains("value")) {
                lifetime->allowValueOrig_[entryId] = JStr(out.value("entry", nlohmann::json::object()), "value");
            }
            if (patch.contains("name") && patch["name"].is_string()) {
                lifetime->allowNameOrig_[entryId] = ::AgentRedactor::Utils::Utf8ToWide(patch["name"].get<std::string>());
            }
            lifetime->LoadAllowlist();
        } else {
            lifetime->ShowRuleErrorDialogAsync(LS(L"Dialog_ValidationError_Title"), JStr(out, "message"));
            lifetime->LoadAllowlist();
        }
    }

    winrt::fire_and_forget RulesPage::AllowDeleteFlowAsync(std::wstring entryId)
    {
        auto lifetime = get_strong();
        nlohmann::json out;
        int status = 0;
        lifetime->ApiSend(L"DELETE", L"/profiles/" + lifetime->profileId_ + L"/allowlist/" + entryId, nlohmann::json::object(), out, status);
        lifetime->LoadAllowlist();
        co_return;
    }

    void RulesPage::ImportPackage_Click(IInspectable const&, RoutedEventArgs const&)
    {
        ImportFlowAsync();
    }

    void RulesPage::ExportPackage_Click(IInspectable const&, RoutedEventArgs const&)
    {
        ExportFlowAsync();
    }

    winrt::fire_and_forget RulesPage::ImportFlowAsync()
    {
        auto lifetime = get_strong();
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app || lifetime->profileId_.empty()) co_return;
        if (lifetime->activeDialog_) co_return;

        try {
            Windows::Storage::Pickers::FileOpenPicker picker;
            picker.FileTypeFilter().Append(L".json");
            picker.as<::IInitializeWithWindow>()->Initialize(app->MainWindow());
            auto file = co_await picker.PickSingleFileAsync();
            if (!file) co_return;

            auto textH = co_await Windows::Storage::FileIO::ReadTextAsync(file);
            nlohmann::json doc;
            try {
                doc = nlohmann::json::parse(::AgentRedactor::Utils::WideToUtf8(textH.c_str()));
            } catch (const std::exception& e) {
                lifetime->ShowRuleErrorDialogAsync(LS(L"Rules_InvalidPackageFileTitle"), ::AgentRedactor::Utils::Utf8ToWide(e.what()));
                co_return;
            }

            std::wstring pid = lifetime->profileId_;
            nlohmann::json dryBody = MakeBody({
                {"document", doc}, {"dryRun", true}, {"onConflict", "rename"}, {"enableOnProfileId", ::AgentRedactor::Utils::WideToUtf8(pid)}
            });
            nlohmann::json dryOut;
            int status = 0;
            if (!lifetime->ApiSend(L"POST", L"/packages/import", dryBody, dryOut, status)) {
                lifetime->ShowRuleErrorDialogAsync(LS(L"Rules_ImportFailedTitle"), FormatImportErrors(dryOut));
                co_return;
            }

            ContentDialog dlg;
            ::AgentRedactor::ApplyCurrentFlowDirection(dlg);
            dlg.XamlRoot(lifetime->XamlRoot());
            dlg.Title(box_value(LS(L"Rules_ImportDialogTitle")));
            dlg.PrimaryButtonText(LS(L"Rules_ImportButton"));
            dlg.CloseButtonText(LS(L"Dialog_CancelButton"));
            dlg.DefaultButton(ContentDialogButton::Primary);

            StackPanel sp;
            sp.Spacing(10);
            TextBlock summaryTb;
            std::wstring pkgName = JStr(dryOut, "packageName");
            int rc = dryOut.value("ruleCount", 0);
            summaryTb.Text(LF(L"Rules_ImportConfirmFormat", { pkgName, std::to_wstring(rc) }));
            summaryTb.TextWrapping(TextWrapping::Wrap);
            sp.Children().Append(summaryTb);

            std::string conflict = dryOut.value("conflict", std::string("none"));
            RadioButton renameRb, replaceRb;
            if (conflict == "custom") {
                renameRb.GroupName(L"ImportConflictChoice");
                replaceRb.GroupName(L"ImportConflictChoice");
                renameRb.IsChecked(true);
                renameRb.Content(box_value(LS(L"Rules_ImportAsNewOption")));
                SetAutoId(renameRb, L"ImportAsNewRadio");
                replaceRb.Content(box_value(LF(L"Rules_ImportReplaceOptionFormat", { JStr(dryOut, "existingName") })));
                SetAutoId(replaceRb, L"ImportReplaceRadio");
                sp.Children().Append(renameRb);
                sp.Children().Append(replaceRb);
            } else if (conflict == "builtin") {
                TextBlock noteTb;
                noteTb.Text(LS(L"Rules_ImportBuiltinNote"));
                noteTb.TextWrapping(TextWrapping::Wrap);
                noteTb.FontSize(12);
                noteTb.Opacity(0.8);
                sp.Children().Append(noteTb);
            }

            CheckBox enableCb;
            enableCb.IsChecked(true);
            enableCb.Content(box_value(LF(L"Rules_ImportEnableCheckboxFormat", { lifetime->SelectedProfileAlias() })));
            SetAutoId(enableCb, L"ImportEnableForProfileCheck");
            sp.Children().Append(enableCb);

            dlg.Content(sp);
            lifetime->activeDialog_ = dlg;
            auto result = co_await dlg.ShowAsync();
            lifetime->activeDialog_ = nullptr;
            if (result != ContentDialogResult::Primary) co_return;

            std::string chosen = "rename";
            if (conflict == "custom" && replaceRb.IsChecked().GetBoolean()) chosen = "replace";
            nlohmann::json body = MakeBody({
                {"document", doc},
                {"onConflict", chosen},
                {"enableOnProfileId", ::AgentRedactor::Utils::WideToUtf8(pid)},
                {"enableOnProfile", enableCb.IsChecked().GetBoolean()}
            });
            nlohmann::json out;
            int status2 = 0;
            if (lifetime->ApiSend(L"POST", L"/packages/import", body, out, status2)) {
                std::wstring newId = JStr(out.value("package", nlohmann::json::object()), "id");
                if (out.value("status", std::string()) == "skipped") {
                    lifetime->ShowStatus(L"Skipped");
                } else {
                    lifetime->selectedPackageId_ = newId;
                    lifetime->rulesSubTab_ = 0;
                    lifetime->UpdateSubTabVisibility();
                }
                lifetime->LoadPackages(true);
            } else {
                lifetime->ShowRuleErrorDialogAsync(LS(L"Rules_ImportFailedTitle"), FormatImportErrors(out));
            }
        } catch (const winrt::hresult_error& e) {
            lifetime->activeDialog_ = nullptr;
            lifetime->ShowRuleErrorDialogAsync(LS(L"Rules_ImportFailedTitle"), e.message().c_str());
        } catch (...) {
            lifetime->activeDialog_ = nullptr;
        }
    }

    winrt::fire_and_forget RulesPage::ExportFlowAsync()
    {
        auto lifetime = get_strong();
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app || lifetime->selectedPackageId_.empty()) co_return;
        try {
            nlohmann::json exported;
            if (!lifetime->ApiGet(L"/packages/" + lifetime->selectedPackageId_ + L"/export", exported)) {
                lifetime->ShowRuleErrorDialogAsync(LS(L"Dialog_Error_Title"), L"");
                co_return;
            }
            Windows::Storage::Pickers::FileSavePicker picker;
            picker.FileTypeChoices().Insert(
                hstring(L"Agent Redactor rule package (*.json)"),
                single_threaded_vector<hstring>({ hstring(L".json") })
            );
            std::wstring defaultName = SanitizeFileStem(lifetime->PackageDisplayNameForId(lifetime->selectedPackageId_)) + L".arpkg.json";
            picker.SuggestedFileName(defaultName);
            picker.as<::IInitializeWithWindow>()->Initialize(app->MainWindow());

            auto file = co_await picker.PickSaveFileAsync();
            if (!file) co_return;
            co_await Windows::Storage::FileIO::WriteTextAsync(file, hstring(::AgentRedactor::Utils::Utf8ToWide(exported.dump(2))));
            lifetime->ShowStatus(LF(L"Rules_ExportSavedFormat", { std::wstring(file.Name().c_str()) }));
        } catch (const winrt::hresult_error& e) {
            lifetime->ShowRuleErrorDialogAsync(LS(L"Dialog_Error_Title"), e.message().c_str());
        }
    }

} // namespace winrt::AgentRedactor::implementation
