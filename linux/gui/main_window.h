#pragma once

// Linux mirror of windows/MainWindow + HomePage: a single window with a
// profile sidebar and per-profile cards on page 0 (quick start, profile,
// regex, keywords, AI detection, statistics, session redactions, prompt),
// a global Settings page in the right-pane stack (language, start on
// boot, password, logs, updates), lock overlay at central index 1, the blocking
// model-download dialog, close-to-tray and the inactivity re-lock. All strings go through tr(); retranslateUi()
// applies language changes live (TranslatorLoader drives
// QEvent::LanguageChange).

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

    // Show/raise the window and enforce the lock state (tray Open, launch).
    void openWindow();

public slots:
    // Tray menu entry points.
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

    void onAddRegex();
    void onAddKeyword();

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
    // Loading/saving
    void reloadProfiles(bool keepSelection);
    void loadProfileIntoForm(int index);
    json gatherProfileFromForm();
    bool validateForm(QString& error, bool& httpWarning);
    QString selectedProfileId() const;
    json* selectedProfile();
    // Pending-edit protection (Windows HomePage formDirty_ parity): the four
    // profile text fields keep uncommitted edits until the user Saves. A row
    // mutation that rebuilds the whole form (reloadProfiles) must preserve
    // them, so snapshot the fields before the reload and restore them after:
    // savePendingFormText returns false when the form is clean (nothing to
    // restore, and the reload's values are authoritative).
    std::array<QString, 4> savePendingFormText() const;
    void restorePendingFormText(const std::array<QString, 4>& fields,
        bool wasDirty);

    // Lock overlay
    void ensureLockState(bool allowPrompt);
    void showLockOverlay();
    void hideLockOverlay();
    bool isProtected() const;   // settings.masterPasswordEnabled
    bool isUnlocked() const;    // status.unlocked

    // Model download
    void updateModelDownloadDialog();

    // UI construction
    void buildUi();
    void retranslateUi();
    void setCardsEnabled(bool enabled);

    // Colored "Port N is available / already in use" hint under the Port box
    // (mirrors Windows HomePage::UpdateProxyStatus).
    void updatePortStatus();

    // Re-render the Statistics card label from the selected profile's cached
    // stats (mirrors Windows HomePage::UpdateStats). Called by both the status
    // poll and a language change so the localized text follows tr().
    void refreshStats();

    // Make both language selectors (Settings-combo + tray submenu) reflect the
    // same effective tag, so a change from either source is echoed immediately
    // without waiting for the settings-poll round-trip.
    void syncLanguageSelectors(const QString& tag);

    // PII type display label (translated; English source matches the
    // PII_Type_<type> values in the Windows resw catalogs).
    static QString piiTypeLabel(const std::wstring& type);

    AppState* appState_ = nullptr;
    TrayIcon* tray_ = nullptr;
    TranslatorLoader* translator_ = nullptr;

    // Central lock stack: page 0 = content, page 1 = lock overlay. The right
    // pane switches between main cards and Settings; the profile sidebar is
    // hidden while Settings is open (Back restores it and the saved sizes).
    QStackedLayout* centralStack_ = nullptr;
    QStackedWidget* rightStack_ = nullptr;
    QWidget* settingsPage_ = nullptr;
    QLabel* settingsTitleLabel_ = nullptr;
    QWidget* sidebarPanel_ = nullptr;
    QSplitter* mainSplitter_ = nullptr;
    QList<int> splitterSizesBeforeSettings_;

    // Sidebar
    QLabel* profilesHeader_ = nullptr;
    QListWidget* profileList_ = nullptr;
    QPushButton* addProfileBtn_ = nullptr;
    QPushButton* removeProfileBtn_ = nullptr;
    QPushButton* settingsBtn_ = nullptr;
    QPushButton* reportProblemBtn_ = nullptr;

    // Quick start card
    QLabel* quickStep1Label_ = nullptr;
    QLabel* quickStep2Label_ = nullptr;
    QLabel* quickStep3Label_ = nullptr;

    // Profile card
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

    // Detection card
    QLabel* confidenceLabel_ = nullptr;
    QLabel* detectionDescLabel_ = nullptr;
    QLabel* detectionSlowLabel_ = nullptr;
    AgentToggleSwitch* useAiCheck_ = nullptr;
    QLineEdit* confidenceBox_ = nullptr;
    std::vector<std::pair<std::wstring, QCheckBox*>> piiChecks_;

    // Regex / keywords cards (rows owned by layout)
    QLabel* regexDescLabel_ = nullptr;
    QLabel* keywordsDescLabel_ = nullptr;
    QVBoxLayout* regexRows_ = nullptr;
    QVBoxLayout* keywordRows_ = nullptr;
    QLineEdit* newRegexBox_ = nullptr;
    QLineEdit* newKeywordBox_ = nullptr;
    QCheckBox* newKeywordCaseCheck_ = nullptr;

    // Regex / keywords column headers (Windows RegexHeaderGrid / KeywordHeaderGrid).
    QWidget* regexHeader_ = nullptr;
    QLabel* regexEnabledHeader_ = nullptr;
    QLabel* regexPatternHeader_ = nullptr;
    QWidget* keywordHeader_ = nullptr;
    QLabel* keywordEnabledHeader_ = nullptr;
    QLabel* keywordCaseHeader_ = nullptr;
    QLabel* keywordKeywordHeader_ = nullptr;

    // Password card
    QCheckBox* requirePasswordCheck_ = nullptr;

    // Statistics card
    QLabel* statsLabel_ = nullptr;

    // Session redactions card
    QLabel* matchesDescLabel_ = nullptr;
    QLabel* matchesEmptyLabel_ = nullptr;
    QListWidget* matchesList_ = nullptr;

    // Logs card
    QCheckBox* loggingCheck_ = nullptr;
    QCheckBox* showSensitiveCheck_ = nullptr;
    QLabel* logsDisclaimerLabel_ = nullptr;

    // Global Settings cards (on the Settings stack page)
    QCheckBox* startOnBootCheck_ = nullptr;
    QComboBox* languageCombo_ = nullptr;
    QPushButton* checkUpdatesBtn_ = nullptr;
    QLabel* updatesVersionLabel_ = nullptr;
    QLabel* updatesStoreLabel_ = nullptr;

    // Prompt notice card (per-profile, bottom of main page)
    QCheckBox* promptEnabledCheck_ = nullptr;
    QPlainTextEdit* promptEdit_ = nullptr;
    QLabel* promptHintLabel_ = nullptr;
    QLabel* promptStatusLabel_ = nullptr;
    QPushButton* promptSaveBtn_ = nullptr;
    QPushButton* promptResetBtn_ = nullptr;

    // Self-update (Velopack); nullptr in non-self-release builds.
    AppUpdateManager* updateMgr_ = nullptr;

    // Lock overlay widgets
    QWidget* lockOverlay_ = nullptr;
    QLineEdit* unlockBox_ = nullptr;
    QLabel* unlockError_ = nullptr;

    // Model download dialog widgets (a non-dismissible QDialog)
    QDialog* modelDialog_ = nullptr;
    QLabel* modelStatusLabel_ = nullptr;
    QProgressBar* modelProgress_ = nullptr;
    QPushButton* modelRetryBtn_ = nullptr;

    json profiles_ = json::array();
    // Sentinel forces the first settings snapshot to trigger a full profile
    // load (a fresh engine's revision can legitimately be 0).
    uint64_t prevProfilesRevision_ = UINT64_MAX;
    bool loading_ = false;  // suppress dirty-tracking while populating
    bool dirty_ = false;    // form edited since last load/save
    bool promptDirty_ = false; // prompt text edited since last load/save (checkbox saves immediately)
    std::string promptLoadedId_;
    // reloadProfiles re-entry guard: the poll timer (and modal dialogs' nested
    // event loops) can trigger a reload while one is already rebuilding the
    // profile list and rows. Re-entry during that teardown is a use-after-free
    // risk, so a nested call is deferred instead.
    bool reloadingProfiles_ = false;
    bool reloadPending_ = false;
    bool quitting_ = false; // real quit in progress (vs close-to-tray)
    bool lockEnforcedOnce_ = false;

    QTimer* inactivityTimer_ = nullptr;
    QTimer* lockRetryTimer_ = nullptr;
    QTimer* portStatusTimer_ = nullptr;
};
