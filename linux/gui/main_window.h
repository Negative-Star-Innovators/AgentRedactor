#pragma once

// Linux persistent top-tab shell: Proxy, Rules, AI Detection, Activity on the
// left of a top bar and Settings (top-right tab) + Report a problem (button)
// on the right, above a compact profile rail and a 5-page main QStackedWidget.
// Page 1 of centralStack_ remains the lock overlay so it covers the whole
// shell including the top bar. All settings/rule changes go to the engine's
// scoped control API; MainWindow never computes redaction rules locally.

#include <QMainWindow>
#include <QList>

#include <array>

#include "engine_client.h"

class AppState;
class AppUpdateManager;
class TrayIcon;
class TranslatorLoader;
class AgentToggleSwitch;

class QCheckBox;
class QCloseEvent;
class QComboBox;
class QDialog;
class QGroupBox;
class QSplitter;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QShowEvent;
class QHideEvent;
class QStackedLayout;
class QStackedWidget;
class QTimer;
class QVBoxLayout;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(AppState* appState, TrayIcon* tray, TranslatorLoader* translator,
        bool trayOnly, QWidget* parent = nullptr);

    void openWindow();

public slots:
    void onStartOnBootToggled(bool checked);
    void onQuitRequested();

protected:
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void onStatusUpdated();
    void onSettingsChanged();
    void onModelDownloadChanged();
    void onConnectionLost();

    void onProfileSelectionChanged();
    void onAddProfile();
    void onRemoveProfile();
    void onReportProblem();
    void onOpenSettings();
    void onCloseSettings();
    void onSavePrompt();
    void onResetPrompt();
    void onTogglePromptEnabled(bool checked);
    void onSaveProfile();
    void onCopyUrl();
    void onToggleApiKeyVisible(bool visible);

    void onRequirePasswordToggled(bool checked);
    void onUnlockClicked();

    void onClearStatistics();
    void onClearMatches();

    void onLoggingToggled(bool checked);
    void onShowSensitiveToggled(bool checked);
    void onOpenLog();
    void onOpenLogFolder();
    void onClearLogs();

    void onLanguageSelected(int index);

private:
    void reloadProfiles(bool keepSelection);
    void loadProfileIntoForm(int index);
    bool validateProxyForm(QString& error, bool& httpWarning);
    QString selectedProfileId() const;
    json* selectedProfile();

    std::array<QString, 4> savePendingFormText() const;
    void restorePendingFormText(const std::array<QString, 4>& fields, bool wasDirty);

    void selectMainTab(int index);
    void saveAiSettings();

    void ensureLockState(bool allowPrompt);
    void showLockOverlay();
    void hideLockOverlay();
    bool isProtected() const;
    bool isUnlocked() const;

    void updateModelDownloadDialog();

    void buildUi();
    void retranslateUi();
    void updatePortStatus();
    void refreshStats();
    void syncLanguageSelectors(const QString& tag);

    static QString piiTypeLabel(const std::wstring& type);

    // Rules tab (implemented in main_window_rules.cpp).
    void buildRulesPage();
    QWidget* buildTestPage();
    void updateTestModeUi();
    void retranslateRulesUi();
    void showRulesSubTab(int index);
    void updateQuickStartUi(bool expanded, bool persist);
    void loadPackagesOverview(bool preserveSelection = true);
    void renderPackageList();
    void loadPackageDetail(const std::string& pkgId);
    void renderRuleRows();
    void updateAddRuleFormForType();
    void loadAllowlist();
    void renderAllowlistRows();
    void updateAllowAddFormForType();
    void onTogglePackageForProfile(const std::string& pkgId, bool enabled);
    void movePackage(const std::string& pkgId, int delta);
    void onNewPackage();
    void onRenamePackage();
    void onDuplicatePackage();
    void onDeletePackage();
    void onAddBuiltinPackages();
    void onExportPackage();
    void onImportPackage();
    void onAddRuleFromForm();
    void onToggleAllowlistMaster(bool on);
    void onAddAllowlistFromForm();
    void onRunTestRules();
    void onToggleDisabledPackagesGroup();
    bool isRulesRowEditing() const;
    QString packageDisplayName(const json& meta) const;
    QString packageDescriptionText(const json& meta) const;
    QString ruleDisplayName(const json& r) const;
    bool ruleApiGet(const std::wstring& path, json& out);
    bool ruleApiPost(const std::wstring& path, const json& body, json& out, bool showError = true);
    bool ruleApiPut(const std::wstring& path, const json& body, json& out, bool showError = true);
    bool ruleApiDelete(const std::wstring& path, json& out, bool showError = true);
    std::wstring rulesProfileWid() const;

    AppState* appState_ = nullptr;
    TrayIcon* tray_ = nullptr;
    TranslatorLoader* translator_ = nullptr;

    QStackedLayout* centralStack_ = nullptr;
    QStackedWidget* mainTabsStack_ = nullptr;
    QWidget* settingsPage_ = nullptr;
    QLabel* settingsTitleLabel_ = nullptr;
    QWidget* sidebarPanel_ = nullptr;
    int activeMainTab_ = 0;
    int lastContentTab_ = 0;

    QPushButton* topProxyBtn_ = nullptr;
    QPushButton* topRulesBtn_ = nullptr;
    QPushButton* topAiBtn_ = nullptr;
    QPushButton* topTestBtn_ = nullptr;
    QPushButton* topActivityBtn_ = nullptr;

    QLabel* profilesHeader_ = nullptr;
    QListWidget* profileList_ = nullptr;
    QPushButton* addProfileBtn_ = nullptr;
    QPushButton* removeProfileBtn_ = nullptr;
    QPushButton* settingsBtn_ = nullptr;
    QPushButton* reportProblemBtn_ = nullptr;

    QLabel* quickStep1Label_ = nullptr;
    QLabel* quickStep2Label_ = nullptr;
    QLabel* quickStep3Label_ = nullptr;
    QPushButton* quickStartToggleBtn_ = nullptr;
    QLabel* quickStartTitleLabel_ = nullptr;
    QWidget* quickStartBody_ = nullptr;
    bool quickStartExpanded_ = true;
    bool quickStartLoaded_ = false;
    bool uiSettingsGuard_ = false;

    QLabel* aliasLabel_ = nullptr;
    QLabel* portLabel_ = nullptr;
    QLabel* urlLabel_ = nullptr;
    QLabel* apiKeyLabel_ = nullptr;
    QLabel* localUrlHint_ = nullptr;
    QLabel* forwardToHint_ = nullptr;
    QLabel* portStatusLabel_ = nullptr;
    QLineEdit* aliasBox_ = nullptr;
    QLineEdit* portBox_ = nullptr;
    QLineEdit* urlBox_ = nullptr;
    QLineEdit* apiKeyBox_ = nullptr;
    QCheckBox* showKeyCheck_ = nullptr;
    QPushButton* copyUrlBtn_ = nullptr;
    QPushButton* saveBtn_ = nullptr;
    QPushButton* discardProxyBtn_ = nullptr;

    QLabel* confidenceLabel_ = nullptr;
    QLabel* detectionDescLabel_ = nullptr;
    QLabel* detectionSlowLabel_ = nullptr;
    AgentToggleSwitch* useAiCheck_ = nullptr;
    QLineEdit* confidenceBox_ = nullptr;
    std::vector<std::pair<std::wstring, QCheckBox*>> piiChecks_;

    QCheckBox* requirePasswordCheck_ = nullptr;

    QLabel* statsLabel_ = nullptr;

    QLabel* matchesDescLabel_ = nullptr;
    QLabel* matchesEmptyLabel_ = nullptr;
    QListWidget* matchesList_ = nullptr;

    QCheckBox* loggingCheck_ = nullptr;
    QCheckBox* showSensitiveCheck_ = nullptr;
    QLabel* logsDisclaimerLabel_ = nullptr;

    AgentToggleSwitch* startOnBootCheck_ = nullptr;
    QComboBox* languageCombo_ = nullptr;
    QPushButton* checkUpdatesBtn_ = nullptr;
    QLabel* updatesVersionLabel_ = nullptr;

    QCheckBox* promptEnabledCheck_ = nullptr;
    QPlainTextEdit* promptEdit_ = nullptr;
    QLabel* promptHintLabel_ = nullptr;
    QLabel* promptStatusLabel_ = nullptr;
    QPushButton* promptSaveBtn_ = nullptr;
    QPushButton* promptDiscardBtn_ = nullptr;
    QPushButton* promptResetBtn_ = nullptr;

    AppUpdateManager* updateMgr_ = nullptr;

    QWidget* lockOverlay_ = nullptr;
    QLineEdit* unlockBox_ = nullptr;
    QLabel* unlockError_ = nullptr;

    QDialog* modelDialog_ = nullptr;
    QLabel* modelStatusLabel_ = nullptr;
    QProgressBar* modelProgress_ = nullptr;
    QPushButton* modelRetryBtn_ = nullptr;

    json profiles_ = json::array();
    uint64_t prevProfilesRevision_ = UINT64_MAX;
    bool loading_ = false;
    bool dirty_ = false;        // Proxy connection card has uncommitted edits
    bool promptDirty_ = false;
    std::string promptLoadedId_;
    bool reloadingProfiles_ = false;
    bool reloadPending_ = false;
    bool quitting_ = false;
    bool lockEnforcedOnce_ = false;

    QTimer* inactivityTimer_ = nullptr;
    QTimer* lockRetryTimer_ = nullptr;
    QTimer* portStatusTimer_ = nullptr;

    // Rules tab state and widgets.
    QWidget* rulesPage_ = nullptr;
    QPushButton* rulesPackagesSubBtn_ = nullptr;
    QPushButton* rulesAllowlistSubBtn_ = nullptr;
    QStackedWidget* rulesSubStack_ = nullptr;
    int rulesSubTab_ = 0;

    QLineEdit* packageSearchBox_ = nullptr;
    QWidget* packageListRowsWidget_ = nullptr;
    QVBoxLayout* packageListLayout_ = nullptr;
    QPushButton* disabledGroupBtn_ = nullptr;
    QPushButton* newPackageBtn_ = nullptr;
    QPushButton* addBuiltinBtn_ = nullptr;
    QPushButton* importPackageBtn_ = nullptr;
    QPushButton* exportPackageBtn_ = nullptr;
    QLabel* rulesScopeLabel_ = nullptr;

    QLabel* pkgTitleLabel_ = nullptr;
    QLabel* pkgMetaLabel_ = nullptr;
    QLineEdit* pkgDescBox_ = nullptr;
    QLabel* rulesCountTitleLabel_ = nullptr;
    QPushButton* renamePackageBtn_ = nullptr;
    QPushButton* duplicatePackageBtn_ = nullptr;
    QPushButton* deletePackageBtn_ = nullptr;

    QWidget* ruleRowsWidget_ = nullptr;
    QVBoxLayout* ruleRowsLayout_ = nullptr;
    QLabel* addToLabel_ = nullptr;
    QRadioButton* addRuleTypeKeyword_ = nullptr;
    QRadioButton* addRuleTypeRegex_ = nullptr;
    QLineEdit* newRuleValueBox_ = nullptr;
    QLineEdit* newRuleNameBox_ = nullptr;
    QCheckBox* newRuleCaseCheck_ = nullptr;
    QCheckBox* newRuleWholeWordCheck_ = nullptr;
    QPushButton* addRuleBtn_ = nullptr;
    QPushButton* addRuleToggleBtn_ = nullptr;
    QWidget* addCard_ = nullptr;
    bool addRuleExpanded_ = false;
    QLabel* rulesStatusLabel_ = nullptr;

    QCheckBox* allowMasterCheck_ = nullptr;
    QLabel* allowOffStatusLabel_ = nullptr;
    QRadioButton* allowTypeKeyword_ = nullptr;
    QRadioButton* allowTypeRegex_ = nullptr;
    QLineEdit* allowNewValueBox_ = nullptr;
    QLineEdit* allowNewNameBox_ = nullptr;
    QCheckBox* allowNewCaseCheck_ = nullptr;
    QCheckBox* allowNewWholeCheck_ = nullptr;
    QPushButton* allowAddBtn_ = nullptr;
    QWidget* allowRowsWidget_ = nullptr;
    QVBoxLayout* allowRowsLayout_ = nullptr;

    QPlainTextEdit* testInputEdit_ = nullptr;
    QPushButton* testRunBtn_ = nullptr;
    QPushButton* testClearBtn_ = nullptr;
    QPushButton* testCopyBtn_ = nullptr;
    QPlainTextEdit* testOutputEdit_ = nullptr;
    QLabel* testSummaryLabel_ = nullptr;
    QPushButton* testModeRulesBtn_ = nullptr;
    QPushButton* testModeModelBtn_ = nullptr;
    QPushButton* testModeAllBtn_ = nullptr;
    QLabel* testScopeLabel_ = nullptr;
    int testMode_ = 0;

    json packagesOverview_ = json::array();
    std::string selectedPackageId_;
    json packageDetailMeta_ = json::object();
    json packageDetailRules_ = json::array();
    json allowlistEntries_ = json::array();
    bool allowlistEnabled_ = true;
    bool disabledPackagesExpanded_ = false;
    bool rulesLoading_ = false;
};
