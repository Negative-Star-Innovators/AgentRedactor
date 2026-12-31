#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <nlohmann/json.hpp>
#include "api_key_profile.h"
#include "secure_storage.h"
#include "utils.h"

using json = nlohmann::json;

namespace AgentRedactor {

class SettingsManager {
public:
    explicit SettingsManager(const std::filesystem::path& configDir = L"");
    ~SettingsManager() = default;
    SettingsManager(const SettingsManager&) = delete;
    SettingsManager& operator=(const SettingsManager&) = delete;

    bool IsStartOnBoot() const;
    void SetStartOnBoot(bool enabled);

    std::wstring GetOnnxProvider() const;
    void SetOnnxProvider(const std::wstring& provider);

    std::vector<ApiKeyProfile> GetProfiles() const;
    void SetProfiles(const std::vector<ApiKeyProfile>& profiles);
    void AddProfile(const ApiKeyProfile& profile);
    void UpdateProfile(const ApiKeyProfile& profile);
    void RemoveProfile(const std::wstring& id);
    std::optional<ApiKeyProfile> GetProfileById(const std::wstring& id) const;
    std::optional<ApiKeyProfile> GetProfileByPort(int port) const;

    void SaveSettings();
    void LoadSettings();

    std::optional<ApiKeyProfile> GetProxyProfileByPort(int port);
    std::optional<ApiKeyProfile> GetEffectiveProfileById(const std::wstring& id);

    RuleResult PackagesOverview(const std::wstring& profileId) const;
    RuleResult PackageDetail(const std::wstring& packageId, const std::wstring& profileId) const;
    RuleResult BuiltinCatalog(const std::wstring& profileId) const;
    RuleResult InstallBuiltinPackages(const json& body);
    RuleResult CreatePackage(const json& body);
    RuleResult UpdatePackage(const std::wstring& packageId, const json& body);
    RuleResult DeletePackage(const std::wstring& packageId);
    RuleResult SetPackageEnabledForProfile(const std::wstring& profileId, const std::wstring& packageId, bool enabled);
    RuleResult ReorderPackages(const json& body);
    RuleResult AddPackageRule(const std::wstring& packageId, const json& body);
    RuleResult UpdatePackageRule(const std::wstring& packageId, const std::wstring& ruleId, const json& body);
    RuleResult SetPackageRuleEnabled(const std::wstring& packageId, const std::wstring& ruleId, const json& body);
    RuleResult ClearPackageRuleOverride(const std::wstring& packageId, const std::wstring& ruleId, const std::wstring& profileId);
    RuleResult BulkSetPackageRulesEnabled(const std::wstring& packageId, const json& body);
    RuleResult DeletePackageRule(const std::wstring& packageId, const std::wstring& ruleId);
    RuleResult ImportPackage(const json& body);
    RuleResult ExportPackage(const std::wstring& packageId) const;

    RuleResult GetAllowlist(const std::wstring& profileId) const;
    RuleResult AddAllowlistEntry(const std::wstring& profileId, const json& body);
    RuleResult UpdateAllowlistEntry(const std::wstring& profileId, const std::wstring& entryId, const json& body);
    RuleResult DeleteAllowlistEntry(const std::wstring& profileId, const std::wstring& entryId);
    RuleResult SetAllowlistEnabled(const std::wstring& profileId, bool enabled);
    RuleResult ClearProfileStats(const std::wstring& profileId);

    RuleResult UpdateProfileConnection(const std::wstring& id, const json& body, bool& portChanged);
    RuleResult UpdateProfileAi(const std::wstring& id, const json& body);
    RuleResult UpdateProfilePrompt(const std::wstring& id, const json& body);
    RuleResult UpdateUiSettings(const json& body);
    json GetUiSettings() const;

    bool IsMasterPasswordEnabled() const;
    bool IsUnlocked() const;
    bool IsHelloEnabled() const;
#ifdef _WIN32
    bool EnableMasterPassword();
    void DisableMasterPassword();
    bool UnlockWithHello();
#else
    // Linux: typed-master-password protection (no Windows Hello).
    bool EnableMasterPassword(const std::wstring& password);
    void DisableMasterPassword();
    bool UnlockWithPassword(const std::wstring& password);
#endif
    void Lock();

    bool IsLoggingEnabled() const;
    void SetLoggingEnabled(bool enabled);

    std::wstring GetAppLanguage() const;
    void SetAppLanguage(const std::wstring& language);

    const std::filesystem::path& GetConfigDir() const { return configDir_; }

private:
    std::filesystem::path configDir_;
    std::filesystem::path settingsFile_;
    json settings_;
    mutable std::shared_mutex mutex_;
    SecureStorage secureStorage_;

    std::vector<ApiKeyProfile> proxyRuntimeProfiles_;

    void EncryptSensitiveFields();
    void DecryptSensitiveFields();
    void BackupCorruptSettingsFile();
    bool PostDecryptMaintenanceLocked();
    bool EnsureOfficialLibrarySeededLocked(bool ensureCustomDefault);
    bool ExtractLegacyRulesAfterDecryptLocked();
    std::vector<PackRule> ComputeEffectiveRulesLocked(const json& profileJson) const;
    void RefreshProxySnapshotLocked();
    json FindProfileJsonLocked(const std::wstring& id);
};

bool RunLockedSettingsSelfTest();

} // namespace AgentRedactor
