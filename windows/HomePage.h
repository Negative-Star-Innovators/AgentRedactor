#pragma once
#include "HomePage.g.h"
#include "HomePage.xaml.g.h"
#include "api_key_profile.h"
#include <winrt/Windows.UI.ViewManagement.h>

namespace winrt::AgentRedactor::implementation
{
    struct HomePage : HomePageT<HomePage>
    {
        HomePage();
        void OnNavigatedTo(Microsoft::UI::Xaml::Navigation::NavigationEventArgs const& e);
        void OnNavigatedFrom(Microsoft::UI::Xaml::Navigation::NavigationEventArgs const& e);
        void OnLoaded(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void ClearMatchesBtn_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void ClearStatisticsBtn_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void Settings_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void PromptEnable_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void PromptTextBox_TextChanged(IInspectable const&, Microsoft::UI::Xaml::Controls::TextChangedEventArgs const&);
        void PromptSave_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void PromptReset_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        winrt::fire_and_forget ShowErrorAsync(std::wstring message);
        static std::wstring ValidateRegex(const std::wstring& pattern);
        void LocalizeStaticUI();
        void RefreshFromEngine();

    private:
        void ApplyTheme();
        bool IsDarkMode() const;
        void OnColorValuesChanged(Windows::UI::ViewManagement::UISettings const& sender, Windows::Foundation::IInspectable const& args);

        bool isDarkMode_ = true;
        Windows::UI::ViewManagement::UISettings uiSettings_;
        event_token colorValuesChangedToken_;

        void LoadData();
        void LoadProfileList();
        void LoadProfileForm();
        void LoadPIIGrid();
        void LoadMatchesList(bool force = false);
        void UpdateStats();
        void UpdateProxyStatus();

        bool SaveProxyConnectionFromUi();
        void Confidence_Commit();
        bool SaveAiFieldsFromToggles();
        bool SavePromptFromUi();
        void SaveDirtyDiscardResetLocal();
        void DiscardProxy_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void DiscardPrompt_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void RecomputeFormDirty();
        void UpdateDirtyIndicators();
        void SelectTopTab(int index);
        void UpdateTopTabVisuals();
        void ApplyQuickStartExpanded(bool expanded, bool persist);
        void UpdateTestModeUi();
        void UpdateTestScopeText();
        void RunTestPreview();
        void ClearTestResults();
        void SyncCachedProfiles();

        void SwitchProfileConfirmedOrDirect(std::wstring newId);
        winrt::fire_and_forget ConfirmSwitchProfileAsync(std::wstring newId);
        winrt::fire_and_forget ShowRemoveProfileConfirmationAsync();

        bool ProfilesMatch(const std::vector<::AgentRedactor::ApiKeyProfile>& fresh) const;
        void RefreshProfilesFromEngine();
        void RefreshSelectedProfileApiKey();

        void ProfileList_SelectionChanged(IInspectable const&, Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void AddProfile_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void RemoveProfile_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void ReportProblem_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        winrt::fire_and_forget ShowSupportReportAsync();
        void SaveProfile_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void ShowKey_Toggled(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void LoadPromptFromProfile(bool force);
        winrt::fire_and_forget ShowResetPromptConfirmationAsync();
        winrt::fire_and_forget ShowPortErrorAsync(std::wstring message);
        winrt::fire_and_forget ShowHttpWarningAsync();

        Microsoft::UI::Xaml::Controls::ContentDialog activeDialog_{ nullptr };
        std::vector<::AgentRedactor::ApiKeyProfile> profiles_;
        std::wstring currentProfileId_;
        std::vector<Microsoft::UI::Xaml::Controls::CheckBox> piiCheckBoxes_;
        std::wstring formProfileId_;
        std::wstring matchesFingerprint_;
        bool matchesLoaded_ = false;
        unsigned long long profilesRevisionShown_ = 0;
        bool loadingProfileForm_ = false;
        bool loadingProfileList_ = false;
        bool loadingPrompt_ = false;
        bool formDirty_ = false;
        bool promptDirty_ = false;
        std::wstring loadedAlias_, loadedPort_, loadedUrl_, loadedPrompt_;
        bool quickStartExpanded_ = true;
        bool quickStartLoaded_ = false;
        bool settingsNavigated_ = false;
        int activeTab_ = 0;
        int testMode_ = 0;
        std::wstring programmaticApiKey_;
        bool lastSaveWriteFailed_ = false;
    };
}

namespace winrt::AgentRedactor::factory_implementation
{
    struct HomePage : HomePageT<HomePage, implementation::HomePage>
    {
    };
}
