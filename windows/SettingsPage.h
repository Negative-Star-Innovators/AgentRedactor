#pragma once
#include "SettingsPage.g.h"
#include "SettingsPage.xaml.g.h"
#include <winrt/Windows.UI.ViewManagement.h>

namespace winrt::AgentRedactor::implementation
{
    struct SettingsPage : SettingsPageT<SettingsPage>
    {
        SettingsPage();

        void OnNavigatedTo(Microsoft::UI::Xaml::Navigation::NavigationEventArgs const& e);
        void OnNavigatedFrom(Microsoft::UI::Xaml::Navigation::NavigationEventArgs const& e);

        void CheckUpdates_Click(winrt::Windows::Foundation::IInspectable const& sender,
            Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void ComboLanguage_SelectionChanged(winrt::Windows::Foundation::IInspectable const& sender,
            Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        void Back_Click(winrt::Windows::Foundation::IInspectable const& sender,
            Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void LocalizeStaticUI();
        void LoadSettings();

    private:
        void ApplyTheme();
        bool IsDarkMode() const;
        void OnColorValuesChanged(Windows::UI::ViewManagement::UISettings const& sender, Windows::Foundation::IInspectable const& args);
        void SyncLanguageSelection();

        void ToggleStartOnBoot_Toggled(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void RequirePassword_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void EnableLogging_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void ShowSensitive_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OpenLog_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OpenLogsFolder_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void ClearLogs_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);

        winrt::fire_and_forget DisableWithHelloAsync();
        winrt::fire_and_forget ShowEnablePasswordFailedAsync();
        winrt::fire_and_forget ShowSensitiveInfoDialogAsync();
        winrt::fire_and_forget ShowClearLogsConfirmationAsync();

        Windows::UI::ViewManagement::UISettings uiSettings_;
        event_token colorValuesChangedToken_{};
        Microsoft::UI::Xaml::Controls::ContentDialog activeDialog_{ nullptr };

        bool loading_ = false;
        bool updatingLanguageCombo_ = false;
        bool passwordFlowActive_ = false;
        bool isDarkMode_ = true;
    };
}

namespace winrt::AgentRedactor::factory_implementation
{
    struct SettingsPage : SettingsPageT<SettingsPage, implementation::SettingsPage> { };
}
