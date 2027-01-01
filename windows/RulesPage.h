#pragma once
#include "RulesPage.g.h"
#include "RulesPage.xaml.g.h"
#include <string>
#include <map>
#include <vector>
#include <nlohmann/json.hpp>

namespace winrt::AgentRedactor::implementation
{
    struct RulesPage : RulesPageT<RulesPage>
    {
        RulesPage();

        void SetProfileId(hstring value);
        void RefreshFromEngine();
        void LocalizeStaticUI();

        void PackagesTab_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void AllowlistTab_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void NewPackage_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void AddBuiltinPackages_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void ImportPackage_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void ExportPackage_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);

    private:
        void ApplyTheme();
        bool IsDarkMode() const;
        void LoadPackages(bool keepSelection = true);
        void LoadPackageDetail();
        void LoadAllowlist();
        void RenderPackageList();
        void RenderRuleRows();
        void RenderAllowlistRows();
        void UpdateSubTabVisibility();
        void UpdateAddRuleToggleUi();
        void RefreshDescBoxTheme();
        void UpdateAddFormForType();
        void UpdateAllowAddFormForType();
        void ShowStatus(std::wstring text);
        bool ApiGet(std::wstring path, nlohmann::json& out);
        bool ApiSend(std::wstring method, std::wstring path, const nlohmann::json& body, nlohmann::json& out, int& status);
        bool ApiSend(std::wstring method, std::wstring path, const nlohmann::json& body, nlohmann::json& out);

        std::wstring SelectedProfileAlias();
        std::wstring PackageDisplayName(const nlohmann::json& meta) const;
        std::wstring PackageDisplayDesc(const nlohmann::json& meta) const;
        std::wstring RuleDisplayName(const nlohmann::json& r) const;

        void TogglePackageEnabled(std::wstring pkgId, bool enabled);
        void MovePackage(std::wstring pkgId, int delta);
        winrt::fire_and_forget ShowPackageDialogAsync(bool isRename, std::wstring pkgId, std::wstring initialName, std::wstring initialDesc);
        winrt::fire_and_forget ConfirmDeletePackageAsync(std::wstring pkgId, std::wstring pkgName);
        winrt::fire_and_forget ShowAddBuiltinPackagesDialogAsync();
        winrt::fire_and_forget DuplicatePackageAsync(std::wstring pkgId);

        winrt::fire_and_forget ShowRuleErrorDialogAsync(std::wstring title, std::wstring message);
        winrt::fire_and_forget AllowAddFlowAsync();
        winrt::fire_and_forget AllowUpdateFlowAsync(std::wstring entryId, nlohmann::json patch, bool updateUiAfter);
        winrt::fire_and_forget AllowDeleteFlowAsync(std::wstring entryId);
        winrt::fire_and_forget ImportFlowAsync();

        void AddRuleFromForm();
        void RefreshRuleValueBox(const std::wstring& rid, const std::wstring& value);
        std::wstring PackageDisplayNameForId(const std::wstring& pkgId) const;
        winrt::fire_and_forget ExportFlowAsync();

        bool loadingUi_ = false;
        int rulesSubTab_ = 0;
        bool allowIsRegex_ = false;
        bool newIsRegex_ = false;
        bool addRuleExpanded_ = false;
        bool detailDescReadonly_ = true;
        bool selectedIsBuiltin_ = false;

        std::wstring profileId_;
        std::wstring selectedPackageId_;
        nlohmann::json packagesJson_ = nlohmann::json::array();
        nlohmann::json detailRulesJson_ = nlohmann::json::array();
        nlohmann::json allowEntriesJson_ = nlohmann::json::array();

        std::map<std::wstring, std::wstring> ruleValueOrig_;
        std::map<std::wstring, std::wstring> ruleNameOrig_;
        std::map<std::wstring, std::wstring> allowValueOrig_;
        std::map<std::wstring, std::wstring> allowNameOrig_;
        std::wstring detailDescOrig_;
        bool disabledExpanded_ = false;

        Microsoft::UI::Xaml::Controls::ContentDialog activeDialog_{ nullptr };
    };
}

namespace winrt::AgentRedactor::factory_implementation
{
    struct RulesPage : RulesPageT<RulesPage, implementation::RulesPage>
    {
    };
}
