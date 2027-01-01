#include "pch.h"
#include "SupportReportDialog.h"
#include "AppState.h"
#include "SupportReportClient.h"
#include "constants.h"
#include "localization.h"
#include "utils.h"
#include <wil/cppwinrt_helpers.h>
#include <regex>
#include <winrt/Windows.UI.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Automation;

namespace AgentRedactor {
namespace {
std::wstring WindowsVersion() {
    using VersionFunction = LONG(WINAPI*)(OSVERSIONINFOEXW*);
    auto ntdll = GetModuleHandleW(L"ntdll.dll");
    auto function = ntdll ? reinterpret_cast<VersionFunction>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
    OSVERSIONINFOEXW version = {};
    version.dwOSVersionInfoSize = sizeof(version);
    if (function && function(&version) == 0) {
        return std::to_wstring(version.dwMajorVersion) + L"." + std::to_wstring(version.dwMinorVersion)
            + L"." + std::to_wstring(version.dwBuildNumber);
    }
    return L"unknown";
}

std::wstring Trimmed(std::wstring value) {
    const auto first = value.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return L"";
    const auto last = value.find_last_not_of(L" \t\r\n");
    return value.substr(first, last - first + 1);
}

bool ValidEmail(const std::wstring& email) {
    if (email.empty()) return true;
    if (email.size() > 254) return false;
    return std::regex_match(email, std::wregex(L"^[^\\s@]+@[^\\s@]+\\.[^\\s@]+$"));
}

TextBlock MakeText(const std::wstring& text) {
    TextBlock block;
    block.Text(text);
    block.TextWrapping(TextWrapping::Wrap);
    return block;
}

template<typename T>
void SetAutomationId(const T& control, const std::wstring& id) {
    AutomationProperties::SetAutomationId(control, id);
}

bool IsDarkMode() {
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

void ThemeTextBoxLikeHomePage(const TextBox& box, bool dark) {
    auto resources = box.Resources();
    if (dark) {
        auto darkBg = Media::SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 45, 45, 45));
        auto whiteFg = Media::SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255));
        auto placeholderFg = Media::SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 150, 150, 150));
        resources.Insert(box_value(L"TextControlBackgroundFocused"), darkBg);
        resources.Insert(box_value(L"TextControlBackgroundPointerOver"), darkBg);
        resources.Insert(box_value(L"TextControlForegroundFocused"), whiteFg);
        resources.Insert(box_value(L"TextControlForegroundPointerOver"), whiteFg);
        box.PlaceholderForeground(placeholderFg);
        box.Foreground(whiteFg);
    }
}
}

SupportReportDialog::SupportReportDialog() {
    const bool dark = IsDarkMode();
    if (dark) {
        dialog_.Background(Media::SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 30, 30, 30)));
        dialog_.Foreground(Media::SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255)));
        dialog_.BorderBrush(Media::SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 68, 68, 68)));
    }
    ThemeTextBoxLikeHomePage(emailBox_, dark);
    ThemeTextBoxLikeHomePage(descriptionBox_, dark);
    dialog_.Title(box_value(LocString(L"SupportReport_Title/Text")));
    ::AgentRedactor::ApplyCurrentFlowDirection(dialog_);
    dialog_.PrimaryButtonText(LocString(L"SupportReport_SendButton/Content"));
    dialog_.CloseButtonText(LocString(L"SupportReport_CancelButton/Content"));
    dialog_.DefaultButton(ContentDialogButton::Primary);
    dialog_.PrimaryButtonClick([this](winrt::Windows::Foundation::IInspectable const&, ContentDialogButtonClickEventArgs const& args) {
        args.Cancel(true);
        SendReportAsync();
    });

    StackPanel content;
    content.Spacing(8);
    content.MaxWidth(640);
    content.HorizontalAlignment(HorizontalAlignment::Stretch);
    content.Children().Append(MakeText(LocString(L"SupportReport_Intro/Text")));

    StackPanel links;
    links.Orientation(Orientation::Horizontal);
    links.Spacing(16);
    HyperlinkButton privacy;
    privacy.Content(box_value(LocString(L"SupportReport_Privacy/Content")));
    privacy.NavigateUri(Windows::Foundation::Uri(L"https://agentredactor.negativestarinnovators.com/privacy"));
    privacy.Padding(Thickness{0});
    privacy.MinHeight(28);
    links.Children().Append(privacy);
    HyperlinkButton support;
    support.Content(box_value(L"support@negativestarinnovators.com"));
    support.NavigateUri(Windows::Foundation::Uri(L"mailto:support@negativestarinnovators.com"));
    support.Padding(Thickness{0});
    support.MinHeight(28);
    links.Children().Append(support);
    content.Children().Append(links);

    content.Children().Append(MakeText(LocString(L"SupportReport_BuildHeader/Text")));
    buildInfoText_.FontFamily(Media::FontFamily(L"Consolas"));
    buildInfoText_.FontSize(12);
    buildInfoText_.TextWrapping(TextWrapping::Wrap);
    Border buildBorder;
    buildBorder.CornerRadius(CornerRadius{6});
    buildBorder.BorderThickness(Thickness{1});
    buildBorder.Padding(Thickness{10, 8, 10, 8});
    buildBorder.Child(buildInfoText_);
    content.Children().Append(buildBorder);

    content.Children().Append(MakeText(LocString(L"SupportReport_EmailLabel/Text")));
    emailBox_.PlaceholderText(LocString(L"SupportReport_EmailPlaceholder/PlaceholderText"));
    emailBox_.MaxLength(254);
    SetAutomationId(emailBox_, L"SupportReportEmail");
    content.Children().Append(emailBox_);
    content.Children().Append(MakeText(LocString(L"SupportReport_DescriptionLabel/Text")));
    descriptionBox_.PlaceholderText(LocString(L"SupportReport_DescriptionPlaceholder/PlaceholderText"));
    descriptionBox_.Height(80);
    descriptionBox_.MaxLength(8000);
    descriptionBox_.AcceptsReturn(true);
    descriptionBox_.TextWrapping(TextWrapping::Wrap);
    SetAutomationId(descriptionBox_, L"SupportReportDescription");
    content.Children().Append(descriptionBox_);

    includeLogsCheck_.Content(MakeText(LocString(L"SupportReport_IncludeLogs/Content")));
    includeLogsCheck_.IsChecked(true);
    SetAutomationId(includeLogsCheck_, L"SupportReportIncludeLogs");
    includeLogsCheck_.Click([this](winrt::Windows::Foundation::IInspectable const&, RoutedEventArgs const&) { IncludeLogs_Click(); });
    content.Children().Append(includeLogsCheck_);
    auto hint = MakeText(LocString(L"SupportReport_LogsHint/Text"));
    hint.FontSize(12);
    hint.Opacity(0.7);
    content.Children().Append(hint);

    logsPanel_.Visibility(Visibility::Visible);
    logsPanel_.Spacing(4);
    logsStatusText_.TextWrapping(TextWrapping::Wrap);
    logsPanel_.Children().Append(logsStatusText_);
    logsItemsPanel_.Spacing(6);
    logsItemsPanel_.HorizontalAlignment(HorizontalAlignment::Stretch);
    SetAutomationId(logsItemsPanel_, L"SupportReportLogs");
    logsPanel_.Children().Append(logsItemsPanel_);
    content.Children().Append(logsPanel_);


    statusText_.TextWrapping(TextWrapping::Wrap);
    SetAutomationId(statusText_, L"SupportReportStatus");

    formScroll_.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
    formScroll_.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
    formScroll_.HorizontalScrollMode(ScrollMode::Disabled);
    formScroll_.IsVerticalScrollChainingEnabled(false);
    formScroll_.MaxHeight(544);
    formScroll_.Content(content);

    sendingText_ = MakeText(LocString(L"SupportReport_Sending/Text"));
    sendingText_.FontSize(18);
    sendingText_.HorizontalAlignment(HorizontalAlignment::Center);
    sendingText_.VerticalAlignment(VerticalAlignment::Center);
    sendingText_.Visibility(Visibility::Collapsed);
    SetAutomationId(sendingText_, L"SupportReportSending");

    confirmationPanel_.Spacing(20);
    confirmationPanel_.HorizontalAlignment(HorizontalAlignment::Center);
    confirmationPanel_.VerticalAlignment(VerticalAlignment::Center);
    confirmationPanel_.MaxWidth(540);
    confirmationPanel_.Visibility(Visibility::Collapsed);
    confirmationText_ = MakeText(L"");
    confirmationText_.FontSize(16);
    confirmationText_.TextAlignment(TextAlignment::Center);
    confirmationText_.HorizontalAlignment(HorizontalAlignment::Stretch);
    SetAutomationId(confirmationText_, L"SupportReportConfirmation");
    confirmationPanel_.Children().Append(confirmationText_);

    Border referenceCard;
    referenceCard.CornerRadius(CornerRadius{8});
    referenceCard.BorderThickness(Thickness{1});
    referenceCard.Padding(Thickness{18, 12, 18, 12});
    referenceCard.HorizontalAlignment(HorizontalAlignment::Center);
    referenceCard.Background(Media::SolidColorBrush(Windows::UI::Color{ 24, 128, 128, 128 }));
    referenceCard.BorderBrush(Media::SolidColorBrush(Windows::UI::Color{ 90, 128, 128, 128 }));
    try {
        auto resources = Application::Current().Resources();
        if (auto value = resources.Lookup(box_value(L"CardBackgroundFillColorDefaultBrush"))) {
            if (auto brush = value.try_as<Media::Brush>()) referenceCard.Background(brush);
        }
        if (auto value = resources.Lookup(box_value(L"CardStrokeColorDefaultBrush"))) {
            if (auto brush = value.try_as<Media::Brush>()) referenceCard.BorderBrush(brush);
        }
    } catch (...) {
    }
    StackPanel referenceRow;
    referenceRow.Orientation(Orientation::Horizontal);
    referenceRow.Spacing(14);
    referenceRow.HorizontalAlignment(HorizontalAlignment::Center);
    referenceText_.FontFamily(Media::FontFamily(L"Consolas"));
    referenceText_.FontSize(15);
    referenceText_.TextWrapping(TextWrapping::Wrap);
    referenceText_.IsTextSelectionEnabled(true);
    referenceText_.VerticalAlignment(VerticalAlignment::Center);
    SetAutomationId(referenceText_, L"SupportReportReference");
    referenceRow.Children().Append(referenceText_);
    copyReferenceButton_.Content(box_value(LocString(L"SupportReport_CopyReference/Content")));
    copyReferenceButton_.VerticalAlignment(VerticalAlignment::Center);
    copyReferenceButton_.MinWidth(120);
    SetAutomationId(copyReferenceButton_, L"SupportReportCopyReference");
    copyReferenceButton_.Click([this](winrt::Windows::Foundation::IInspectable const&, RoutedEventArgs const&) { CopyReference_Click(); });
    referenceRow.Children().Append(copyReferenceButton_);
    referenceCard.Child(referenceRow);
    confirmationPanel_.Children().Append(referenceCard);

    StackPanel stateRoot;
    stateRoot.Spacing(8);
    stateRoot.MaxWidth(640);
    stateRoot.Children().Append(formScroll_);
    stateRoot.Children().Append(statusText_);
    stateRoot.Children().Append(sendingText_);
    stateRoot.Children().Append(confirmationPanel_);
    dialog_.Content(stateRoot);

    std::wstring engineVersion = L"unavailable";
    if (auto app = AppState::Instance()) {
        nlohmann::json status;
        if (app->GetStatusSnapshot(status)) {
            engineVersion = Utils::Utf8ToWide(status.value("engineVersion", std::string("unavailable")));
        }
    }
#if defined(AGENTREDACTOR_SELFRELEASE)
    const std::string channel = "self-release";
    const std::string package = "velopack";
#elif defined(AGENTREDACTOR_DEVELOPMENT)
    const std::string channel = "development";
    const std::string package = "development";
#else
    const std::string channel = "microsoft-store";
    const std::string package = "msix";
#endif
#if defined(_M_ARM64)
    const std::string arch = "arm64";
#else
    const std::string arch = "x64";
#endif
    const std::string appVersion = Utils::WideToUtf8(APP_VERSION);
    const std::string osVersion = Utils::WideToUtf8(WindowsVersion());
    build_ = {
        {"appVersion", appVersion},
        {"engineVersion", Utils::WideToUtf8(engineVersion)},
        {"os", "windows"},
        {"osVersion", osVersion},
        {"arch", arch},
        {"channel", channel},
        {"package", package}
    };
    buildInfoText_.Text(LocFormat(L"SupportReport_BuildFormat/Text", {
        APP_VERSION, engineVersion, L"Windows", Utils::Utf8ToWide(osVersion),
        Utils::Utf8ToWide(arch), Utils::Utf8ToWide(channel), Utils::Utf8ToWide(package)
    }));

    descriptionBox_.TextChanged([this](winrt::Windows::Foundation::IInspectable const&, TextChangedEventArgs const&) { UpdateSendState(); });
    LoadDiagnostics();
    UpdateSendState();
    SupportReportClient::WarmUp();
}

void SupportReportDialog::IncludeLogs_Click() {
    const bool include = includeLogsCheck_.IsChecked().GetBoolean();
    logsPanel_.Visibility(include ? Visibility::Visible : Visibility::Collapsed);
    if (include && !diagnosticsLoaded_) LoadDiagnostics();
    UpdateSendState();
}

void SupportReportDialog::LoadDiagnostics() {
    diagnosticsLoaded_ = true;
    diagnostics_ = nlohmann::json::array();
    logsItemsPanel_.Children().Clear();
    if (auto app = AppState::Instance(); app && app->Engine()) {
        nlohmann::json entries;
        if (app->Engine()->Get(L"/support/diagnostics", entries) && entries.is_array()) {
            for (const auto& entry : entries) {
                if (!entry.is_object() || entry.value("sensitivity", std::string()) != "shareable") continue;
                if (!entry.contains("id") || !entry.contains("timestamp") || !entry.contains("session") ||
                    !entry.contains("summary") || !entry.contains("details")) continue;
                diagnostics_.push_back(entry);
            }
        }
    }

    for (const auto& entry : diagnostics_) {
        std::wstring text = L"[" + Utils::Utf8ToWide(entry["timestamp"].get<std::string>())
            + L"] [" + Utils::Utf8ToWide(entry["session"].get<std::string>()) + L"] "
            + Utils::Utf8ToWide(entry["summary"].get<std::string>());
        const std::string details = entry["details"].get<std::string>();
        if (!details.empty()) text += L"\n" + Utils::Utf8ToWide(details);
        auto block = MakeText(text);
        block.FontSize(12);
        block.HorizontalAlignment(HorizontalAlignment::Stretch);
        logsItemsPanel_.Children().Append(block);
    }
    logsStatusText_.Text(diagnostics_.empty()
        ? LocString(L"SupportReport_NoLogs/Text")
        : LocFormat(L"SupportReport_LogCount/Text", { std::to_wstring(diagnostics_.size()) }));
}

void SupportReportDialog::UpdateSendState() {
    const bool hasDescription = !Trimmed(descriptionBox_.Text().c_str()).empty();
    dialog_.IsPrimaryButtonEnabled(!sending_ && hasDescription);
}

nlohmann::json SupportReportDialog::BuildReport() {
    nlohmann::json logs = nlohmann::json::array();
    if (includeLogsCheck_.IsChecked().GetBoolean()) {
        for (const auto& entry : diagnostics_) logs.push_back(entry);
    }
    nlohmann::json report = {
        {"schemaVersion", 1},
        {"description", Utils::WideToUtf8(descriptionBox_.Text().c_str())},
        {"build", build_},
        {"logs", std::move(logs)}
    };
    const std::wstring email = Trimmed(emailBox_.Text().c_str());
    if (!email.empty()) report["email"] = Utils::WideToUtf8(email);
    return report;
}

void SupportReportDialog::SetSending(bool sending) {
    sending_ = sending;
    formScroll_.Visibility(sending ? Visibility::Collapsed : Visibility::Visible);
    statusText_.Visibility(sending ? Visibility::Collapsed : Visibility::Visible);
    sendingText_.Visibility(sending ? Visibility::Visible : Visibility::Collapsed);
    confirmationPanel_.Visibility(Visibility::Collapsed);
    dialog_.Title(sending ? box_value(L"") : box_value(LocString(L"SupportReport_Title/Text")));
    dialog_.PrimaryButtonText(sending ? L"" : LocString(L"SupportReport_SendButton/Content"));
    dialog_.CloseButtonText(sending ? L"" : LocString(L"SupportReport_CancelButton/Content"));
    emailBox_.IsEnabled(!sending);
    descriptionBox_.IsEnabled(!sending);
    includeLogsCheck_.IsEnabled(!sending);
    logsItemsPanel_.IsHitTestVisible(!sending);
    UpdateSendState();
}

winrt::fire_and_forget SupportReportDialog::SendReportAsync() {
    auto lifetime = shared_from_this();
    if (lifetime->sending_) co_return;
    const std::wstring email = Trimmed(lifetime->emailBox_.Text().c_str());
    if (!ValidEmail(email)) {
        lifetime->statusText_.Text(LocString(L"SupportReport_EmailInvalid/Text"));
        co_return;
    }
    const auto report = lifetime->BuildReport();
    const std::wstring description = Trimmed(lifetime->descriptionBox_.Text().c_str());
    if (description.empty()) {
        lifetime->statusText_.Text(LocString(L"SupportReport_SendValidation/Text"));
        co_return;
    }

    lifetime->statusText_.Text(LocString(L"SupportReport_Sending/Text"));
    lifetime->SetSending(true);
    const auto tSend = GetTickCount64();
    co_await resume_background();
    LOGF(L"[SupportReport] background thread acquired after %llums", GetTickCount64() - tSend);
    const auto result = SupportReportClient::Submit(report);
    co_await wil::resume_foreground(lifetime->dialog_.DispatcherQueue());
    if (!result.success) {
        lifetime->SetSending(false);
        lifetime->statusText_.Text(LocFormat(L"SupportReport_Error/Text", { result.error }));
        co_return;
    }

    lifetime->sending_ = false;
    lifetime->reference_ = result.reference;
    lifetime->formScroll_.Visibility(Visibility::Collapsed);
    lifetime->statusText_.Visibility(Visibility::Collapsed);
    lifetime->sendingText_.Visibility(Visibility::Collapsed);
    lifetime->confirmationText_.Text(email.empty()
        ? LocString(L"SupportReport_SuccessWithoutEmail/Text")
        : LocFormat(L"SupportReport_SuccessWithEmail/Text", { email }));
    lifetime->referenceText_.Text(LocFormat(L"SupportReport_ReferenceFormat/Text", { result.reference }));
    lifetime->confirmationPanel_.Visibility(Visibility::Visible);
    lifetime->dialog_.Title(box_value(L""));
    lifetime->dialog_.PrimaryButtonText(L"");
    lifetime->dialog_.CloseButtonText(LocString(L"SupportReport_DoneButton/Content"));
    lifetime->dialog_.DefaultButton(ContentDialogButton::Close);
}

void SupportReportDialog::CopyReference_Click() {
    if (reference_.empty()) return;
    Windows::ApplicationModel::DataTransfer::DataPackage package;
    package.SetText(reference_);
    Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(package);
}
}
