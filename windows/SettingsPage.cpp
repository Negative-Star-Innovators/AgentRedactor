#include "pch.h"
#include "SettingsPage.h"
#include "SettingsPage.xaml.g.hpp"
#include "SettingsPage.g.cpp"
#include "AppState.h"
#include "settings_manager.h"
#include "constants.h"
#include "localization.h"
#include "update_manager.h"
#include "utils.h"
#include "engine/hello_unlock.h"
#include <shellapi.h>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;

namespace winrt::AgentRedactor::implementation
{
    namespace
    {
        void ThemeContentDialog(ContentDialog const& dialog, bool dark)
        {
            auto bg = dark
                ? Windows::UI::ColorHelper::FromArgb(255, 30, 30, 30)
                : Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255);
            auto fg = dark
                ? Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255)
                : Windows::UI::ColorHelper::FromArgb(255, 26, 26, 26);
            auto border = dark
                ? Windows::UI::ColorHelper::FromArgb(255, 68, 68, 68)
                : Windows::UI::ColorHelper::FromArgb(255, 224, 224, 224);
            dialog.Background(SolidColorBrush(bg));
            dialog.Foreground(SolidColorBrush(fg));
            dialog.BorderBrush(SolidColorBrush(border));
        }
    }

    SettingsPage::SettingsPage()
    {
        InitializeComponent();
        ::AgentRedactor::ApplyCurrentFlowDirection(*this);

        BtnBack().Click({ this, &SettingsPage::Back_Click });
        ComboLanguage().SelectionChanged({ this, &SettingsPage::ComboLanguage_SelectionChanged });
        ToggleStartOnBoot().Toggled({ this, &SettingsPage::ToggleStartOnBoot_Toggled });
        RequirePasswordCheck().Click({ this, &SettingsPage::RequirePassword_Click });
        EnableLoggingCheck().Click({ this, &SettingsPage::EnableLogging_Click });
        ShowSensitiveCheck().Click({ this, &SettingsPage::ShowSensitive_Click });
        OpenLogBtn().Click({ this, &SettingsPage::OpenLog_Click });
        OpenFolderBtn().Click({ this, &SettingsPage::OpenLogsFolder_Click });
        ClearLogsBtn().Click({ this, &SettingsPage::ClearLogs_Click });
        BtnCheckUpdates().Click({ this, &SettingsPage::CheckUpdates_Click });

        LocalizeStaticUI();
        ApplyTheme();
    }

    void SettingsPage::LocalizeStaticUI()
    {
        ::AgentRedactor::ApplyCurrentFlowDirection(*this);
        BtnBack().Content(winrt::box_value(::AgentRedactor::LocString(L"SettingsPage_BackButton/Content")));
        Title().Text(::AgentRedactor::LocString(L"SettingsPage_Title/Text").c_str());
        LanguageLabel().Text(::AgentRedactor::LocString(L"TrayMenu_Language").c_str());

        // Native language names are locale-invariant: build items once and
        // never clear/replace items on language switch. Clearing Items while
        // the dropdown selection commit / popup close is still in flight throws
        // a stowed E_UNEXPECTED (0xc000027b) on XAML's next layout pass.
        updatingLanguageCombo_ = true;
        if (ComboLanguage().Items().Size() == 0) {
            auto addLangItem = [&](const std::wstring& tag, const std::wstring& displayName) {
                Controls::ComboBoxItem item;
                item.Tag(winrt::box_value(tag));
                item.Content(winrt::box_value(displayName));
                ComboLanguage().Items().Append(item);
            };
            addLangItem(L"", ::AgentRedactor::LocString(L"SettingsPage_Language_SystemDefault"));
            for (const auto& lang : ::AgentRedactor::SUPPORTED_LANGUAGES) {
                addLangItem(lang.tag, lang.nativeName);
            }
        } else if (auto first = ComboLanguage().Items().GetAt(0).try_as<Controls::ComboBoxItem>()) {
            first.Content(winrt::box_value(::AgentRedactor::LocString(L"SettingsPage_Language_SystemDefault")));
        }
        updatingLanguageCombo_ = false;

        ToggleStartOnBoot().Header(winrt::box_value(::AgentRedactor::LocString(L"TrayMenu_StartOnBoot")));
        PasswordTitle().Text(::AgentRedactor::LocString(L"HomePage_Password_Title/Text").c_str());
        RequirePasswordCheck().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_RequirePasswordCheck/Content")));

        LogsTitle().Text(::AgentRedactor::LocString(L"HomePage_Logs_Title/Text").c_str());
        EnableLoggingCheck().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_Logs_EnableLoggingCheck/Content")));
        ShowSensitiveCheck().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_Logs_SensitiveCheck/Content")));
        LogsDisclaimer().Text(::AgentRedactor::LocString(L"HomePage_Logs_Disclaimer/Text").c_str());
        OpenLogBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_Logs_OpenLogButton/Content")));
        OpenFolderBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_Logs_OpenFolderButton/Content")));
        ClearLogsBtn().Content(winrt::box_value(::AgentRedactor::LocString(L"HomePage_Logs_ClearButton/Content")));

        UpdatesHeader().Text(::AgentRedactor::LocString(L"SettingsPage_Updates_Header").c_str());
        UpdatesVersionText().Text(::AgentRedactor::LocFormat(L"SettingsPage_Updates_CurrentVersion", { ::AgentRedactor::APP_VERSION }).c_str());
        BtnCheckUpdates().Content(winrt::box_value(::AgentRedactor::LocString(L"SettingsPage_Updates_CheckButton")));
        if (::AgentRedactor::UpdateManager::IsSelfReleaseBuild()) {
            BtnCheckUpdates().Visibility(Visibility::Visible);
        } else {
            BtnCheckUpdates().Visibility(Visibility::Collapsed);
            UpdatesStatusText().Text(::AgentRedactor::LocString(L"SettingsPage_Updates_StoreManaged").c_str());
        }
    }

    void SettingsPage::OnNavigatedTo(Navigation::NavigationEventArgs const&)
    {
        colorValuesChangedToken_ = uiSettings_.ColorValuesChanged({ this, &SettingsPage::OnColorValuesChanged });
        LoadSettings();
        ApplyTheme();
    }

    void SettingsPage::OnNavigatedFrom(Navigation::NavigationEventArgs const&)
    {
        if (colorValuesChangedToken_.value != 0) {
            uiSettings_.ColorValuesChanged(colorValuesChangedToken_);
            colorValuesChangedToken_ = {};
        }
    }

    void SettingsPage::SyncLanguageSelection()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        if (ComboLanguage().IsDropDownOpen()) return;
        std::wstring lang = app->Settings()->GetAppLanguage();
        updatingLanguageCombo_ = true;
        int32_t matchIndex = 0; // fallback: System default (tag "")
        for (uint32_t i = 0; i < ComboLanguage().Items().Size(); ++i) {
            auto item = ComboLanguage().Items().GetAt(i).as<ComboBoxItem>();
            if (item && unbox_value<hstring>(item.Tag()) == lang) {
                matchIndex = static_cast<int32_t>(i);
                break;
            }
        }
        if (ComboLanguage().SelectedIndex() != matchIndex) {
            ComboLanguage().SelectedIndex(matchIndex);
        }
        updatingLanguageCombo_ = false;
    }

    void SettingsPage::LoadSettings()
    {
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        auto settings = app->Settings();

        loading_ = true;
        ToggleStartOnBoot().IsOn(settings->IsStartOnBoot());
        if (!passwordFlowActive_) {
            RequirePasswordCheck().IsChecked(settings->IsMasterPasswordEnabled());
        }
        bool loggingEnabled = settings->IsLoggingEnabled();
        EnableLoggingCheck().IsChecked(loggingEnabled);
        ShowSensitiveCheck().IsEnabled(loggingEnabled);
        ShowSensitiveCheck().IsChecked(loggingEnabled && app->Logs()->IsShowSensitive());
        loading_ = false;

        SyncLanguageSelection();
    }

    void SettingsPage::ToggleStartOnBoot_Toggled(IInspectable const&, RoutedEventArgs const&)
    {
        if (loading_) return;
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        bool on = ToggleStartOnBoot().IsOn();
        app->Settings()->SetStartOnBoot(on);
        if (on) {
            RegisterStartupTask();
        } else {
            UnregisterStartupTask();
        }
    }

    void SettingsPage::ComboLanguage_SelectionChanged(IInspectable const&, Controls::SelectionChangedEventArgs const&)
    {
        if (updatingLanguageCombo_ || loading_) return;
        auto item = ComboLanguage().SelectedItem().try_as<Controls::ComboBoxItem>();
        if (!item) return;
        auto tag = unbox_value<hstring>(item.Tag());
        auto app = ::AgentRedactor::AppState::Instance();
        if (app) app->SetLanguage(std::wstring(tag.c_str()));
    }

    void SettingsPage::Back_Click(IInspectable const&, RoutedEventArgs const&)
    {
        if (Frame() && Frame().CanGoBack()) {
            Frame().GoBack();
        } else if (Frame()) {
            Frame().Navigate(xaml_typename<AgentRedactor::HomePage>());
        }
    }

    void SettingsPage::RequirePassword_Click(IInspectable const&, RoutedEventArgs const&)
    {
        if (activeDialog_ || passwordFlowActive_) return;
        bool checked = RequirePasswordCheck().IsChecked().GetBoolean();
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;

        if (checked) {
            if (!app->Settings()->EnableMasterPassword()) {
                RequirePasswordCheck().IsChecked(false);
                ShowEnablePasswordFailedAsync();
            }
        } else {
            RequirePasswordCheck().IsChecked(true);
            passwordFlowActive_ = true;
            DisableWithHelloAsync();
        }
    }

    winrt::fire_and_forget SettingsPage::ShowEnablePasswordFailedAsync()
    {
        auto lifetime = get_strong();
        if (lifetime->activeDialog_) co_return;
        ContentDialog err;
        ::AgentRedactor::ApplyCurrentFlowDirection(err);
        err.XamlRoot(lifetime->XamlRoot());
        ThemeContentDialog(err, lifetime->IsDarkMode());
        err.Title(box_value(::AgentRedactor::LocString(L"Dialog_EnableMasterPasswordFailed_Title")));
        err.Content(box_value(::AgentRedactor::LocString(L"Dialog_EnableMasterPasswordFailed_Message")));
        err.CloseButtonText(::AgentRedactor::LocString(L"Dialog_OKButton"));
        lifetime->activeDialog_ = err;
        co_await err.ShowAsync();
        lifetime->activeDialog_ = nullptr;
    }

    winrt::fire_and_forget SettingsPage::DisableWithHelloAsync()
    {
        auto lifetime = get_strong();
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) {
            lifetime->passwordFlowActive_ = false;
            lifetime->RequirePasswordCheck().IsChecked(true);
            co_return;
        }
        app->SetSessionLockOverlay(true);
        bool verified = false;
        try {
            verified = co_await ::AgentRedactor::RequestHelloUnlockAsync(
                app->MainWindow(), ::AgentRedactor::LocString(L"Dialog_DisableHello_Message"));
        } catch (...) {
            verified = false;
        }
        if (!verified) {
            app->SetSessionLockOverlay(false);
            lifetime->passwordFlowActive_ = false;
            lifetime->RequirePasswordCheck().IsChecked(true);
            ContentDialog err;
            ::AgentRedactor::ApplyCurrentFlowDirection(err);
            err.XamlRoot(lifetime->XamlRoot());
            ThemeContentDialog(err, lifetime->IsDarkMode());
            err.Title(box_value(::AgentRedactor::LocString(L"Dialog_HelloFailed_Title")));
            err.Content(box_value(::AgentRedactor::LocString(L"Dialog_DisableHelloFailed_Message")));
            err.CloseButtonText(::AgentRedactor::LocString(L"Dialog_OKButton"));
            lifetime->activeDialog_ = err;
            co_await err.ShowAsync();
            lifetime->activeDialog_ = nullptr;
            co_return;
        }
        app->Settings()->UnlockEngine();
        auto outcome = app->Settings()->DisableMasterPassword();
        app->SetSessionLockOverlay(false);
        lifetime->passwordFlowActive_ = false;
        lifetime->RequirePasswordCheck().IsChecked(!outcome.ok);
        if (outcome.ok) co_return;

        ContentDialog err;
        ::AgentRedactor::ApplyCurrentFlowDirection(err);
        err.XamlRoot(lifetime->XamlRoot());
        ThemeContentDialog(err, lifetime->IsDarkMode());
        err.Title(box_value(::AgentRedactor::LocString(L"Dialog_HelloFailed_Title")));
        err.Content(box_value(::AgentRedactor::LocString(L"Dialog_DisableHelloFailed_Message")));
        err.CloseButtonText(::AgentRedactor::LocString(L"Dialog_OKButton"));
        lifetime->activeDialog_ = err;
        co_await err.ShowAsync();
        lifetime->activeDialog_ = nullptr;
    }

    void SettingsPage::EnableLogging_Click(IInspectable const&, RoutedEventArgs const&)
    {
        bool checked = EnableLoggingCheck().IsChecked().GetBoolean();
        auto app = ::AgentRedactor::AppState::Instance();
        if (!app) return;
        app->Settings()->SetLoggingEnabled(checked);
        app->Logs()->SetLoggingEnabled(checked);
        ShowSensitiveCheck().IsEnabled(checked);
        if (!checked) {
            ShowSensitiveCheck().IsChecked(false);
            app->Logs()->SetShowSensitive(false);
        }
    }

    void SettingsPage::ShowSensitive_Click(IInspectable const&, RoutedEventArgs const&)
    {
        bool checked = ShowSensitiveCheck().IsChecked().GetBoolean();
        if (checked) {
            ShowSensitiveInfoDialogAsync();
        } else {
            auto app = ::AgentRedactor::AppState::Instance();
            if (app) app->Logs()->SetShowSensitive(false);
        }
    }

    winrt::fire_and_forget SettingsPage::ShowSensitiveInfoDialogAsync()
    {
        auto lifetime = get_strong();
        try
        {
            ContentDialog dialog;
            ::AgentRedactor::ApplyCurrentFlowDirection(dialog);
            dialog.XamlRoot(lifetime->XamlRoot());
            ThemeContentDialog(dialog, lifetime->IsDarkMode());
            dialog.Title(box_value(::AgentRedactor::LocString(L"Dialog_EnableSensitiveInfo_Title")));
            dialog.Content(box_value(::AgentRedactor::LocString(L"Dialog_EnableSensitiveInfo_Message")));
            dialog.PrimaryButtonText(::AgentRedactor::LocString(L"Dialog_EnableButton"));
            dialog.CloseButtonText(::AgentRedactor::LocString(L"Dialog_CancelButton"));
            dialog.DefaultButton(ContentDialogButton::Primary);

            lifetime->activeDialog_ = dialog;
            auto result = co_await dialog.ShowAsync();
            lifetime->activeDialog_ = nullptr;

            auto app = ::AgentRedactor::AppState::Instance();
            if (result == ContentDialogResult::Primary) {
                if (app) app->Logs()->SetShowSensitive(true);
                lifetime->ShowSensitiveCheck().IsChecked(true);
            } else {
                if (app) app->Logs()->SetShowSensitive(false);
                lifetime->ShowSensitiveCheck().IsChecked(false);
            }
        }
        catch (...)
        {
            lifetime->activeDialog_ = nullptr;
        }
    }

    void SettingsPage::ClearLogs_Click(IInspectable const&, RoutedEventArgs const&)
    {
        ShowClearLogsConfirmationAsync();
    }

    winrt::fire_and_forget SettingsPage::ShowClearLogsConfirmationAsync()
    {
        auto lifetime = get_strong();
        try
        {
            ContentDialog dialog;
            ::AgentRedactor::ApplyCurrentFlowDirection(dialog);
            dialog.XamlRoot(lifetime->XamlRoot());
            ThemeContentDialog(dialog, lifetime->IsDarkMode());
            dialog.Title(box_value(::AgentRedactor::LocString(L"Dialog_DeleteAllLogs_Title")));
            dialog.Content(box_value(::AgentRedactor::LocString(L"Dialog_DeleteAllLogs_Message")));
            dialog.PrimaryButtonText(::AgentRedactor::LocString(L"Dialog_DeleteAllLogs_Button"));
            dialog.CloseButtonText(::AgentRedactor::LocString(L"Dialog_CancelButton"));
            dialog.DefaultButton(ContentDialogButton::Close);

            lifetime->activeDialog_ = dialog;
            auto result = co_await dialog.ShowAsync();
            lifetime->activeDialog_ = nullptr;

            if (result == ContentDialogResult::Primary) {
                if (auto app = ::AgentRedactor::AppState::Instance(); app && app->Engine()) {
                    app->Engine()->Delete(L"/logs");
                }
                auto logDir = ::AgentRedactor::Utils::GetAppDataPath();
                auto logFile = logDir / L"agent_redactor.log";
                std::error_code ec;
                std::filesystem::remove(logDir / L"support_diagnostics.json", ec);
                std::filesystem::remove(logDir / L"support_diagnostics.previous.json", ec);
                auto sessionsDir = logDir / L"sessions";
                try {
                    std::filesystem::remove(logFile);
                    if (std::filesystem::exists(sessionsDir)) {
                        for (const auto& entry : std::filesystem::directory_iterator(sessionsDir)) {
                            std::filesystem::remove(entry.path());
                        }
                    }
                } catch (...) {}
            }
        }
        catch (...)
        {
            lifetime->activeDialog_ = nullptr;
        }
    }

    void SettingsPage::OpenLog_Click(IInspectable const&, RoutedEventArgs const&)
    {
        auto path = ::AgentRedactor::Utils::GetCurrentLogFilePath();
        if (path.empty() || !::AgentRedactor::Utils::FileExists(path)) return;
        auto hostPath = ::AgentRedactor::Utils::GetHostVisiblePath(path);
        if (hostPath.empty()) return;
        ShellExecuteW(nullptr, L"open", hostPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void SettingsPage::OpenLogsFolder_Click(IInspectable const&, RoutedEventArgs const&)
    {
        auto path = ::AgentRedactor::Utils::GetAppDataPath();
        if (path.empty() || !::AgentRedactor::Utils::FileExists(path)) return;
        auto hostPath = ::AgentRedactor::Utils::GetHostVisiblePath(path);
        if (hostPath.empty()) return;
        ShellExecuteW(nullptr, L"open", hostPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void SettingsPage::CheckUpdates_Click(IInspectable const&, RoutedEventArgs const&)
    {
        if (!::AgentRedactor::UpdateManager::IsSelfReleaseBuild()) return;
        BtnCheckUpdates().IsEnabled(false);
        UpdatesStatusText().Text(::AgentRedactor::LocString(L"SettingsPage_Updates_Checking").c_str());

        auto weak = get_weak();
        ::AgentRedactor::UpdateManager::CheckNowInteractive(
            [weak](::AgentRedactor::UpdateManager::CheckResult result) {
                auto self = weak.get();
                if (!self) return;
                self->BtnCheckUpdates().IsEnabled(true);
                switch (result) {
                case ::AgentRedactor::UpdateManager::CheckResult::UpdateReady:
                    self->UpdatesStatusText().Text(::AgentRedactor::LocString(L"SettingsPage_Updates_UpdateReady").c_str());
                    break;
                case ::AgentRedactor::UpdateManager::CheckResult::UpToDate:
                    self->UpdatesStatusText().Text(::AgentRedactor::LocString(L"SettingsPage_Updates_UpToDate").c_str());
                    break;
                default:
                    self->UpdatesStatusText().Text(::AgentRedactor::LocString(L"SettingsPage_Updates_Error").c_str());
                    break;
                }
            });
    }

    bool SettingsPage::IsDarkMode() const
    {
        HKEY hKey;
        DWORD value = 1;
        DWORD size = sizeof(value);
        if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            RegQueryValueExW(hKey, L"AppsUseLightTheme", nullptr, nullptr,
                reinterpret_cast<LPBYTE>(&value), &size);
            RegCloseKey(hKey);
        }
        return value == 0;
    }

    void SettingsPage::ApplyTheme()
    {
        bool dark = IsDarkMode();
        isDarkMode_ = dark;
        auto cardBg = dark
            ? Windows::UI::ColorHelper::FromArgb(255, 30, 30, 30)
            : Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255);
        auto cardBorder = dark
            ? Windows::UI::ColorHelper::FromArgb(255, 68, 68, 68)
            : Windows::UI::ColorHelper::FromArgb(255, 224, 224, 224);
        auto pageBg = dark
            ? Windows::UI::ColorHelper::FromArgb(255, 26, 26, 26)
            : Windows::UI::ColorHelper::FromArgb(255, 245, 245, 245);

        RootGrid().Background(SolidColorBrush(pageBg));
        auto borders = {
            LanguageCardBorder(), StartBootCardBorder(), PasswordCardBorder(),
            LogsCardBorder(), UpdatesCardBorder()
        };
        for (auto& b : borders) {
            b.Background(SolidColorBrush(cardBg));
            b.BorderBrush(SolidColorBrush(cardBorder));
        }
    }

    void SettingsPage::OnColorValuesChanged(Windows::UI::ViewManagement::UISettings const&, Windows::Foundation::IInspectable const&)
    {
        DispatcherQueue().TryEnqueue([this]() { ApplyTheme(); });
    }
}
