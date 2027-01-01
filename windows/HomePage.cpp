#include "pch.h"
#include "HomePage.h"
#include "HomePage.xaml.g.hpp"
#include "SettingsPage.h"
#include "AppState.h"
#include "SupportReportDialog.h"
#include "localization.h"
#include "api_key_profile.h"
#include "constants.h"
#include "utils.h"
#include "http_server.h"
#include "rule_core.h"
#include <winhttp.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <regex>
#include <array>
#include <wil/cppwinrt_helpers.h>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Input;
using namespace Microsoft::UI::Xaml::Media;
using namespace Microsoft::UI::Xaml::Automation;

namespace {

void ThemeContentDialogLocal(ContentDialog const& dialog, bool dark)
{
    auto bg = dark ? Windows::UI::ColorHelper::FromArgb(255, 30, 30, 30) : Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255);
    auto fg = dark ? Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255) : Windows::UI::ColorHelper::FromArgb(255, 26, 26, 26);
    auto border = dark ? Windows::UI::ColorHelper::FromArgb(255, 68, 68, 68) : Windows::UI::ColorHelper::FromArgb(255, 224, 224, 224);
    dialog.Background(SolidColorBrush(bg));
    dialog.Foreground(SolidColorBrush(fg));
    dialog.BorderBrush(SolidColorBrush(border));
}

void ApplyTextControlResources(Microsoft::UI::Xaml::FrameworkElement const& el, bool dark)
{
    auto bg = SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, dark ? 24 : 255, dark ? 24 : 255, dark ? 24 : 255));
    auto fg = SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, dark ? 245 : 26, dark ? 245 : 26, dark ? 245 : 26));
    auto border = SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, dark ? 95 : 190, dark ? 95 : 190, dark ? 95 : 190));
    auto accentBorder = SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, dark ? 80 : 0, dark ? 150 : 120, dark ? 220 : 215));
    auto res = el.Resources();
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

void ThemeTextBoxLocal(TextBox const& box, bool dark)
{
    box.Background(SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, dark ? 24 : 255, dark ? 24 : 255, dark ? 24 : 255)));
    box.Foreground(SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, dark ? 245 : 26, dark ? 245 : 26, dark ? 245 : 26)));
    ApplyTextControlResources(box, dark);
}

void ThemePasswordBoxLocal(PasswordBox const& box, bool dark)
{
    box.Background(SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, dark ? 24 : 255, dark ? 24 : 255, dark ? 24 : 255)));
    box.Foreground(SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, dark ? 245 : 26, dark ? 245 : 26, dark ? 245 : 26)));
    ApplyTextControlResources(box, dark);
}

nlohmann::json MakeBody(std::initializer_list<std::pair<const std::string, nlohmann::json>> kv) {
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [k, v] : kv) j[k] = v;
    return j;
}

} // namespace



namespace winrt::AgentRedactor::implementation
{
    HomePage::HomePage()
    {
        InitializeComponent();
        ::AgentRedactor::ApplyCurrentFlowDirection(*this);

        SaveProfileBtn().Click({ this, &HomePage::SaveProfile_Click });
        DiscardProxyBtn().Click({ this, &HomePage::DiscardProxy_Click });
        DiscardPromptBtn().Click({ this, &HomePage::DiscardPrompt_Click });
        ShowKeyCheck().Click({ this, &HomePage::ShowKey_Toggled });

        UseOpenAISwitch().Toggled([this](IInspectable const&, RoutedEventArgs const&) {
            if (loadingProfileForm_ || currentProfileId_.empty()) return;
            SaveAiFieldsFromToggles();
        });
        ConfidenceThresholdBox().LostFocus([this](IInspectable const&, RoutedEventArgs const&) {
            Confidence_Commit();
        });
        ConfidenceThresholdBox().KeyDown([this](IInspectable const&, KeyRoutedEventArgs const& e) {
            if (e.Key() == Windows::System::VirtualKey::Enter) Confidence_Commit();
        });

        CopyUrlBtn().Click([this](IInspectable const&, RoutedEventArgs const&) {
            auto port = PortBox().Text();
            std::wstring url = L"http://localhost:" + std::wstring(port.c_str()) + L"/";
            Windows::ApplicationModel::DataTransfer::DataPackage dataPackage;
            dataPackage.SetText(url);
            Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(dataPackage);
        });

        AddProfileBtn().Click({ this, &HomePage::AddProfile_Click });
        RemoveProfileBtn().Click({ this, &HomePage::RemoveProfile_Click });
        ReportProblemBtn().Click({ this, &HomePage::ReportProblem_Click });
        ClearStatisticsBtn().Click({ this, &HomePage::ClearStatisticsBtn_Click });
        ClearMatchesBtn().Click({ this, &HomePage::ClearMatchesBtn_Click });
        SettingsBtn().Click({ this, &HomePage::Settings_Click });
        ProxyTabBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { SelectTopTab(0); });
        RulesTabBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { SelectTopTab(1); });
        AIDetectionTabBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { SelectTopTab(2); });
        TestTabBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { SelectTopTab(3); });
        ActivityTabBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { SelectTopTab(4); });

        ProfileList().SelectionChanged({ this, &HomePage::ProfileList_SelectionChanged });
        PromptEnableCheck().Click({ this, &HomePage::PromptEnable_Click });
        PromptTextBox().TextChanged({ this, &HomePage::PromptTextBox_TextChanged });
        PromptSaveBtn().Click({ this, &HomePage::PromptSave_Click });
        PromptResetBtn().Click({ this, &HomePage::PromptReset_Click });

        QuickStartToggleBtn().Click([this](IInspectable const&, RoutedEventArgs const&) {
            ApplyQuickStartExpanded(!quickStartExpanded_, true);
        });

        PortBox().BeforeTextChanging([this](IInspectable const&, TextBoxBeforeTextChangingEventArgs const& e) {
            for (wchar_t c : e.NewText()) {
                if (c < L'0' || c > L'9') { e.Cancel(true); return; }
            }
        });
        PortBox().TextChanged([this](IInspectable const&, TextChangedEventArgs const&) {
            if (!loadingProfileForm_) RecomputeFormDirty();
            UpdateProxyStatus();
        });
        ProfileNameBox().TextChanged([this](IInspectable const&, TextChangedEventArgs const&) {
            if (!loadingProfileForm_) RecomputeFormDirty();
        });
        UrlBox().TextChanged([this](IInspectable const&, TextChangedEventArgs const&) {
            if (!loadingProfileForm_) RecomputeFormDirty();
        });
        ApiKeyBox().PasswordChanged([this](IInspectable const&, RoutedEventArgs const&) {
            if (!loadingProfileForm_) RecomputeFormDirty();
        });

        TestModeRulesBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { testMode_ = 0; ClearTestResults(); UpdateTestModeUi(); });
        TestModeModelBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { testMode_ = 1; ClearTestResults(); UpdateTestModeUi(); });
        TestModeAllBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { testMode_ = 2; ClearTestResults(); UpdateTestModeUi(); });
        TestRunBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { RunTestPreview(); });
        TestClearBtn().Click([this](IInspectable const&, RoutedEventArgs const&) { TestInputBox().Text(L""); ClearTestResults(); });
        TestCopyBtn().Click([this](IInspectable const&, RoutedEventArgs const&) {
            Windows::ApplicationModel::DataTransfer::DataPackage data;
            data.SetText(TestOutputBox().Text());
            Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(data);
        });

        SettingsInnerFrame().Navigate(xaml_typename<AgentRedactor::SettingsPage>());
        settingsNavigated_ = true;

        Loaded({ this, &HomePage::OnLoaded });
        ApplyTheme();
        LocalizeStaticUI();
        SelectTopTab(0);
    }

    void HomePage::SelectTopTab(int index)
    {
        activeTab_ = index;
        PanelProxy().Visibility(index == 0 ? Visibility::Visible : Visibility::Collapsed);
        PanelRules().Visibility(index == 1 ? Visibility::Visible : Visibility::Collapsed);
        PanelAI().Visibility(index == 2 ? Visibility::Visible : Visibility::Collapsed);
        PanelTest().Visibility(index == 3 ? Visibility::Visible : Visibility::Collapsed);
        PanelActivity().Visibility(index == 4 ? Visibility::Visible : Visibility::Collapsed);
        PanelSettings().Visibility(index == 5 ? Visibility::Visible : Visibility::Collapsed);
        UpdateTopTabVisuals();
        if (index == 1) {
            RulesTabView().SetProfileId(hstring(currentProfileId_));
            RulesTabView().RefreshFromEngine();
        }
        if (index == 3) {
            UpdateTestScopeText();
            UpdateTestModeUi();
        }
        if (index == 5 && settingsNavigated_) {
            if (auto sp = SettingsInnerFrame().Content().try_as<winrt::AgentRedactor::SettingsPage>()) {
                winrt::get_self<winrt::AgentRedactor::implementation::SettingsPage>(sp)->LoadSettings();
            }
        }
    }

    void HomePage::UpdateTestModeUi()
    {
        bool dark = IsDarkMode();
        auto normalBg = dark ? Windows::UI::ColorHelper::FromArgb(255, 42, 42, 42) : Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255);
        auto selBg = dark ? Windows::UI::ColorHelper::FromArgb(255, 60, 95, 150) : Windows::UI::ColorHelper::FromArgb(255, 210, 228, 255);
        auto fg = dark ? Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255) : Windows::UI::ColorHelper::FromArgb(255, 26, 26, 26);
        auto border = dark ? Windows::UI::ColorHelper::FromArgb(255, 80, 80, 80) : Windows::UI::ColorHelper::FromArgb(255, 210, 210, 210);
        auto selBorder = Windows::UI::ColorHelper::FromArgb(255, 60, 120, 215);

        const std::array<std::pair<Button, int>, 3> modes = {{
            { TestModeRulesBtn(), 0 }, { TestModeModelBtn(), 1 }, { TestModeAllBtn(), 2 }
        }};
        for (const auto& [btn, idx] : modes) {
            bool sel = (testMode_ == idx);
            btn.Background(SolidColorBrush(sel ? selBg : normalBg));
            btn.Foreground(SolidColorBrush(fg));
            btn.BorderBrush(SolidColorBrush(sel ? selBorder : border));
            btn.BorderThickness(ThicknessHelper::FromUniformLength(1));
            btn.HorizontalContentAlignment(HorizontalAlignment::Center);
        }
    }

    void HomePage::UpdateTestScopeText()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app || currentProfileId_.empty()) return;
        auto opt = app->Settings()->GetProfileById(currentProfileId_);
        std::wstring alias = (opt && !opt->alias.empty()) ? opt->alias : ::AgentRedactor::LocString(L"Profile_Unnamed");
        TestScopeText().Text(::AgentRedactor::LocFormat(L"Rules_ScopeFormat", { alias }));
    }

    void HomePage::ClearTestResults()
    {
        TestOutputBox().Text(L"");
        TestSummaryText().Text(L"");
    }

    void HomePage::RunTestPreview()
    {
        if (currentProfileId_.empty()) return;
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app || !app->Engine()) return;
        nlohmann::json body = MakeBody({
            {"text", ::AgentRedactor::Utils::WideToUtf8(std::wstring(TestInputBox().Text().c_str()))},
            {"includeRules", testMode_ != 1},
            {"includeAiModel", testMode_ != 0}
        });
        nlohmann::json out;
        int status = 0;
        if (!app->Engine()->Call(L"POST", L"/profiles/" + currentProfileId_ + L"/test-redaction", &body, out, status)) {
            std::wstring msg;
            auto it = out.find("message");
            if (it != out.end() && it->is_string()) msg = ::AgentRedactor::Utils::Utf8ToWide(it->get<std::string>());
            TestSummaryText().Text(hstring(msg));
            return;
        }
        TestOutputBox().Text(hstring(::AgentRedactor::Utils::Utf8ToWide(out.value("redactedText", std::string()))));
        auto strField = [](const nlohmann::json& obj, const char* key) -> std::wstring {
            auto it = obj.find(key);
            return (it != obj.end() && it->is_string()) ? ::AgentRedactor::Utils::Utf8ToWide(it->get<std::string>()) : L"";
        };
        nlohmann::json reds = out.value("redactions", nlohmann::json::array());
        nlohmann::json als = out.value("allowlisted", nlohmann::json::array());
        std::wstring summary = ::AgentRedactor::LocString(L"Test_RedactedHeader") + L" (" + std::to_wstring(reds.size()) + L"):\n";
        for (const auto& item : reds) {
            summary += L"  " + strField(item, "label") + L"  <-  " + strField(item, "matchedText");
            std::wstring rn = strField(item, "ruleName");
            std::wstring pt = strField(item, "piiType");
            if (!rn.empty()) summary += L"  (" + rn + L")";
            else if (!pt.empty()) summary += L"  (" + pt + L")";
            summary += L"\n";
        }
        summary += L"\n" + ::AgentRedactor::LocString(L"Test_AllowlistedHeader") + L" (" + std::to_wstring(als.size()) + L"):\n";
        for (const auto& am : als) {
            summary += L"  " + strField(am, "text");
            std::wstring en = strField(am, "entryName");
            if (!en.empty()) summary += L"  (" + en + L")";
            summary += L"\n";
        }
        TestSummaryText().Text(hstring(summary));
    }

    void HomePage::Settings_Click(IInspectable const&, RoutedEventArgs const&)
    {
        SelectTopTab(5);
    }

    void HomePage::UpdateTopTabVisuals()
    {
        bool dark = IsDarkMode();
        auto normalBg = dark ? Windows::UI::ColorHelper::FromArgb(255, 42, 42, 42) : Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255);
        auto selBg = dark ? Windows::UI::ColorHelper::FromArgb(255, 60, 95, 150) : Windows::UI::ColorHelper::FromArgb(255, 210, 228, 255);
        auto fg = dark ? Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255) : Windows::UI::ColorHelper::FromArgb(255, 26, 26, 26);
        auto border = dark ? Windows::UI::ColorHelper::FromArgb(255, 70, 70, 70) : Windows::UI::ColorHelper::FromArgb(255, 220, 220, 220);

        auto styleBtn = [&](Button const& b, bool sel) {
            b.Background(SolidColorBrush(sel ? selBg : normalBg));
            b.BorderBrush(SolidColorBrush(sel ? Windows::UI::ColorHelper::FromArgb(255, 60, 120, 215) : border));
            b.BorderThickness(ThicknessHelper::FromUniformLength(sel ? 2 : 1));
            b.Foreground(SolidColorBrush(fg));
        };
        styleBtn(ProxyTabBtn(), activeTab_ == 0);
        styleBtn(RulesTabBtn(), activeTab_ == 1);
        styleBtn(AIDetectionTabBtn(), activeTab_ == 2);
        styleBtn(TestTabBtn(), activeTab_ == 3);
        styleBtn(ActivityTabBtn(), activeTab_ == 4);
        styleBtn(SettingsBtn(), activeTab_ == 5);
        ReportProblemBtn().Background(SolidColorBrush(normalBg));
        ReportProblemBtn().BorderBrush(SolidColorBrush(border));
        ReportProblemBtn().Foreground(SolidColorBrush(fg));
    }

    void HomePage::ApplyTheme()
    {
        bool dark = IsDarkMode();
        isDarkMode_ = dark;
        auto sidebarBg = dark ? Windows::UI::ColorHelper::FromArgb(255, 43, 43, 43) : Windows::UI::ColorHelper::FromArgb(255, 243, 243, 243);
        auto cardBg = dark ? Windows::UI::ColorHelper::FromArgb(255, 30, 30, 30) : Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255);
        auto cardBorder = dark ? Windows::UI::ColorHelper::FromArgb(255, 68, 68, 68) : Windows::UI::ColorHelper::FromArgb(255, 224, 224, 224);
        auto pageBg = dark ? Windows::UI::ColorHelper::FromArgb(255, 26, 26, 26) : Windows::UI::ColorHelper::FromArgb(255, 245, 245, 245);
        auto checkBrush = dark ? SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255)) : SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 26, 26, 26));

        RootGrid().Background(SolidColorBrush(pageBg));
        TopTabBarGrid().Background(SolidColorBrush(pageBg));
        TopTabBarGrid().BorderBrush(SolidColorBrush(cardBorder));
        LeftPanel().Background(SolidColorBrush(sidebarBg));
        ProfilesHeader().Foreground(checkBrush);

        for (auto& b : { ProfileCardBorder(), QuickStartBorder(), PromptCardBorder(), SecurityCardBorder(), StatusCardBorder(), MatchesCardBorder(), TestCardBorder() }) {
            b.Background(SolidColorBrush(cardBg));
            b.BorderBrush(SolidColorBrush(cardBorder));
        }
        ThemeTextBoxLocal(TestInputBox(), dark);
        ThemeTextBoxLocal(TestOutputBox(), dark);
        ShowKeyCheck().Foreground(checkBrush);
        PromptEnableCheck().Foreground(checkBrush);

        ThemeTextBoxLocal(ProfileNameBox(), dark);
        ThemeTextBoxLocal(PortBox(), dark);
        ThemeTextBoxLocal(UrlBox(), dark);
        ThemePasswordBoxLocal(ApiKeyBox(), dark);
        ThemeTextBoxLocal(ConfidenceThresholdBox(), dark);
        ThemeTextBoxLocal(PromptTextBox(), dark);
        ProxyTabText().Foreground(checkBrush);
        RulesTabText().Foreground(checkBrush);
        AIDetectionTabText().Foreground(checkBrush);
        TestTabText().Foreground(checkBrush);
        ActivityTabText().Foreground(checkBrush);
        TestScopeText().Foreground(checkBrush);
        TestSummaryText().Foreground(checkBrush);

        for (auto& cb : piiCheckBoxes_) cb.Foreground(checkBrush);
        UpdateTopTabVisuals();
        UpdateTestModeUi();
            }

    void HomePage::OnColorValuesChanged(Windows::UI::ViewManagement::UISettings const&, Windows::Foundation::IInspectable const&)
    {
        DispatcherQueue().TryEnqueue([this]() { ApplyTheme(); });
    }

    void HomePage::OnNavigatedTo(Navigation::NavigationEventArgs const&)
    {
        colorValuesChangedToken_ = uiSettings_.ColorValuesChanged({ this, &HomePage::OnColorValuesChanged });
    }

    void HomePage::OnNavigatedFrom(Navigation::NavigationEventArgs const&)
    {
        uiSettings_.ColorValuesChanged(colorValuesChangedToken_);
        auto app = ::AgentRedactor::AppState::Instance();
        if (app) app->SetOnStatsUpdated(nullptr);
    }

    void HomePage::OnLoaded(IInspectable const&, RoutedEventArgs const&)
    {
        LoadData();
        auto app = ::AgentRedactor::AppState::Instance();
        if (app) {
            app->SetOnStatsUpdated([this]() {
                DispatcherQueue().TryEnqueue([this]() {
                    auto app = ::AgentRedactor::AppState::Instance();
                    nlohmann::json snap;
                    unsigned long long revision = 0;
                    if (app && app->GetSettingsSnapshot(snap)) revision = snap.value("profilesRevision", 0ULL);
                    if (revision != profilesRevisionShown_) {
                        profilesRevisionShown_ = revision;
                        RefreshProfilesFromEngine();
                        return;
                    }
                    UpdateStats();
                    LoadMatchesList();
                });
            });
        }
    }

    void HomePage::LoadData()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        std::wstring prevId = currentProfileId_;
        profiles_ = app->Settings()->GetProfiles();
        if (profiles_.empty()) {
            ::AgentRedactor::ApiKeyProfile defaultProfile(::AgentRedactor::LocString(L"Profile_DefaultName"));
            int port = ::AgentRedactor::FindAvailablePort(8080, {});
            defaultProfile.port = (port > 0) ? port : 8080;
            bool seeded = app->Settings()->AddProfile(defaultProfile);
            profiles_ = app->Settings()->GetProfiles();
            if (seeded && !profiles_.empty()) currentProfileId_ = defaultProfile.id;
            else currentProfileId_ = profiles_.empty() ? L"" : profiles_[0].id;
        } else {
            bool keep = false;
            for (const auto& p : profiles_) if (p.id == prevId) keep = true;
            currentProfileId_ = keep ? prevId : profiles_[0].id;
        }

        if (!quickStartLoaded_) {
            quickStartLoaded_ = true;
            int sc = 0;
            nlohmann::json s;
            if (app->Engine()->Call(L"GET", L"/settings", nullptr, s, sc) && s.contains("ui") && s["ui"].is_object()) {
                quickStartExpanded_ = s["ui"].value("quickstart_expanded", true);
            }
        }

        ApplyTheme();
        ApplyQuickStartExpanded(quickStartExpanded_, false);
        LoadProfileList();
        LoadProfileForm();
        LoadPIIGrid();
        UpdateStats();
        LoadMatchesList();
        RulesTabView().SetProfileId(hstring(currentProfileId_));
        SelectTopTab(0);
    }

    void HomePage::LoadProfileList()
    {
        auto list = ProfileList();
        loadingProfileList_ = true;
        list.Items().Clear();
        for (const auto& p : profiles_) {
            auto item = TextBlock();
            item.Text(p.alias.empty() ? ::AgentRedactor::LocString(L"Profile_Unnamed") : p.alias);
            list.Items().Append(item);
        }
        for (uint32_t i = 0; i < profiles_.size(); ++i) {
            if (profiles_[i].id == currentProfileId_) { list.SelectedIndex(i); break; }
        }
        loadingProfileList_ = false;
    }

    void HomePage::ApplyQuickStartExpanded(bool expanded, bool persist)
    {
        quickStartExpanded_ = expanded;
        QuickStartContentPanel().Visibility(expanded ? Visibility::Visible : Visibility::Collapsed);
        QuickStartToggleBtn().Content(box_value(expanded ? L"\u25BC" : (::AgentRedactor::IsCurrentLanguageRtl() ? L"\u25C0" : L"\u25B6")));
        if (persist) {
            auto app = ::AgentRedactor::AppState::Instance();
            if (app) {
                nlohmann::json out;
                int status = 0;
                auto body = MakeBody({{"quickstart_expanded", expanded}});
                app->Engine()->Call(L"PUT", L"/settings/ui", &body, out, status);
            }
        }
    }

    void HomePage::LoadProfileForm()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        auto opt = app->Settings()->GetProfileById(currentProfileId_);
        if (!opt) return;
        auto& p = *opt;
        loadingProfileForm_ = true;
        formDirty_ = false;
        loadedAlias_ = p.alias;
        loadedPort_ = std::to_wstring(p.port);
        loadedUrl_ = p.upstreamUrl;
        ProfileNameBox().Text(p.alias);
        PortBox().Text(std::to_wstring(p.port));
        UrlBox().Text(p.upstreamUrl);
        std::wstring apiKey = app->Settings()->GetProfileApiKey(currentProfileId_);
        if (apiKey.empty()) apiKey = p.apiKey;
        programmaticApiKey_ = apiKey;
        ApiKeyBox().Password(apiKey);

        bool switching = formProfileId_ != currentProfileId_;
        formProfileId_ = currentProfileId_;
        if (switching) ClearTestResults();
        bool wasShown = switching ? false : ShowKeyCheck().IsChecked().GetBoolean();
        ApiKeyBox().PasswordRevealMode(wasShown ? PasswordRevealMode::Visible : PasswordRevealMode::Hidden);
        ShowKeyCheck().IsChecked(wasShown);

        UseOpenAISwitch().IsOn(p.useOpenAIModel);
        ConfidenceThresholdBox().Text(::AgentRedactor::Utils::FormatLocalizedFloat(p.piiConfidenceThreshold, 2));
        UpdateProxyStatus();
        loadingProfileForm_ = false;
        LoadPromptFromProfile(true);
        UpdateDirtyIndicators();
        UpdateTestScopeText();
    }

    void HomePage::LoadPIIGrid()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        auto opt = app->Settings()->GetProfileById(currentProfileId_);
        if (!opt) return;
        auto& enabledTypes = opt->enabledPIITypes;

        auto grid = PiiGrid();
        grid.Children().Clear();
        piiCheckBoxes_.clear();

        int col = 0, row = 0;
        auto checkBrush = isDarkMode_ ? SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255))
                                      : SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 26, 26, 26));
        for (const auto& type : ::AgentRedactor::DEFAULT_PII_TYPES) {
            auto cb = CheckBox();
            cb.Content(box_value(::AgentRedactor::LocString(L"PII_Type_" + type)));
            cb.Foreground(checkBrush);
            bool checked = std::find(enabledTypes.begin(), enabledTypes.end(), type) != enabledTypes.end();
            cb.IsChecked(checked);
            cb.Click([this](IInspectable const&, RoutedEventArgs const&) { SaveAiFieldsFromToggles(); });
            AutomationProperties::SetAutomationId(cb, winrt::hstring(L"PiiCheckBox_" + type));
            Grid::SetColumn(cb, col);
            Grid::SetRow(cb, row);
            grid.Children().Append(cb);
            piiCheckBoxes_.push_back(cb);
            col++;
            if (col == 4) { col = 0; ++row; }
        }
        while (grid.RowDefinitions().Size() <= static_cast<uint32_t>(row)) {
            auto rd = RowDefinition();
            rd.Height(GridLength{ 0, GridUnitType::Auto });
            grid.RowDefinitions().Append(rd);
        }
    }

    bool HomePage::SaveAiFieldsFromToggles()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app || currentProfileId_.empty()) return false;
        float conf = static_cast<float>(::AgentRedactor::Utils::ParseLocalizedFloat(ConfidenceThresholdBox().Text().c_str()));
        if (conf < 0.0f || conf > 1.0f) {
            ShowPortErrorAsync(::AgentRedactor::LocString(L"Validation_ConfidenceRange"));
            return false;
        }
        nlohmann::json types = nlohmann::json::array();
        for (uint32_t i = 0; i < piiCheckBoxes_.size() && i < ::AgentRedactor::DEFAULT_PII_TYPES.size(); ++i) {
            if (piiCheckBoxes_[i].IsChecked().GetBoolean()) {
                types.push_back(::AgentRedactor::Utils::WideToUtf8(::AgentRedactor::DEFAULT_PII_TYPES[i]));
            }
        }
        nlohmann::json body = MakeBody({
            {"useOpenAIModel", UseOpenAISwitch().IsOn()},
            {"piiConfidenceThreshold", conf},
            {"enabledPIITypes", types}
        });
        nlohmann::json out;
        int status = 0;
        bool ok = app->Engine()->Call(L"PUT", L"/profiles/" + currentProfileId_ + L"/ai", &body, out, status);
        if (!ok) {
            ShowErrorAsync(::AgentRedactor::LocString(L"Error_SaveProfileFailed"));
            LoadPIIGrid();
            auto opt = app->Settings()->GetProfileById(currentProfileId_);
            if (opt) {
                loadingProfileForm_ = true;
                UseOpenAISwitch().IsOn(opt->useOpenAIModel);
                ConfidenceThresholdBox().Text(::AgentRedactor::Utils::FormatLocalizedFloat(opt->piiConfidenceThreshold, 2));
                loadingProfileForm_ = false;
            }
            return false;
        }
        SyncCachedProfiles();
        return true;
    }

    void HomePage::Confidence_Commit()
    {
        if (loadingProfileForm_) return;
        SaveAiFieldsFromToggles();
    }

    void HomePage::LoadMatchesList(bool force)
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        auto list = MatchesList();
        auto matches = app->Proxy()->GetSessionMatches(currentProfileId_);
        std::wstring fingerprint;
        for (const auto& m : matches) fingerprint += m.timestamp + L"|" + m.type + L"|" + m.detail + L"|" + m.matchedText + L"\n";
        if (!force && matchesLoaded_ && fingerprint == matchesFingerprint_) return;
        matchesFingerprint_ = std::move(fingerprint);
        matchesLoaded_ = true;

        list.Items().Clear();
        if (matches.empty()) {
            list.Items().Append(box_value(::AgentRedactor::LocString(L"HomePage_SessionRedactions_Empty")));
            return;
        }
        for (auto it = matches.rbegin(); it != matches.rend(); ++it) {
            std::wstring type = it->type;
            if (type == L"PII") type = ::AgentRedactor::LocString(L"MatchType_PII");
            else if (type == L"Regex") type = ::AgentRedactor::LocString(L"MatchType_Regex");
            else if (type == L"Keyword") type = ::AgentRedactor::LocString(L"MatchType_Keyword");
            std::wstring line = L"[" + it->timestamp + L"] " + type;
            if (!it->detail.empty()) line += L" (" + it->detail + L")";
            line += L": " + it->matchedText;
            list.Items().Append(box_value(line));
        }
    }

    void HomePage::UpdateStats()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        auto opt = app->Settings()->GetProfileById(currentProfileId_);
        if (!opt) return;
        auto& s = opt->stats;
        std::wstring txt = ::AgentRedactor::LocString(L"Stats_Requests") + L": " + std::to_wstring(s.totalRequests)
            + L"  |  " + ::AgentRedactor::LocString(L"Stats_PII") + L": " + std::to_wstring(s.totalPIIDetected)
            + L"  |  " + ::AgentRedactor::LocString(L"Stats_Regex") + L": " + std::to_wstring(s.totalRegexMatches)
            + L"  |  " + ::AgentRedactor::LocString(L"Stats_Keywords") + L": " + std::to_wstring(s.totalKeywordMatches);
        StatsBlock().Text(txt);
        UpdateProxyStatus();
    }

    void HomePage::UpdateProxyStatus()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        int port = _wtoi(PortBox().Text().c_str());
        if (port < 1024 || port > 65535) { ProxyStatusBlock().Text(L""); return; }
        std::wstring otherProfileName;
        for (const auto& other : profiles_) {
            if (other.id != currentProfileId_ && other.port == port) { otherProfileName = other.alias; break; }
        }
        auto statusBlock = ProxyStatusBlock();
        if (!otherProfileName.empty()) {
            statusBlock.Text(::AgentRedactor::LocFormat(L"HomePage_ProxyStatus_PortUsedByProfile", { std::to_wstring(port), otherProfileName }));
            statusBlock.Foreground(SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 220, 53, 69)));
        } else {
            bool running = app->IsProxyRunning(port);
            bool available = ::AgentRedactor::IsPortAvailable(port);
            if (running || available) {
                statusBlock.Text(::AgentRedactor::LocFormat(L"HomePage_ProxyStatus_PortAvailable", { std::to_wstring(port) }));
                statusBlock.Foreground(SolidColorBrush(isDarkMode_ ? Windows::UI::ColorHelper::FromArgb(255, 100, 255, 100) : Windows::UI::ColorHelper::FromArgb(255, 0, 150, 0)));
            } else {
                statusBlock.Text(::AgentRedactor::LocFormat(L"HomePage_ProxyStatus_PortInUse", { std::to_wstring(port) }));
                statusBlock.Foreground(SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 220, 53, 69)));
            }
        }
    }

    void HomePage::ClearMatchesBtn_Click(IInspectable const&, RoutedEventArgs const&)
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        app->Proxy()->ClearSessionMatches(currentProfileId_);
        LoadMatchesList(true);
    }

    void HomePage::ClearStatisticsBtn_Click(IInspectable const&, RoutedEventArgs const&)
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app || currentProfileId_.empty()) return;
        int sc = 0;
        nlohmann::json out;
        app->Engine()->Call(L"POST", L"/profiles/" + currentProfileId_ + L"/clear-stats", nullptr, out, sc);
        SyncCachedProfiles();
        UpdateStats();
    }

    void HomePage::ShowKey_Toggled(IInspectable const&, RoutedEventArgs const&)
    {
        bool show = ShowKeyCheck().IsChecked().GetBoolean();
        ApiKeyBox().PasswordRevealMode(show ? PasswordRevealMode::Visible : PasswordRevealMode::Hidden);
    }

    void HomePage::UpdateDirtyIndicators()
    {
        bool dirty = formDirty_ || promptDirty_;
        ProxyDirtyDot().Visibility(dirty ? Visibility::Visible : Visibility::Collapsed);
        DiscardProxyBtn().IsEnabled(formDirty_);
        DiscardPromptBtn().IsEnabled(promptDirty_);
    }

    bool HomePage::SaveProxyConnectionFromUi()
    {
        lastSaveWriteFailed_ = false;
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return false;
        auto opt = app->Settings()->GetProfileById(currentProfileId_);
        if (!opt) { lastSaveWriteFailed_ = true; return false; }

        std::wstring alias = ::AgentRedactor::Utils::Trim(ProfileNameBox().Text().c_str());
        int port = _wtoi(PortBox().Text().c_str());
        if (port < 1024 || port > 65535) {
            ShowPortErrorAsync(::AgentRedactor::LocString(L"Validation_PortRange"));
            return false;
        }
        for (const auto& other : profiles_) {
            if (other.id != currentProfileId_ && other.port == port) {
                ShowPortErrorAsync(::AgentRedactor::LocFormat(L"Validation_PortUsed", { std::to_wstring(port), other.alias }));
                return false;
            }
        }
        std::wstring url = ::AgentRedactor::Utils::Trim(UrlBox().Text().c_str());
        std::wstring lowerUrl = ::AgentRedactor::Utils::ToLower(url);
        if (url.empty()) { ShowPortErrorAsync(::AgentRedactor::LocString(L"Validation_UrlEmpty")); return false; }
        if (!::AgentRedactor::Utils::StartsWith(lowerUrl, L"http://") && !::AgentRedactor::Utils::StartsWith(lowerUrl, L"https://")) {
            ShowPortErrorAsync(::AgentRedactor::LocString(L"Validation_UrlProtocol"));
            return false;
        }
        std::wstring urlHost;
        URL_COMPONENTS urlComp = { sizeof(URL_COMPONENTS) };
        urlComp.dwSchemeLength = (DWORD)-1;
        urlComp.dwHostNameLength = (DWORD)-1;
        urlComp.dwUrlPathLength = (DWORD)-1;
        urlComp.dwExtraInfoLength = (DWORD)-1;
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &urlComp) || !urlComp.lpszHostName || urlComp.dwHostNameLength == 0) {
            ShowPortErrorAsync(::AgentRedactor::LocString(L"Validation_UrlInvalid"));
            return false;
        }
        urlHost.assign(urlComp.lpszHostName, urlComp.dwHostNameLength);
        if (::AgentRedactor::Utils::StartsWith(lowerUrl, L"http://") &&
            urlHost != L"localhost" && urlHost != L"127.0.0.1" && urlHost != L"[::1]") {
            ShowHttpWarningAsync();
        }
        std::wstring apiKey = ::AgentRedactor::Utils::Trim(ApiKeyBox().Password().c_str());
        nlohmann::json body = MakeBody({
            {"alias", ::AgentRedactor::Utils::WideToUtf8(alias)},
            {"port", port},
            {"upstreamUrl", ::AgentRedactor::Utils::WideToUtf8(url)},
            {"apiKey", ::AgentRedactor::Utils::WideToUtf8(apiKey)}
        });
        nlohmann::json out;
        int status = 0;
        if (!app->Engine()->Call(L"PUT", L"/profiles/" + currentProfileId_ + L"/connection", &body, out, status)) {
            std::wstring msg = (out.contains("message") && out["message"].is_string())
                ? ::AgentRedactor::Utils::Utf8ToWide(out["message"].get<std::string>()) : L"";
            if (!msg.empty()) ShowPortErrorAsync(msg);
            lastSaveWriteFailed_ = true;
            return false;
        }
        formDirty_ = false;
        loadedAlias_ = alias;
        loadedPort_ = std::to_wstring(port);
        loadedUrl_ = url;
        programmaticApiKey_ = apiKey;
        SyncCachedProfiles();
        LoadProfileList();
        UpdateProxyStatus();
        UpdateDirtyIndicators();
        return true;
    }

    void HomePage::SaveProfile_Click(IInspectable const&, RoutedEventArgs const&)
    {
        if (!SaveProxyConnectionFromUi() && lastSaveWriteFailed_) {
            ShowErrorAsync(::AgentRedactor::LocString(L"Error_SaveProfileFailed"));
        }
    }

    void HomePage::DiscardProxy_Click(IInspectable const&, RoutedEventArgs const&)
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        formDirty_ = false;
        LoadProfileForm();
        UpdateDirtyIndicators();
    }

    void HomePage::DiscardPrompt_Click(IInspectable const&, RoutedEventArgs const&)
    {
        promptDirty_ = false;
        LoadPromptFromProfile(true);
        UpdateDirtyIndicators();
    }

    void HomePage::SaveDirtyDiscardResetLocal() {}

    void HomePage::LoadPromptFromProfile(bool force)
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app || currentProfileId_.empty()) return;
        if (!force && promptDirty_) return;
        auto opt = app->Settings()->GetProfileById(currentProfileId_);
        if (!opt) return;
        loadingPrompt_ = true;
        PromptEnableCheck().IsChecked(opt->promptEnabled);
        PromptTextBox().Text(opt->EffectivePrompt());
        loadedPrompt_ = std::wstring(PromptTextBox().Text().c_str());
        PromptErrorText().Visibility(Visibility::Collapsed);
        loadingPrompt_ = false;
        promptDirty_ = false;
        UpdateDirtyIndicators();
    }

    void HomePage::PromptEnable_Click(IInspectable const&, RoutedEventArgs const&)
    {
        if (loadingPrompt_) return;
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app || currentProfileId_.empty()) return;
        bool on = PromptEnableCheck().IsChecked().GetBoolean();
        nlohmann::json out;
        int status = 0;
        auto body = MakeBody({{"promptEnabled", on}});
        if (!app->Engine()->Call(L"PUT", L"/profiles/" + currentProfileId_ + L"/prompt", &body, out, status)) {
            PromptErrorText().Text(::AgentRedactor::LocString(L"Prompt_SaveError/Text"));
            PromptErrorText().Visibility(Visibility::Visible);
            loadingPrompt_ = true;
            PromptEnableCheck().IsChecked(!on);
            loadingPrompt_ = false;
            return;
        }
        SyncCachedProfiles();
    }

    void HomePage::RecomputeFormDirty()
    {
        if (loadingProfileForm_) return;
        std::wstring alias = ProfileNameBox().Text().c_str();
        std::wstring port = PortBox().Text().c_str();
        std::wstring url = UrlBox().Text().c_str();
        std::wstring key = ApiKeyBox().Password().c_str();
        formDirty_ = (alias != loadedAlias_) || (port != loadedPort_)
            || (url != loadedUrl_) || (key != programmaticApiKey_);
        UpdateDirtyIndicators();
    }

    void HomePage::PromptTextBox_TextChanged(IInspectable const&, TextChangedEventArgs const&)
    {
        if (loadingPrompt_) return;
        promptDirty_ = (std::wstring(PromptTextBox().Text().c_str()) != loadedPrompt_);
        UpdateDirtyIndicators();
    }

    bool HomePage::SavePromptFromUi()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app || currentProfileId_.empty()) return false;
        std::wstring text = PromptTextBox().Text().c_str();
        if (::AgentRedactor::Utils::Trim(text).empty()) {
            PromptErrorText().Text(::AgentRedactor::LocString(L"Prompt_EmptyError/Text"));
            PromptErrorText().Visibility(Visibility::Visible);
            return false;
        }
        nlohmann::json body = MakeBody({{"promptCustom", ::AgentRedactor::Utils::WideToUtf8(text)}});
        nlohmann::json out;
        int status = 0;
        if (!app->Engine()->Call(L"PUT", L"/profiles/" + currentProfileId_ + L"/prompt", &body, out, status)) {
            PromptErrorText().Text(::AgentRedactor::LocString(L"Prompt_SaveError/Text"));
            PromptErrorText().Visibility(Visibility::Visible);
            return false;
        }
        promptDirty_ = false;
        loadedPrompt_ = std::wstring(PromptTextBox().Text().c_str());
        PromptErrorText().Visibility(Visibility::Collapsed);
        SyncCachedProfiles();
        UpdateDirtyIndicators();
        return true;
    }

    void HomePage::PromptSave_Click(IInspectable const&, RoutedEventArgs const&)
    {
        SavePromptFromUi();
    }

    void HomePage::PromptReset_Click(IInspectable const&, RoutedEventArgs const&)
    {
        if (!activeDialog_) ShowResetPromptConfirmationAsync();
    }

    winrt::fire_and_forget HomePage::ShowResetPromptConfirmationAsync()
    {
        auto lifetime = get_strong();
        try {
            ContentDialog dialog;
            ::AgentRedactor::ApplyCurrentFlowDirection(dialog);
            dialog.XamlRoot(lifetime->XamlRoot());
            ThemeContentDialogLocal(dialog, lifetime->IsDarkMode());
            dialog.Title(box_value(::AgentRedactor::LocString(L"Prompt_ResetTitle/Text")));
            dialog.Content(box_value(::AgentRedactor::LocString(L"Prompt_ResetMessage/Text")));
            dialog.PrimaryButtonText(::AgentRedactor::LocString(L"Prompt_ResetToDefault"));
            dialog.CloseButtonText(::AgentRedactor::LocString(L"Dialog_CancelButton"));
            dialog.DefaultButton(ContentDialogButton::Close);

            lifetime->activeDialog_ = dialog;
            auto result = co_await dialog.ShowAsync();
            lifetime->activeDialog_ = nullptr;
            if (result != ContentDialogResult::Primary) co_return;

            auto app = ::AgentRedactor::AppState::Instance();
            if (!app || lifetime->currentProfileId_.empty()) co_return;
            nlohmann::json body = MakeBody({{"promptCustom", ""}});
            nlohmann::json out;
            int status = 0;
            if (app->Engine()->Call(L"PUT", L"/profiles/" + lifetime->currentProfileId_ + L"/prompt", &body, out, status)) {
                lifetime->promptDirty_ = false;
                lifetime->LoadPromptFromProfile(true);
                lifetime->SyncCachedProfiles();
            } else {
                lifetime->PromptErrorText().Text(::AgentRedactor::LocString(L"Prompt_SaveError/Text"));
                lifetime->PromptErrorText().Visibility(Visibility::Visible);
            }
        } catch (...) {
            lifetime->activeDialog_ = nullptr;
        }
    }

    std::wstring HomePage::ValidateRegex(const std::wstring& pattern)
    {
        ::AgentRedactor::PackRule r;
        r.type = L"regex";
        r.value = pattern;
        std::string err;
        if (!::AgentRedactor::ValidatePackRuleFields(r, err, true)) return ::AgentRedactor::Utils::Utf8ToWide(err);
        return L"";
    }

    void HomePage::LocalizeStaticUI()
    {
        ::AgentRedactor::ApplyCurrentFlowDirection(*this);
        ::AgentRedactor::ApplyCurrentFlowDirection(TopTabBarGrid());
        ::AgentRedactor::ApplyCurrentFlowDirection(LeftPanel());
        ::AgentRedactor::ApplyCurrentFlowDirection(ContentHostGrid());
        ProfilesHeader().Text(::AgentRedactor::LocString(L"HomePage_ProfilesHeader/Text"));
        AddProfileBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_AddButton/Content")));
        RemoveProfileBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_RemoveButton/Content")));
        ReportProblemBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"SupportReport_Button/Content")));
        ProxyTabText().Text(::AgentRedactor::LocString(L"Tab_Proxy"));
        RulesTabText().Text(::AgentRedactor::LocString(L"Tab_Rules"));
        AIDetectionTabText().Text(::AgentRedactor::LocString(L"Tab_AIDetection"));
        TestTabText().Text(::AgentRedactor::LocString(L"Tab_Test"));
        ActivityTabText().Text(::AgentRedactor::LocString(L"Tab_Activity"));
        QuickStartTitle().Text(::AgentRedactor::LocString(L"HomePage_QuickStart_Title/Text"));
        QuickStartStep1().Text(::AgentRedactor::LocString(L"HomePage_QuickStart_Step1/Text"));
        QuickStartStep2().Text(::AgentRedactor::LocString(L"HomePage_QuickStart_Step2/Text"));
        QuickStartStep3().Text(::AgentRedactor::LocString(L"HomePage_QuickStart_Step3/Text"));
        ApiProxyTitle().Text(::AgentRedactor::LocString(L"HomePage_ApiProxy_Title/Text"));
        ProfileNameLabel().Text(::AgentRedactor::LocString(L"HomePage_ProfileName_Label/Text"));
        ProfileNameBox().PlaceholderText(::AgentRedactor::LocString(L"HomePage_ProfileName_Placeholder/PlaceholderText"));
        LocalUrlLabel().Text(::AgentRedactor::LocString(L"HomePage_LocalUrl_Label/Text"));
        CopyUrlBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_CopyButton/Content")));
        LocalUrlHint().Text(::AgentRedactor::LocString(L"HomePage_LocalUrl_Hint/Text"));
        ForwardToLabel().Text(::AgentRedactor::LocString(L"HomePage_ForwardTo_Label/Text"));
        UrlBox().PlaceholderText(::AgentRedactor::LocString(L"HomePage_ForwardTo_Placeholder/PlaceholderText"));
        ForwardToHint().Text(::AgentRedactor::LocString(L"HomePage_ForwardTo_Hint/Text"));
        ApiKeyLabel().Text(::AgentRedactor::LocString(L"HomePage_ApiKey_Label/Text"));
        ShowKeyCheck().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_ShowKeyCheck/Content")));
        SaveProfileBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_SaveAllSettingsButton/Content")));
        DiscardProxyBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"Common_Discard")));
        DiscardPromptBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"Common_Discard")));

        DetectionTitle().Text(::AgentRedactor::LocString(L"HomePage_Detection_Title/Text"));
        DetectionDescription().Text(::AgentRedactor::LocString(L"HomePage_Detection_Description/Text"));
        DetectionSlowWarning().Text(::AgentRedactor::LocString(L"HomePage_Detection_SlowWarning/Text"));
        DetectionConfidenceLabel().Text(::AgentRedactor::LocString(L"HomePage_Detection_ConfidenceLabel/Text"));
        StatisticsTitle().Text(::AgentRedactor::LocString(L"HomePage_Statistics_Title/Text"));
        ClearStatisticsBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_Statistics_ClearButton/Content")));
        SessionRedactionsTitle().Text(::AgentRedactor::LocString(L"HomePage_SessionRedactions_Title/Text"));
        ClearMatchesBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_SessionRedactions_ClearButton/Content")));
        SessionRedactionsDescription().Text(::AgentRedactor::LocString(L"HomePage_SessionRedactions_Description/Text"));
        SettingsBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"SettingsPage_Title/Text")));
        TestModeRulesBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"Test_ModeRules")));
        TestModeModelBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"Test_ModeModel")));
        TestModeAllBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"Test_ModeAll")));
        TestRunBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"Test_RunButton")));
        TestCopyBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_CopyButton/Content")));
        TestClearBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_Statistics_ClearButton/Content")));
        TestInputBox().PlaceholderText(::AgentRedactor::LocString(L"Test_InputPlaceholder"));
        TestOutputBox().PlaceholderText(::AgentRedactor::LocString(L"Test_OutputPlaceholder"));
        UpdateTestScopeText();
        UpdateTestModeUi();
        PromptTitle().Text(::AgentRedactor::LocString(L"Prompt_Title/Text"));
        PromptEnableCheck().Content(winrt::box_value(::AgentRedactor::LocString(L"Prompt_EnableCheck/Content")));
        PromptHint().Text(::AgentRedactor::LocString(L"Prompt_Hint/Text"));
        PromptSaveBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"Prompt_SaveButton/Content")));
        PromptResetBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"Prompt_ResetToDefault")));

        if (!currentProfileId_.empty()) {
            for (uint32_t i = 0; i < piiCheckBoxes_.size() && i < ::AgentRedactor::DEFAULT_PII_TYPES.size(); ++i) {
                piiCheckBoxes_[i].Content(box_value(::AgentRedactor::LocString(L"PII_Type_" + ::AgentRedactor::DEFAULT_PII_TYPES[i])));
            }
            LoadMatchesList(true);
        }
        UpdateTopTabVisuals();
        ::AgentRedactor::ApplyCurrentFlowDirection(RulesTabView());
        RulesTabView().LocalizeStaticUI();
        if (settingsNavigated_) {
            ::AgentRedactor::ApplyCurrentFlowDirection(SettingsInnerFrame());
            if (auto sp = SettingsInnerFrame().Content().try_as<winrt::AgentRedactor::SettingsPage>()) {
                ::AgentRedactor::ApplyCurrentFlowDirection(sp);
                winrt::get_self<winrt::AgentRedactor::implementation::SettingsPage>(sp)->LocalizeStaticUI();
            }
        }
    }

    void HomePage::ProfileList_SelectionChanged(IInspectable const&, Controls::SelectionChangedEventArgs const&)
    {
        if (loadingProfileList_) return;
        auto idx = ProfileList().SelectedIndex();
        if (idx < 0 || idx >= static_cast<int>(profiles_.size())) return;
        auto newId = profiles_[idx].id;
        if (newId == currentProfileId_) return;
        if (formDirty_ || promptDirty_) {
            LoadProfileList();
            SwitchProfileConfirmedOrDirect(newId);
        } else {
            SwitchProfileConfirmedOrDirect(newId);
        }
    }

    void HomePage::SwitchProfileConfirmedOrDirect(std::wstring newId)
    {
        if (formDirty_ || promptDirty_) {
            ConfirmSwitchProfileAsync(newId);
            return;
        }
        currentProfileId_ = newId;
        matchesLoaded_ = false;
        LoadProfileList();
        LoadProfileForm();
        LoadPIIGrid();
        UpdateStats();
        LoadMatchesList(true);
        RulesTabView().SetProfileId(hstring(currentProfileId_));
        UpdateDirtyIndicators();
    }

    winrt::fire_and_forget HomePage::ConfirmSwitchProfileAsync(std::wstring newId)
    {
        auto lifetime = get_strong();
        if (lifetime->activeDialog_) co_return;
        try {
            ContentDialog dlg;
            ::AgentRedactor::ApplyCurrentFlowDirection(dlg);
            dlg.XamlRoot(lifetime->XamlRoot());
            ThemeContentDialogLocal(dlg, lifetime->IsDarkMode());
            dlg.Title(box_value(::AgentRedactor::LocString(L"Profile_UnsavedChangesTitle")));
            dlg.Content(box_value(::AgentRedactor::LocString(L"Profile_UnsavedChangesMessage")));
            dlg.PrimaryButtonText(::AgentRedactor::LocString(L"Common_Save"));
            dlg.SecondaryButtonText(::AgentRedactor::LocString(L"Common_Discard"));
            dlg.CloseButtonText(::AgentRedactor::LocString(L"Dialog_CancelButton"));
            dlg.DefaultButton(ContentDialogButton::Primary);

            lifetime->activeDialog_ = dlg;
            auto result = co_await dlg.ShowAsync();
            lifetime->activeDialog_ = nullptr;
            if (result == ContentDialogResult::None) {
                lifetime->LoadProfileList();
                co_return;
            }
            if (result == ContentDialogResult::Primary) {
                if (lifetime->formDirty_ && !lifetime->SaveProxyConnectionFromUi()) co_return;
                if (lifetime->promptDirty_ && !lifetime->SavePromptFromUi()) co_return;
            }
            // Secondary (Discard) or saved: proceed to switch.
            lifetime->formDirty_ = false;
            lifetime->promptDirty_ = false;
            lifetime->currentProfileId_ = newId;
            lifetime->matchesLoaded_ = false;
            lifetime->LoadProfileList();
            lifetime->LoadProfileForm();
            lifetime->LoadPIIGrid();
            lifetime->UpdateStats();
            lifetime->LoadMatchesList(true);
            lifetime->RulesTabView().SetProfileId(hstring(lifetime->currentProfileId_));
            lifetime->UpdateDirtyIndicators();
        } catch (...) {
            lifetime->activeDialog_ = nullptr;
        }
    }

    void HomePage::ReportProblem_Click(IInspectable const&, RoutedEventArgs const&)
    {
        ShowSupportReportAsync();
    }

    winrt::fire_and_forget HomePage::ShowSupportReportAsync()
    {
        auto lifetime = get_strong();
        if (lifetime->activeDialog_) co_return;
        co_await wil::resume_foreground(lifetime->DispatcherQueue());
        try {
            auto report = std::make_shared<::AgentRedactor::SupportReportDialog>();
            auto dialog = report->Dialog();
            dialog.XamlRoot(lifetime->XamlRoot());
            lifetime->activeDialog_ = dialog;
            co_await dialog.ShowAsync();
            lifetime->activeDialog_ = nullptr;
        } catch (...) {
            lifetime->activeDialog_ = nullptr;
        }
    }

    void HomePage::AddProfile_Click(IInspectable const&, RoutedEventArgs const&)
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        ::AgentRedactor::ApiKeyProfile newProfile(::AgentRedactor::LocString(L"Profile_NewName"));
        std::vector<int> existingPorts;
        for (const auto& p : profiles_) existingPorts.push_back(p.port);
        int availablePort = ::AgentRedactor::FindAvailablePort(8080, existingPorts);
        newProfile.port = (availablePort > 0) ? availablePort : 8080;
        app->Settings()->AddProfile(newProfile);
        formDirty_ = false;
        promptDirty_ = false;
        profiles_ = app->Settings()->GetProfiles();
        currentProfileId_ = newProfile.id;
        LoadProfileList();
        LoadProfileForm();
        LoadPIIGrid();
        UpdateStats();
        RulesTabView().SetProfileId(hstring(currentProfileId_));
    }

    void HomePage::RemoveProfile_Click(IInspectable const&, RoutedEventArgs const&)
    {
        if (profiles_.size() <= 1) return;
        ShowRemoveProfileConfirmationAsync();
    }

    winrt::fire_and_forget HomePage::ShowRemoveProfileConfirmationAsync()
    {
        auto lifetime = get_strong();
        try {
            ContentDialog dialog;
            ::AgentRedactor::ApplyCurrentFlowDirection(dialog);
            dialog.XamlRoot(lifetime->XamlRoot());
            ThemeContentDialogLocal(dialog, lifetime->IsDarkMode());
            dialog.Title(box_value(::AgentRedactor::LocString(L"Dialog_RemoveProfile_Title")));
            dialog.Content(box_value(::AgentRedactor::LocString(L"Dialog_RemoveProfile_Message")));
            dialog.PrimaryButtonText(::AgentRedactor::LocString(L"Dialog_RemoveButton"));
            dialog.CloseButtonText(::AgentRedactor::LocString(L"Dialog_CancelButton"));
            dialog.DefaultButton(ContentDialogButton::Close);

            lifetime->activeDialog_ = dialog;
            auto result = co_await dialog.ShowAsync();
            lifetime->activeDialog_ = nullptr;
            if (result != ContentDialogResult::Primary) co_return;

            auto app = ::AgentRedactor::AppState::Instance();
            if (!app) co_return;
            app->Settings()->RemoveProfile(lifetime->currentProfileId_);
            lifetime->profiles_ = app->Settings()->GetProfiles();
            if (lifetime->profiles_.empty()) co_return;
            lifetime->currentProfileId_ = lifetime->profiles_[0].id;
            lifetime->formDirty_ = false;
            lifetime->promptDirty_ = false;
            lifetime->LoadProfileList();
            lifetime->LoadProfileForm();
            lifetime->LoadPIIGrid();
            lifetime->UpdateStats();
            lifetime->RulesTabView().SetProfileId(hstring(lifetime->currentProfileId_));
        } catch (...) {
            lifetime->activeDialog_ = nullptr;
        }
    }

    bool HomePage::ProfilesMatch(const std::vector<::AgentRedactor::ApiKeyProfile>& fresh) const
    {
        bool same = fresh.size() == profiles_.size();
        if (same) {
            for (size_t i = 0; i < fresh.size() && same; ++i) {
                const auto& f = fresh[i];
                const auto& o = profiles_[i];
                same = f.id == o.id && f.alias == o.alias && f.port == o.port
                    && f.upstreamUrl == o.upstreamUrl && f.apiKey == o.apiKey
                    && f.useOpenAIModel == o.useOpenAIModel
                    && f.enabledPIITypes == o.enabledPIITypes
                    && f.piiConfidenceThreshold == o.piiConfidenceThreshold
                    && f.promptEnabled == o.promptEnabled
                    && f.promptCustom == o.promptCustom;
            }
        }
        return same;
    }

    void HomePage::SyncCachedProfiles()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        profiles_ = app->Settings()->GetProfiles();
        nlohmann::json snap;
        if (app->GetSettingsSnapshot(snap)) profilesRevisionShown_ = snap.value("profilesRevision", 0ULL);
    }

    void HomePage::RefreshProfilesFromEngine()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        if (formDirty_ || promptDirty_) return;
        auto fresh = app->Settings()->GetProfiles();
        if (ProfilesMatch(fresh)) {
            RefreshSelectedProfileApiKey();
            UpdateStats();
            return;
        }
        std::wstring prevId = currentProfileId_;
        profiles_ = std::move(fresh);
        bool keep = false;
        for (const auto& p : profiles_) if (p.id == prevId) keep = true;
        currentProfileId_ = keep ? prevId : (profiles_.empty() ? L"" : profiles_[0].id);
        bool profChanged = (currentProfileId_ != prevId);
        LoadProfileList();
        LoadProfileForm();
        LoadPIIGrid();
        UpdateStats();
        LoadMatchesList();
        if (profChanged) RulesTabView().SetProfileId(hstring(currentProfileId_));
    }

    void HomePage::RefreshSelectedProfileApiKey()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app || loadingProfileForm_ || formDirty_ || currentProfileId_.empty()) return;
        std::wstring apiKey = app->Settings()->GetProfileApiKey(currentProfileId_);
        if (apiKey.empty()) {
            auto opt = app->Settings()->GetProfileById(currentProfileId_);
            if (!opt) return;
            apiKey = opt->apiKey;
        }
        if (apiKey == ApiKeyBox().Password().c_str()) return;
        programmaticApiKey_ = apiKey;
        loadingProfileForm_ = true;
        bool wasShown = ShowKeyCheck().IsChecked().GetBoolean();
        ApiKeyBox().Password(apiKey);
        ApiKeyBox().PasswordRevealMode(wasShown ? PasswordRevealMode::Visible : PasswordRevealMode::Hidden);
        loadingProfileForm_ = false;
    }

    void HomePage::RefreshFromEngine()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        auto fresh = app->Settings()->GetProfiles();
        if (fresh.empty() && profiles_.empty()) {
            LoadData();
        } else if (!ProfilesMatch(fresh) && !formDirty_ && !promptDirty_) {
            std::wstring prevId = currentProfileId_;
            profiles_ = std::move(fresh);
            bool keep = false;
            for (const auto& p : profiles_) if (p.id == prevId) keep = true;
            currentProfileId_ = keep ? prevId : (profiles_.empty() ? L"" : profiles_[0].id);
            LoadProfileList();
            LoadProfileForm();
            LoadPIIGrid();
            UpdateStats();
            LoadMatchesList();
            if (currentProfileId_ != prevId) RulesTabView().SetProfileId(hstring(currentProfileId_));
        } else {
            RefreshSelectedProfileApiKey();
            UpdateStats();
        }
        UpdateDirtyIndicators();
    }

    bool HomePage::IsDarkMode() const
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

    winrt::fire_and_forget HomePage::ShowErrorAsync(std::wstring message)
    {
        auto lifetime = get_strong();
        if (lifetime->activeDialog_) co_return;
        ContentDialog dialog;
        ::AgentRedactor::ApplyCurrentFlowDirection(dialog);
        dialog.XamlRoot(lifetime->XamlRoot());
        ThemeContentDialogLocal(dialog, lifetime->IsDarkMode());
        dialog.Title(box_value(::AgentRedactor::LocString(L"Dialog_Error_Title")));
        dialog.Content(box_value(message));
        dialog.CloseButtonText(::AgentRedactor::LocString(L"Dialog_OKButton"));
        lifetime->activeDialog_ = dialog;
        co_await dialog.ShowAsync();
        lifetime->activeDialog_ = nullptr;
    }

    winrt::fire_and_forget HomePage::ShowPortErrorAsync(std::wstring message)
    {
        auto lifetime = get_strong();
        if (lifetime->activeDialog_) co_return;
        ContentDialog dialog;
        ::AgentRedactor::ApplyCurrentFlowDirection(dialog);
        dialog.XamlRoot(lifetime->XamlRoot());
        ThemeContentDialogLocal(dialog, lifetime->IsDarkMode());
        dialog.Title(box_value(::AgentRedactor::LocString(L"Dialog_ValidationError_Title")));
        dialog.Content(box_value(message));
        dialog.CloseButtonText(::AgentRedactor::LocString(L"Dialog_OKButton"));
        lifetime->activeDialog_ = dialog;
        co_await dialog.ShowAsync();
        lifetime->activeDialog_ = nullptr;
    }

    winrt::fire_and_forget HomePage::ShowHttpWarningAsync()
    {
        auto lifetime = get_strong();
        if (lifetime->activeDialog_) co_return;
        ContentDialog dialog;
        ::AgentRedactor::ApplyCurrentFlowDirection(dialog);
        dialog.XamlRoot(lifetime->XamlRoot());
        ThemeContentDialogLocal(dialog, lifetime->IsDarkMode());
        dialog.Title(box_value(::AgentRedactor::LocString(L"Dialog_SecurityWarning_Title")));
        dialog.Content(box_value(::AgentRedactor::LocString(L"Dialog_HttpWarning_Message")));
        dialog.CloseButtonText(::AgentRedactor::LocString(L"Dialog_OKButton"));
        lifetime->activeDialog_ = dialog;
        co_await dialog.ShowAsync();
        lifetime->activeDialog_ = nullptr;
    }

}
