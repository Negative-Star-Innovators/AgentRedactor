#pragma once

#include <nlohmann/json.hpp>
#include <memory>
#include <vector>

namespace AgentRedactor
{
    class SupportReportDialog : public std::enable_shared_from_this<SupportReportDialog>
    {
    public:
        SupportReportDialog();
        winrt::Microsoft::UI::Xaml::Controls::ContentDialog Dialog() const { return dialog_; }

    private:
        void IncludeLogs_Click();
        void CopyReference_Click();
        void LoadDiagnostics();
        void UpdateSendState();
        nlohmann::json BuildReport();
        winrt::fire_and_forget SendReportAsync();
        void SetSending(bool sending);

        winrt::Microsoft::UI::Xaml::Controls::ContentDialog dialog_;
        winrt::Microsoft::UI::Xaml::Controls::TextBlock buildInfoText_;
        winrt::Microsoft::UI::Xaml::Controls::TextBox emailBox_;
        winrt::Microsoft::UI::Xaml::Controls::TextBox descriptionBox_;
        winrt::Microsoft::UI::Xaml::Controls::CheckBox includeLogsCheck_;
        winrt::Microsoft::UI::Xaml::Controls::StackPanel logsPanel_;
        winrt::Microsoft::UI::Xaml::Controls::TextBlock logsStatusText_;
        winrt::Microsoft::UI::Xaml::Controls::ListView logsList_;
        winrt::Microsoft::UI::Xaml::Controls::TextBlock statusText_;
        winrt::Microsoft::UI::Xaml::Controls::ScrollViewer formScroll_;
        winrt::Microsoft::UI::Xaml::Controls::TextBlock sendingText_;
        winrt::Microsoft::UI::Xaml::Controls::StackPanel confirmationPanel_;
        winrt::Microsoft::UI::Xaml::Controls::TextBlock confirmationText_;
        winrt::Microsoft::UI::Xaml::Controls::TextBlock referenceText_;
        winrt::Microsoft::UI::Xaml::Controls::Button copyReferenceButton_;

        nlohmann::json build_;
        nlohmann::json diagnostics_ = nlohmann::json::array();
        std::vector<winrt::Microsoft::UI::Xaml::Controls::CheckBox> logChecks_;
        std::wstring reference_;
        bool diagnosticsLoaded_ = false;
        bool sending_ = false;
    };
}
