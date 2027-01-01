#include "main_window.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QAbstractButton>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QFile>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QProxyStyle>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QHideEvent>
#include <QScrollArea>
#include <QShowEvent>
#include <QSplitter>
#include <QStackedLayout>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <regex>

#include "app_state.h"
#include "autostart.h"
#include "agent_toggle_switch.h"
#include "constants.h"
#include "http_server.h"
#include "password_dialog.h"
#include "support_report_dialog.h"
#include "tray_icon.h"
#include "translator_loader.h"
#include "update_manager.h"
#include "utils.h"

using namespace AgentRedactor;

namespace {

QString q(const std::wstring& ws) { return QString::fromStdWString(ws); }
std::wstring w(const QString& s) { return s.toStdWString(); }

// Card container helper: titled group box with a vertical layout. Inner
// spacing/margins come from the app stylesheet (theme.cpp).
QGroupBox* makeCard(const QString& title, QVBoxLayout*& layoutOut, QWidget* parent) {
    auto* box = new QGroupBox(title, parent);
    layoutOut = new QVBoxLayout(box);
    layoutOut->setContentsMargins(0, 0, 0, 0);
    layoutOut->setSpacing(8);
    return box;
}

// Dimmed wrapping help text (styled via the hint property in theme.cpp).
QLabel* makeHint(QWidget* parent) {
    auto* label = new QLabel(parent);
    label->setWordWrap(true);
    label->setProperty("hint", true);
    return label;
}

// Fixed-pitch font for regex/keyword text (Windows uses Consolas 13).
QFont rowFont() {
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPointSize(13);
    return f;
}

// Row column widths shared by the regex/keyword rows and their headers so the
// header labels sit exactly over their columns (Windows: 70px Enabled column,
// 100px Case column — the case toggle button is 90px here).
constexpr int kEnabledColumnWidth = 70;
constexpr int kCaseColumnWidth = 90;

// Dimmed semi-bold column header label (styled via the colHeader property).
QLabel* makeColHeader(QWidget* parent) {
    auto* label = new QLabel(parent);
    label->setProperty("colHeader", true);
    return label;
}

// Modal dialog that cannot be dismissed by the user via Escape, but can be
// hidden programmatically while the main window is closed/minimized to tray.
class NonDismissibleDialog : public QDialog {
public:
    using QDialog::QDialog;

protected:
    void reject() override { /* ignore Escape and any external dismiss request */ }
};

// Menu-style combo popups (SH_ComboBox_Popup=1 on Linux Qt styles) ignore
// maxVisibleItems, grow a 53-item language menu to full screen height over the
// combo, and close on release once Qt's 400ms press guard expires or a >9px
// drift cancels it. Use a bounded list below the combo and consume the release
// belonging to the opening press so only a later click selects/closes.
class ComboListPopupStyle : public QProxyStyle {
public:
    explicit ComboListPopupStyle(QObject* parent = nullptr) : QProxyStyle() {
        setParent(parent);
    }

    int styleHint(StyleHint hint, const QStyleOption* option = nullptr,
        const QWidget* widget = nullptr, QStyleHintReturn* returnData = nullptr) const override {
        if (hint == QStyle::SH_ComboBox_Popup) return 0;
        return QProxyStyle::styleHint(hint, option, widget, returnData);
    }
};

class LanguageComboBox : public QComboBox {
public:
    explicit LanguageComboBox(QWidget* parent = nullptr) : QComboBox(parent) {
        setStyle(new ComboListPopupStyle(this));
        setMaxVisibleItems(10);
    }

    void showPopup() override {
        QComboBox::showPopup();
        openingReleasePending_ = false;
        attachPopupFilters();
    }

    void hidePopup() override {
        openingReleasePending_ = false;
        QComboBox::hidePopup();
    }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        QComboBox::mousePressEvent(event);
        if (event->button() == Qt::LeftButton && view()->isVisible()) {
            openingReleasePending_ = true;
            attachPopupFilters();
        }
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::MouseButtonPress) {
            openingReleasePending_ = false;
        } else if (event->type() == QEvent::MouseButtonRelease && openingReleasePending_) {
            return true;
        }
        return QComboBox::eventFilter(watched, event);
    }

private:
    void attachPopupFilters() {
        if (QWidget* container = view()->window()) container->installEventFilter(this);
        view()->installEventFilter(this);
        view()->viewport()->installEventFilter(this);
    }

    bool openingReleasePending_ = false;
};

} // namespace

MainWindow::MainWindow(AppState* appState, TrayIcon* tray, TranslatorLoader* translator,
    bool trayOnly, QWidget* parent)
    : QMainWindow(parent), appState_(appState), tray_(tray), translator_(translator) {
    setWindowTitle(tr("Agent Redactor"));
    setWindowIcon(QIcon(QStringLiteral(":/app.png")));
    // Never open larger than the available work area: on Wayland an app
    // cannot reposition its own window, so one that opens taller than the
    // screen (900px on a 1280x800 display) loses its title bar off the top
    // edge with no way to drag it back down.
    const QRect avail = QGuiApplication::primaryScreen()
        ? QGuiApplication::primaryScreen()->availableGeometry()
        : QRect(0, 0, 1000, 900);
    resize(std::min(1000, avail.width()), std::min(900, avail.height()));

    buildUi();

    connect(appState_, &AppState::statusUpdated, this, &MainWindow::onStatusUpdated);
    connect(appState_, &AppState::settingsChanged, this, &MainWindow::onSettingsChanged);
    connect(appState_, &AppState::modelDownloadChanged, this, &MainWindow::onModelDownloadChanged);
    connect(appState_, &AppState::connectionLost, this, &MainWindow::onConnectionLost);
    connect(tray_, &TrayIcon::languageChangeRequested, this, [this](const QString& tag) {
        // Apply immediately so the UI switches without waiting for the
        // settings-poll round-trip; the poll later reconciles the persisted
        // tag (no restart, unlike Windows).
        translator_->applyLanguage(tag);
        syncLanguageSelectors(tag);
        appState_->client().PutSetting(L"appLanguage", tag.toStdString());
    });

    // 10-minute inactivity re-lock, reset by any key/mouse activity (mirrors
    // the Windows message-filter timer).
    inactivityTimer_ = new QTimer(this);
    inactivityTimer_->setSingleShot(true);
    inactivityTimer_->setInterval(10 * 60 * 1000);
    connect(inactivityTimer_, &QTimer::timeout, this, [this] {
        if (isProtected() && isUnlocked()) appState_->client().Lock();
    });
    qApp->installEventFilter(this);

    // The settings snapshot may not have arrived yet when the window first
    // shows; retry the lock enforcement every second until it has (mirrors
    // MainWindow::EnsureLockState's DispatcherQueue retry).
    lockRetryTimer_ = new QTimer(this);
    lockRetryTimer_->setInterval(1000);
    connect(lockRetryTimer_, &QTimer::timeout, this, [this] { ensureLockState(false); });
    lockRetryTimer_->start();

    // Shutdown (engine stop/lock decision) on every quit path: tray/menu Quit,
    // window close in control-panel mode, SIGTERM.
    connect(qApp, &QApplication::aboutToQuit, this, [this] {
        appState_->Shutdown(isProtected());
    });

    // Self-update (Velopack self-release builds only): startup check plus the
    // Settings-card button. Restart prompt mirrors Windows: "later" default.
    if (AppUpdateManager::IsSelfRelease()) {
        updateMgr_ = new AppUpdateManager(this);
        connect(updateMgr_, &AppUpdateManager::updateDownloaded, this,
            [this](QString version, bool) {
                auto* box = new QMessageBox(QMessageBox::Information,
                    tr("Update ready to install"),
                    tr("Agent Redactor %1 has been downloaded. Restart now to apply the update.").arg(version),
                    QMessageBox::NoButton, this);
                QPushButton* now = box->addButton(tr("Restart now"), QMessageBox::AcceptRole);
                box->addButton(tr("Later"), QMessageBox::RejectRole);
                box->setDefaultButton(qobject_cast<QPushButton*>(box->buttons().last()));
                box->exec();
                if (box->clickedButton() == now) updateMgr_->ApplyAndRestart();
                box->deleteLater();
            });
        connect(updateMgr_, &AppUpdateManager::noUpdateFound, this,
            [this](bool userInitiated) {
                if (userInitiated)
                    QMessageBox::information(this, tr("Check for updates"),
                        tr("You're up to date."));
            });
        connect(updateMgr_, &AppUpdateManager::checkFailed, this,
            [this](QString, bool userInitiated) {
                if (userInitiated)
                    QMessageBox::warning(this, tr("Check for updates"),
                        tr("Couldn't check for updates. Try again later."));
            });
        // The Velopack updater is already waiting for this process to exit;
        // skip the quit confirmation and shut down immediately. Stop the engine
        // synchronously so the updater's 60-second wait is never starved, and
        // arm a watchdog that force-exits if Qt's event loop does not wind down
        // promptly (e.g. a stuck signal handler or modal dialog).
        connect(updateMgr_, &AppUpdateManager::restartRequested, this, [this] {
            quitting_ = true;
            qInfo("[MainWindow] Restart requested; stopping engine and quitting");
            // aboutToQuit also calls Shutdown, but do it now so the updater sees
            // the process exit quickly. Pass false: do not leave the engine
            // running/locked during an update restart.
            appState_->Shutdown(false);
            QApplication::quit();
            // If the event loop is stuck and the process is still alive after a
            // short grace period, exit hard so Velopack can swap the AppImage.
            QTimer::singleShot(3000, this, [] {
                qWarning("[MainWindow] Forced exit after update-restart timeout");
                std::_Exit(0);
            });
        });
        QTimer::singleShot(0, this, [this] { updateMgr_->CheckForUpdates(false); });
    }

    if (!trayOnly || !tray_->available()) {
        // Control-panel fallback: without a tray a hidden window would leave
        // the user with no UI at all, so --tray-only is ignored there.
        openWindow();
    }
}

// ---------------------------------------------------------------------------
// UI construction
// ---------------------------------------------------------------------------

namespace {
QScrollArea* makeShellScrollPage(QWidget* inner, QWidget* parent) {
    auto* scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    // Pin scrollbars so Qt's AT-SPI bridge never exposes an unstable child set.
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(inner);
    return scroll;
}

QWidget* makePageHost(QVBoxLayout*& layoutOut, QWidget* parent) {
    auto* w = new QWidget(parent);
    layoutOut = new QVBoxLayout(w);
    layoutOut->setContentsMargins(22, 16, 22, 16);
    layoutOut->setSpacing(14);
    return w;
}
} // namespace

void MainWindow::buildUi() {
    auto* central = new QWidget(this);
    centralStack_ = new QStackedLayout(central);

    // ---- Page 0: persistent top-tab shell ----
    auto* content = new QWidget(central);
    auto* contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(0);

    // Top bar (covered by lockOverlay_ at centralStack_ index 1).
    auto* topBar = new QWidget(content);
    topBar->setObjectName(QStringLiteral("topTabBar"));
    topBar->setAccessibleName(QStringLiteral("topTabBar"));
    auto* topBarLayout = new QHBoxLayout(topBar);
    topBarLayout->setContentsMargins(12, 8, 12, 4);
    topBarLayout->setSpacing(6);

    topProxyBtn_ = new QPushButton(topBar);
    topProxyBtn_->setObjectName(QStringLiteral("topTabProxy"));
    topRulesBtn_ = new QPushButton(topBar);
    topRulesBtn_->setObjectName(QStringLiteral("topTabRules"));
    topAiBtn_ = new QPushButton(topBar);
    topAiBtn_->setObjectName(QStringLiteral("topTabAIDetection"));
    topTestBtn_ = new QPushButton(topBar);
    topTestBtn_->setObjectName(QStringLiteral("topTabTest"));
    topActivityBtn_ = new QPushButton(topBar);
    topActivityBtn_->setObjectName(QStringLiteral("topTabActivity"));
    settingsBtn_ = new QPushButton(topBar);
    settingsBtn_->setObjectName(QStringLiteral("settingsButton"));
    reportProblemBtn_ = new QPushButton(topBar);
    reportProblemBtn_->setObjectName(QStringLiteral("reportProblemButton"));
    for (auto* b : {topProxyBtn_, topRulesBtn_, topAiBtn_, topTestBtn_, topActivityBtn_, settingsBtn_}) {
        b->setProperty("topTab", true);
        b->setProperty("sel", false);
    }

    // Plain (non-checkable) push buttons: Qt maps checkable QPushButton to AT-SPI
    // role "check box", which exposes Toggle instead of Press. Plain buttons give
    // assistive tech the proper button role + Press action and fire `clicked`.
    settingsBtn_->setProperty("topRightTab", true);
    topBarLayout->addWidget(topProxyBtn_);
    topBarLayout->addWidget(topRulesBtn_);
    topBarLayout->addWidget(topAiBtn_);
    topBarLayout->addWidget(topTestBtn_);
    topBarLayout->addWidget(topActivityBtn_);
    topBarLayout->addStretch(1);
    topBarLayout->addWidget(settingsBtn_);
    topBarLayout->addWidget(reportProblemBtn_);
    contentLayout->addWidget(topBar);

    connect(topProxyBtn_, &QPushButton::clicked, this, [this] { selectMainTab(0); });
    connect(topRulesBtn_, &QPushButton::clicked, this, [this] { selectMainTab(1); });
    connect(topAiBtn_, &QPushButton::clicked, this, [this] { selectMainTab(2); });
    connect(topTestBtn_, &QPushButton::clicked, this, [this] { selectMainTab(3); });
    connect(topActivityBtn_, &QPushButton::clicked, this, [this] { selectMainTab(4); });
    connect(settingsBtn_, &QPushButton::clicked, this, &MainWindow::onOpenSettings);
    connect(reportProblemBtn_, &QPushButton::clicked, this, &MainWindow::onReportProblem);

    auto* body = new QWidget(content);
    auto* bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);

    // Compact left profile rail (fixed 195 px like Windows HomePage.xaml).
    auto* sidebar = new QWidget(body);
    sidebarPanel_ = sidebar;
    sidebar->setObjectName(QStringLiteral("sidebar"));
    auto* sidebarLayout = new QVBoxLayout(sidebar);
    profilesHeader_ = new QLabel(sidebar);
    profilesHeader_->setObjectName(QStringLiteral("profilesHeader"));
    sidebarLayout->addWidget(profilesHeader_);
    profileList_ = new QListWidget(sidebar);
    profileList_->setAccessibleName(tr("Profiles"));
    connect(profileList_, &QListWidget::currentRowChanged,
        this, &MainWindow::onProfileSelectionChanged);
    sidebarLayout->addWidget(profileList_);
    auto* sideBtns = new QHBoxLayout;
    addProfileBtn_ = new QPushButton(sidebar);
    removeProfileBtn_ = new QPushButton(sidebar);
    connect(addProfileBtn_, &QPushButton::clicked, this, &MainWindow::onAddProfile);
    connect(removeProfileBtn_, &QPushButton::clicked, this, &MainWindow::onRemoveProfile);
    sideBtns->addWidget(addProfileBtn_);
    sideBtns->addWidget(removeProfileBtn_);
    sidebarLayout->addLayout(sideBtns);
    sidebar->setFixedWidth(195);
    bodyLayout->addWidget(sidebar, 0);

    mainTabsStack_ = new QStackedWidget(body);
    mainTabsStack_->setObjectName(QStringLiteral("mainTabsStack"));
    bodyLayout->addWidget(mainTabsStack_, 1);
    contentLayout->addWidget(body, 1);
    centralStack_->addWidget(content);

    auto markProxyDirty = [this] { if (!loading_) dirty_ = true; };
    auto autosaveAi = [this] { saveAiSettings(); };

    // ================= Page 0: Proxy tab =================
    // Order: collapsible QuickStart instructions above Proxy card, then Prompt card.
    QVBoxLayout* proxyCardsLayout = nullptr;
    auto* proxyHost = makePageHost(proxyCardsLayout, mainTabsStack_);

    QVBoxLayout* profileLayout;
    auto* profileCard = makeCard(QString(), profileLayout, proxyHost);
    profileCard->setObjectName(QStringLiteral("profileCard"));
    auto* profileForm = new QFormLayout;
    aliasLabel_ = new QLabel(profileCard);
    portLabel_ = new QLabel(profileCard);
    urlLabel_ = new QLabel(profileCard);
    apiKeyLabel_ = new QLabel(profileCard);
    aliasBox_ = new QLineEdit(profileCard);
    portBox_ = new QLineEdit(profileCard);
    urlBox_ = new QLineEdit(profileCard);
    portBox_->setLayoutDirection(Qt::LeftToRight);
    urlBox_->setLayoutDirection(Qt::LeftToRight);
    apiKeyBox_ = new QLineEdit(profileCard);
    apiKeyBox_->setEchoMode(QLineEdit::Password);
    profileForm->addRow(aliasLabel_, aliasBox_);
    auto* localUrlRow = new QWidget(profileCard);
    auto* localUrlLayout = new QHBoxLayout(localUrlRow);
    localUrlLayout->setContentsMargins(0, 0, 0, 0);
    localUrlLayout->addWidget(new QLabel(QStringLiteral("http://localhost:"), localUrlRow));
    portBox_->setFixedWidth(72);
    localUrlLayout->addWidget(portBox_);
    localUrlLayout->addWidget(new QLabel(QStringLiteral("/"), localUrlRow));
    copyUrlBtn_ = new QPushButton(localUrlRow);
    connect(copyUrlBtn_, &QPushButton::clicked, this, &MainWindow::onCopyUrl);
    localUrlLayout->addWidget(copyUrlBtn_);
    localUrlLayout->addStretch();
    profileForm->addRow(portLabel_, localUrlRow);
    localUrlHint_ = makeHint(profileCard);
    profileForm->addRow(localUrlHint_);
    profileForm->addRow(urlLabel_, urlBox_);
    forwardToHint_ = makeHint(profileCard);
    profileForm->addRow(forwardToHint_);
    profileForm->addRow(apiKeyLabel_, apiKeyBox_);
    showKeyCheck_ = new QCheckBox(profileCard);
    connect(showKeyCheck_, &QCheckBox::toggled, this, &MainWindow::onToggleApiKeyVisible);
    profileForm->addRow(QString(), showKeyCheck_);
    profileLayout->addLayout(profileForm);
    connect(aliasBox_, &QLineEdit::textChanged, this, markProxyDirty);
    connect(portBox_, &QLineEdit::textChanged, this, markProxyDirty);
    connect(urlBox_, &QLineEdit::textChanged, this, markProxyDirty);
    connect(apiKeyBox_, &QLineEdit::textChanged, this, markProxyDirty);

    auto* profileBtns = new QHBoxLayout;
    portStatusLabel_ = new QLabel(profileCard);
    portStatusLabel_->setVisible(false);
    saveBtn_ = new QPushButton(profileCard);
    saveBtn_->setProperty("accent", true);
    discardProxyBtn_ = new QPushButton(profileCard);
    discardProxyBtn_->setObjectName(QStringLiteral("discardProxyBtn"));
    connect(saveBtn_, &QPushButton::clicked, this, &MainWindow::onSaveProfile);
    connect(discardProxyBtn_, &QPushButton::clicked, this, [this] {
        dirty_ = false;
        loadProfileIntoForm(profileList_->currentRow());
    });
    profileBtns->addWidget(portStatusLabel_);
    profileBtns->addStretch();
    profileBtns->addWidget(discardProxyBtn_);
    profileBtns->addWidget(saveBtn_);
    profileLayout->addLayout(profileBtns);

    portStatusTimer_ = new QTimer(this);
    portStatusTimer_->setSingleShot(true);
    portStatusTimer_->setInterval(300);
    connect(portStatusTimer_, &QTimer::timeout, this, &MainWindow::updatePortStatus);
    connect(portBox_, &QLineEdit::textChanged, this, [this] { portStatusTimer_->start(); });

    // Collapsible QuickStart instructions card (choice persisted in settings.ui).
    QVBoxLayout* quickCardLayout = nullptr;
    auto* quickStartCard = makeCard(QString(), quickCardLayout, proxyHost);
    quickStartCard->setObjectName(QStringLiteral("quickStartCard"));
    quickStartCard->setProperty("card", true);
    quickStartCard->setAccessibleName(tr("How to use Agent Redactor"));
    auto* quickHeadRow = new QHBoxLayout;
    quickHeadRow->setSpacing(8);
    quickHeadRow->setContentsMargins(0, 0, 0, 0);
    quickStartToggleBtn_ = new QPushButton(quickStartCard);
    quickStartToggleBtn_->setObjectName(QStringLiteral("quickStartToggleBtn"));
    quickStartToggleBtn_->setProperty("compact", true);
    quickStartToggleBtn_->setFixedWidth(32);
    quickStartToggleBtn_->setAccessibleName(tr("How to use Agent Redactor"));
    connect(quickStartToggleBtn_, &QPushButton::clicked, this, [this] {
        updateQuickStartUi(!quickStartExpanded_, true);
    });
    quickStartTitleLabel_ = new QLabel(quickStartCard);
    quickStartTitleLabel_->setProperty("cardTitle", true);
    quickHeadRow->addWidget(quickStartToggleBtn_);
    quickHeadRow->addWidget(quickStartTitleLabel_, 1);
    quickCardLayout->addLayout(quickHeadRow);
    quickStartBody_ = new QWidget(quickStartCard);
    auto* quickBodyLayout = new QVBoxLayout(quickStartBody_);
    quickBodyLayout->setContentsMargins(0, 4, 0, 0);
    quickBodyLayout->setSpacing(6);
    quickStep1Label_ = new QLabel(quickStartBody_);
    quickStep1Label_->setWordWrap(true);
    quickStep2Label_ = new QLabel(quickStartBody_);
    quickStep2Label_->setWordWrap(true);
    quickStep3Label_ = new QLabel(quickStartBody_);
    quickStep3Label_->setWordWrap(true);
    quickBodyLayout->addWidget(quickStep1Label_);
    quickBodyLayout->addWidget(quickStep2Label_);
    quickBodyLayout->addWidget(quickStep3Label_);
    quickCardLayout->addWidget(quickStartBody_);
    proxyCardsLayout->addWidget(quickStartCard);
    proxyCardsLayout->addWidget(profileCard);

    // Prompt card on Proxy tab.
    QVBoxLayout* promptLayout;
    auto* promptCard = makeCard(QString(), promptLayout, proxyHost);
    promptCard->setObjectName(QStringLiteral("promptCard"));
    promptEnabledCheck_ = new QCheckBox(promptCard);
    promptEnabledCheck_->setObjectName(QStringLiteral("promptEnabledCheck"));
    connect(promptEnabledCheck_, &QCheckBox::toggled, this, &MainWindow::onTogglePromptEnabled);
    promptLayout->addWidget(promptEnabledCheck_);
    promptHintLabel_ = makeHint(promptCard);
    promptLayout->addWidget(promptHintLabel_);
    promptEdit_ = new QPlainTextEdit(promptCard);
    promptEdit_->setObjectName(QStringLiteral("promptEdit"));
    promptEdit_->setMinimumHeight(130);
    promptEdit_->setMaximumHeight(340);
    connect(promptEdit_, &QPlainTextEdit::textChanged, this, [this] {
        if (!loading_) promptDirty_ = true;
    });
    promptLayout->addWidget(promptEdit_);
    auto* promptBtns = new QHBoxLayout;
    promptSaveBtn_ = new QPushButton(promptCard);
    promptSaveBtn_->setObjectName(QStringLiteral("promptSaveBtn"));
    connect(promptSaveBtn_, &QPushButton::clicked, this, &MainWindow::onSavePrompt);
    promptDiscardBtn_ = new QPushButton(promptCard);
    promptDiscardBtn_->setObjectName(QStringLiteral("promptDiscardBtn"));
    connect(promptDiscardBtn_, &QPushButton::clicked, this, [this] {
        promptDirty_ = false;
        json* p = selectedProfile();
        if (p) {
            loading_ = true;
            promptEdit_->setPlainText(QString::fromStdString(p->value("effective_prompt", std::string())));
            loading_ = false;
        }
        promptStatusLabel_->clear();
    });
    promptResetBtn_ = new QPushButton(promptCard);
    promptResetBtn_->setObjectName(QStringLiteral("promptResetBtn"));
    connect(promptResetBtn_, &QPushButton::clicked, this, &MainWindow::onResetPrompt);
    promptBtns->addWidget(promptSaveBtn_);
    promptBtns->addWidget(promptDiscardBtn_);
    promptBtns->addWidget(promptResetBtn_);
    promptBtns->addStretch();
    promptLayout->addLayout(promptBtns);
    promptStatusLabel_ = makeHint(promptCard);
    promptStatusLabel_->setStyleSheet(QStringLiteral("color: #ff8080;"));
    promptLayout->addWidget(promptStatusLabel_);
    proxyCardsLayout->addWidget(promptCard);
    proxyCardsLayout->addStretch();
    mainTabsStack_->addWidget(makeShellScrollPage(proxyHost, mainTabsStack_));

    // ================= Page 1: Rules tab =================
    buildRulesPage();
    mainTabsStack_->addWidget(rulesPage_);

    // ================= Page 2: AI Detection tab =================
    QVBoxLayout* aiCardsLayout = nullptr;
    auto* aiHost = makePageHost(aiCardsLayout, mainTabsStack_);
    QVBoxLayout* detectionLayout;
    auto* detectionCard = makeCard(QString(), detectionLayout, aiHost);
    detectionCard->setObjectName(QStringLiteral("detectionCard"));
    detectionDescLabel_ = makeHint(detectionCard);
    detectionLayout->addWidget(detectionDescLabel_);
    useAiCheck_ = new AgentToggleSwitch(detectionCard);
    useAiCheck_->setObjectName(QStringLiteral("useAiSwitch"));
    connect(useAiCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (!loading_) useAiCheck_->setText(on ? tr("On") : tr("Off"));
        saveAiSettings();
    });
    detectionLayout->addWidget(useAiCheck_, 0, Qt::AlignLeft);
    detectionSlowLabel_ = makeHint(detectionCard);
    detectionLayout->addWidget(detectionSlowLabel_);
    auto* detectionForm = new QFormLayout;
    confidenceLabel_ = new QLabel(detectionCard);
    confidenceBox_ = new QLineEdit(detectionCard);
    detectionForm->addRow(confidenceLabel_, confidenceBox_);
    detectionLayout->addLayout(detectionForm);
    connect(confidenceBox_, &QLineEdit::editingFinished, this, autosaveAi);
    auto* piiGrid = new QGridLayout;
    int row = 0, col = 0;
    for (const auto& type : DEFAULT_PII_TYPES) {
        auto* check = new QCheckBox(piiTypeLabel(type), detectionCard);
        connect(check, &QCheckBox::toggled, this, autosaveAi);
        piiChecks_.emplace_back(type, check);
        piiGrid->addWidget(check, row, col);
        if (++col == 4) { col = 0; ++row; }
    }
    detectionLayout->addLayout(piiGrid);
    aiCardsLayout->addWidget(detectionCard);
    aiCardsLayout->addStretch();
    mainTabsStack_->addWidget(makeShellScrollPage(aiHost, mainTabsStack_));

    // ================= Page 3: Activity tab =================
    QVBoxLayout* actCardsLayout = nullptr;
    auto* actHost = makePageHost(actCardsLayout, mainTabsStack_);
    QVBoxLayout* statsLayout;
    auto* statsCard = makeCard(QString(), statsLayout, actHost);
    statsCard->setObjectName(QStringLiteral("statsCard"));
    statsLabel_ = new QLabel(statsCard);
    statsLayout->addWidget(statsLabel_);
    auto* clearStatsBtn = new QPushButton(statsCard);
    clearStatsBtn->setObjectName(QStringLiteral("clearStatsBtn"));
    connect(clearStatsBtn, &QPushButton::clicked, this, &MainWindow::onClearStatistics);
    statsLayout->addWidget(clearStatsBtn, 0, Qt::AlignLeft);
    actCardsLayout->addWidget(statsCard);

    QVBoxLayout* matchesLayout2;
    auto* matchesCard = makeCard(QString(), matchesLayout2, actHost);
    matchesCard->setObjectName(QStringLiteral("matchesCard"));
    matchesDescLabel_ = makeHint(matchesCard);
    matchesLayout2->addWidget(matchesDescLabel_);
    matchesEmptyLabel_ = makeHint(matchesCard);
    matchesLayout2->addWidget(matchesEmptyLabel_);
    matchesList_ = new QListWidget(matchesCard);
    matchesList_->setMinimumHeight(120);
    matchesLayout2->addWidget(matchesList_);
    auto* clearMatchesBtn = new QPushButton(matchesCard);
    clearMatchesBtn->setObjectName(QStringLiteral("clearMatchesBtn"));
    connect(clearMatchesBtn, &QPushButton::clicked, this, &MainWindow::onClearMatches);
    matchesLayout2->addWidget(clearMatchesBtn, 0, Qt::AlignLeft);
    actCardsLayout->addWidget(matchesCard);
    actCardsLayout->addStretch();
    mainTabsStack_->addWidget(buildTestPage());
    mainTabsStack_->addWidget(makeShellScrollPage(actHost, mainTabsStack_));

    // ---- Page 1 of centralStack_: lock overlay (covers top bar too) ----
    lockOverlay_ = new QWidget(central);
    lockOverlay_->setStyleSheet(QStringLiteral("background-color: #202020; color: white;"));
    auto* overlayOuter = new QVBoxLayout(lockOverlay_);
    overlayOuter->addStretch();
    auto* overlayBox = new QVBoxLayout;
    overlayBox->setSpacing(12);
    auto* lockTitle = new QLabel(lockOverlay_);
    lockTitle->setObjectName(QStringLiteral("lockTitle"));
    lockTitle->setAlignment(Qt::AlignCenter);
    auto f = lockTitle->font();
    f.setPointSize(16);
    f.setBold(true);
    lockTitle->setFont(f);
    overlayBox->addWidget(lockTitle);
    unlockBox_ = new QLineEdit(lockOverlay_);
    unlockBox_->setEchoMode(QLineEdit::Password);
    unlockBox_->setMaximumWidth(300);
    connect(unlockBox_, &QLineEdit::returnPressed, this, &MainWindow::onUnlockClicked);
    overlayBox->addWidget(unlockBox_, 0, Qt::AlignHCenter);
    unlockError_ = new QLabel(lockOverlay_);
    unlockError_->setStyleSheet(QStringLiteral("color: #ff8080"));
    unlockError_->setAlignment(Qt::AlignCenter);
    unlockError_->setVisible(false);
    overlayBox->addWidget(unlockError_);
    auto* unlockBtn = new QPushButton(lockOverlay_);
    unlockBtn->setObjectName(QStringLiteral("unlockBtn"));
    unlockBtn->setMaximumWidth(300);
    connect(unlockBtn, &QPushButton::clicked, this, &MainWindow::onUnlockClicked);
    overlayBox->addWidget(unlockBtn, 0, Qt::AlignHCenter);
    overlayOuter->addLayout(overlayBox);
    overlayOuter->addStretch();
    centralStack_->addWidget(lockOverlay_);

    // ================= Page 4: Settings tab =================
    settingsPage_ = new QWidget(mainTabsStack_);
    settingsPage_->setObjectName(QStringLiteral("settingsPage"));
    auto* settingsOuter = new QVBoxLayout(settingsPage_);
    settingsOuter->setContentsMargins(0, 0, 0, 0);
    settingsOuter->setSpacing(0);

    auto* settingsTopBar = new QHBoxLayout;
    settingsTopBar->setContentsMargins(16, 8, 16, 4);
    auto* settingsBackBtn = new QPushButton(settingsPage_);
    settingsBackBtn->setObjectName(QStringLiteral("settingsBackButton"));
    settingsBackBtn->setVisible(false); // Settings is a top-right tab; Back removed in Phase 1.
    connect(settingsBackBtn, &QPushButton::clicked, this, &MainWindow::onCloseSettings);
    settingsTitleLabel_ = new QLabel(settingsPage_);
    settingsTitleLabel_->setObjectName(QStringLiteral("settingsPageTitle"));
    QFont settingsTitleFont = settingsTitleLabel_->font();
    settingsTitleFont.setBold(true);
    settingsTitleFont.setPointSize(14);
    settingsTitleLabel_->setFont(settingsTitleFont);
    settingsTopBar->addWidget(settingsTitleLabel_);
    settingsTopBar->addStretch();
    settingsOuter->addLayout(settingsTopBar);

    auto* settingsScroll = new QScrollArea(settingsPage_);
    settingsScroll->setWidgetResizable(true);
    settingsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    settingsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* settingsHost = new QWidget(settingsScroll);
    auto* settingsCardsLayout = new QVBoxLayout(settingsHost);
    settingsCardsLayout->setContentsMargins(22, 16, 22, 16);
    settingsCardsLayout->setSpacing(16);

    QVBoxLayout* languageLayout;
    auto* languageCard = makeCard(QString(), languageLayout, settingsHost);
    languageCard->setObjectName(QStringLiteral("languageCard"));
    languageCombo_ = new LanguageComboBox(languageCard);
    languageCombo_->setObjectName(QStringLiteral("languageCombo"));
    languageCombo_->addItem(QString(), QString());
    for (const auto& lang : SUPPORTED_LANGUAGES) {
        languageCombo_->addItem(QString::fromStdWString(lang.nativeName),
            QString::fromStdWString(lang.tag));
    }
    connect(languageCombo_, &QComboBox::activated, this, &MainWindow::onLanguageSelected);
    languageLayout->addWidget(languageCombo_);
    settingsCardsLayout->addWidget(languageCard);

    QVBoxLayout* bootLayout;
    auto* bootCard = makeCard(QString(), bootLayout, settingsHost);
    bootCard->setObjectName(QStringLiteral("startOnBootCard"));
    startOnBootCheck_ = new AgentToggleSwitch(bootCard);
    startOnBootCheck_->setObjectName(QStringLiteral("startOnBootToggle"));
    connect(startOnBootCheck_, &QCheckBox::toggled, this, [this](bool on) {
        startOnBootCheck_->setText(on ? tr("On") : tr("Off"));
        onStartOnBootToggled(on);
    });
    bootLayout->addWidget(startOnBootCheck_, 0, Qt::AlignLeft);
    settingsCardsLayout->addWidget(bootCard);

    QVBoxLayout* passwordLayout;
    auto* passwordCard = makeCard(QString(), passwordLayout, settingsHost);
    passwordCard->setObjectName(QStringLiteral("passwordCard"));
    requirePasswordCheck_ = new QCheckBox(passwordCard);
    connect(requirePasswordCheck_, &QCheckBox::toggled, this, &MainWindow::onRequirePasswordToggled);
    passwordLayout->addWidget(requirePasswordCheck_);
    settingsCardsLayout->addWidget(passwordCard);

    QVBoxLayout* logsLayout;
    auto* logsCard = makeCard(QString(), logsLayout, settingsHost);
    logsCard->setObjectName(QStringLiteral("logsCard"));
    loggingCheck_ = new QCheckBox(logsCard);
    connect(loggingCheck_, &QCheckBox::toggled, this, &MainWindow::onLoggingToggled);
    showSensitiveCheck_ = new QCheckBox(logsCard);
    connect(showSensitiveCheck_, &QCheckBox::toggled, this, &MainWindow::onShowSensitiveToggled);
    logsLayout->addWidget(loggingCheck_);
    logsLayout->addWidget(showSensitiveCheck_);
    auto* logBtns = new QHBoxLayout;
    auto* openLogBtn = new QPushButton(logsCard);
    openLogBtn->setObjectName(QStringLiteral("openLogBtn"));
    connect(openLogBtn, &QPushButton::clicked, this, &MainWindow::onOpenLog);
    auto* openFolderBtn = new QPushButton(logsCard);
    openFolderBtn->setObjectName(QStringLiteral("openFolderBtn"));
    connect(openFolderBtn, &QPushButton::clicked, this, &MainWindow::onOpenLogFolder);
    auto* clearLogsBtn = new QPushButton(logsCard);
    clearLogsBtn->setObjectName(QStringLiteral("clearLogsBtn"));
    connect(clearLogsBtn, &QPushButton::clicked, this, &MainWindow::onClearLogs);
    logBtns->addWidget(openLogBtn);
    logBtns->addWidget(openFolderBtn);
    logBtns->addWidget(clearLogsBtn);
    logBtns->addStretch();
    logsLayout->addLayout(logBtns);
    logsDisclaimerLabel_ = makeHint(logsCard);
    logsLayout->addWidget(logsDisclaimerLabel_);
    settingsCardsLayout->addWidget(logsCard);

    QVBoxLayout* updatesLayout;
    auto* updatesCard = makeCard(QString(), updatesLayout, settingsHost);
    updatesCard->setObjectName(QStringLiteral("updatesCard"));
    updatesVersionLabel_ = new QLabel(updatesCard);
    updatesLayout->addWidget(updatesVersionLabel_);
    checkUpdatesBtn_ = new QPushButton(updatesCard);
    checkUpdatesBtn_->setObjectName(QStringLiteral("settingsCheckUpdatesButton"));
    checkUpdatesBtn_->setVisible(AppUpdateManager::IsSelfRelease());
    connect(checkUpdatesBtn_, &QPushButton::clicked, this, [this] {
        if (updateMgr_) updateMgr_->CheckForUpdates(true);
    });
    updatesLayout->addWidget(checkUpdatesBtn_, 0, Qt::AlignLeft);
    settingsCardsLayout->addWidget(updatesCard);

    settingsCardsLayout->addStretch();
    settingsScroll->setWidget(settingsHost);
    settingsOuter->addWidget(settingsScroll);
    mainTabsStack_->addWidget(settingsPage_);

    setCentralWidget(central);
    centralStack_->setCurrentIndex(0);
    selectMainTab(0);

    retranslateUi();
}

void MainWindow::selectMainTab(int index) {
    if (!mainTabsStack_) return;
    index = std::max(0, std::min(5, index));
    if (index != 5) lastContentTab_ = index;
    activeMainTab_ = index;
    mainTabsStack_->setCurrentIndex(index);
    const std::array<QPushButton*, 6> tabs = {topProxyBtn_, topRulesBtn_, topAiBtn_, topTestBtn_, topActivityBtn_, settingsBtn_};
    for (size_t i = 0; i < tabs.size(); ++i) {
        const bool sel = static_cast<int>(i) == index;
        if (tabs[i]->property("sel").toBool() != sel) {
            tabs[i]->setProperty("sel", sel);
            tabs[i]->style()->unpolish(tabs[i]);
            tabs[i]->style()->polish(tabs[i]);
        }
    }
    if (index == 1 && !isRulesRowEditing()) {
        loadPackagesOverview(true);
        loadAllowlist();
    }
    if (index == 3) updateTestModeUi();
}

void MainWindow::saveAiSettings() {
    if (loading_) return;
    QString id = selectedProfileId();
    if (id.isEmpty()) return;
    bool okNum = false;
    double threshold = confidenceBox_->text().toDouble(&okNum);
    if (!okNum || threshold < 0.0 || threshold > 1.0) {
        QMessageBox::warning(this, tr("Validation Error"),
            tr("Confidence threshold must be between 0.0 and 1.0."));
        loadProfileIntoForm(profileList_->currentRow());
        return;
    }
    json types = json::array();
    for (const auto& [type, check] : piiChecks_) {
        if (check->isChecked()) types.push_back(Utils::WideToUtf8(type));
    }
    json body = {
        {"useOpenAIModel", useAiCheck_->isChecked()},
        {"piiConfidenceThreshold", threshold},
        {"enabledPIITypes", types}
    };
    json out;
    if (!appState_->client().PutJson(L"/profiles/" + Utils::Utf8ToWide(id.toStdString()) + L"/ai", body, out)) {
        QMessageBox::warning(this, tr("Validation Error"), q(out.value("message", std::string()).empty() ? L"The engine rejected the AI settings." : Utils::Utf8ToWide(out.value("message", std::string()))));
        loadProfileIntoForm(profileList_->currentRow());
    }
}

void MainWindow::retranslateUi() {
    auto setCardTitle = [this](const char* name, const QString& title) {
        if (auto* g = findChild<QGroupBox*>(QString::fromLatin1(name))) g->setTitle(title);
    };
    setWindowTitle(tr("Agent Redactor"));
    if (auto* qc = findChild<QGroupBox*>(QStringLiteral("quickStartCard"))) { qc->setTitle(QString()); qc->setAccessibleName(tr("How to use Agent Redactor")); }
    setCardTitle("profileCard", tr("API Proxy"));
    setCardTitle("detectionCard", tr("AI Powered Detection Model"));
    setCardTitle("passwordCard", tr("Password"));
    setCardTitle("statsCard", tr("Statistics"));
    setCardTitle("matchesCard", tr("Session Redactions"));
    setCardTitle("logsCard", tr("Logs"));
    setCardTitle("languageCard", tr("Language"));
    setCardTitle("startOnBootCard", tr("Start on Boot"));
    setCardTitle("updatesCard", tr("Updates"));
    setCardTitle("promptCard", tr("Prompt"));

    topProxyBtn_->setText(tr("Proxy"));
    topProxyBtn_->setAccessibleName(tr("Proxy"));
    topRulesBtn_->setText(tr("Rules"));
    topRulesBtn_->setAccessibleName(tr("Rules"));
    topAiBtn_->setText(tr("AI Detection"));
    topAiBtn_->setAccessibleName(tr("AI Detection"));
    topTestBtn_->setText(tr("Test"));
    topTestBtn_->setAccessibleName(tr("Test"));
    topActivityBtn_->setText(tr("Activity"));
    topActivityBtn_->setAccessibleName(tr("Activity"));

    aliasLabel_->setText(tr("Name:"));
    portLabel_->setText(tr("Local URL"));
    urlLabel_->setText(tr("Forward To"));
    apiKeyLabel_->setText(tr("API Key"));
    confidenceLabel_->setText(tr("Confidence threshold:"));

    profilesHeader_->setText(tr("Profiles"));
    quickStep1Label_->setText(tr("1. Configure your profile below (or use the default)"));
    quickStep2Label_->setText(tr("2. Point your LLM client (Claude Code, OpenClaw, etc.) at the Local URL shown below"));
    quickStep3Label_->setText(tr("3. We sit between your client and real API. Everything stays on your machine. Sensitive data is redacted locally before any request leaves your computer ensuring your data never touches our server"));
    localUrlHint_->setText(tr("The address your LLM client points at"));
    forwardToHint_->setText(tr("The real API endpoint that receives your redacted requests"));
    detectionDescLabel_->setText(tr("AI-powered detection runs locally as an additional layer of defense. May miss data or over-redact. Use Regex Patterns and Keywords below for deterministic redaction."));
    detectionSlowLabel_->setText(tr("Expect slightly slower responses when enabled. The model scans every message locally."));
    matchesDescLabel_->setText(tr("Actual redactions detected in the current session."));
    matchesEmptyLabel_->setText(tr("No redactions in current session."));
    logsDisclaimerLabel_->setText(tr("Logs are stored on this PC. Redacted logs may still contain sensitive data that detection missed."));

    aliasBox_->setPlaceholderText(tr("e.g., Work OpenAI"));
    urlBox_->setPlaceholderText(tr("e.g. https://openrouter.ai/api/v1"));

    addProfileBtn_->setText(tr("Add"));
    removeProfileBtn_->setText(tr("Remove"));
    settingsBtn_->setText(tr("Settings"));
    settingsBtn_->setAccessibleName(tr("Settings"));
    reportProblemBtn_->setText(tr("Report a problem"));
    settingsTitleLabel_->setText(tr("Settings"));
    if (auto* back = findChild<QPushButton*>(QStringLiteral("settingsBackButton"))) back->setText(tr("Back"));
    promptEnabledCheck_->setText(tr("Include privacy notice prompt in requests"));
    promptHintLabel_->setText(tr("Sent as a system instruction so the AI understands placeholders and uses them correctly. The default prompt is in English."));
    promptSaveBtn_->setText(tr("Save prompt"));
    if (promptDiscardBtn_) promptDiscardBtn_->setText(tr("Discard"));
    if (discardProxyBtn_) discardProxyBtn_->setText(tr("Discard"));
    promptResetBtn_->setText(tr("Reset to default"));
    promptEdit_->setAccessibleName(tr("Prompt"));
    showKeyCheck_->setText(tr("Show API key"));
    copyUrlBtn_->setText(tr("Copy"));
    saveBtn_->setText(tr("Save"));
    useAiCheck_->setText(useAiCheck_->isChecked() ? tr("On") : tr("Off"));
    useAiCheck_->setAccessibleName(tr("Use AI model for PII detection"));
    requirePasswordCheck_->setText(tr("Require master password"));
    findChild<QPushButton*>(QStringLiteral("clearStatsBtn"))->setText(tr("Clear statistics"));
    findChild<QPushButton*>(QStringLiteral("clearMatchesBtn"))->setText(tr("Clear"));
    loggingCheck_->setText(tr("Enable logging"));
    showSensitiveCheck_->setText(tr("Show sensitive information in logs"));
    findChild<QPushButton*>(QStringLiteral("openLogBtn"))->setText(tr("Open log file"));
    findChild<QPushButton*>(QStringLiteral("openFolderBtn"))->setText(tr("Open folder"));
    findChild<QPushButton*>(QStringLiteral("clearLogsBtn"))->setText(tr("Delete all logs"));
    startOnBootCheck_->setText(startOnBootCheck_->isChecked() ? tr("On") : tr("Off"));
    startOnBootCheck_->setAccessibleName(tr("Start on Boot"));
    languageCombo_->setAccessibleName(tr("Language"));
    languageCombo_->setItemText(0, tr("System default"));
    updatesVersionLabel_->setText(tr("Version %1").arg(QStringLiteral(AR_VERSION_STRING)));
    checkUpdatesBtn_->setText(tr("Check for updates"));
    unlockBox_->setPlaceholderText(tr("Master Password"));
    findChild<QPushButton*>(QStringLiteral("unlockBtn"))->setText(tr("Unlock"));
    if (auto* t = findChild<QLabel*>(QStringLiteral("lockTitle")))
        t->setText(tr("Agent Redactor is locked"));

    profileList_->setAccessibleName(tr("Profiles"));
    aliasBox_->setAccessibleName(tr("Profile name"));
    portBox_->setAccessibleName(tr("Proxy port"));
    urlBox_->setAccessibleName(tr("Forward To URL"));
    apiKeyBox_->setAccessibleName(tr("API key"));
    confidenceBox_->setAccessibleName(tr("Confidence threshold"));
    matchesList_->setAccessibleName(tr("Session redactions"));
    unlockBox_->setAccessibleName(tr("Master password"));

    for (auto& [type, check] : piiChecks_) check->setText(piiTypeLabel(type));

    updateQuickStartUi(quickStartExpanded_, false);
    retranslateRulesUi();
    updatePortStatus();
    refreshStats();
}

QString MainWindow::piiTypeLabel(const std::wstring& type) {
    // English sources match the Windows PII_Type_<type> resw values, so the
    // existing per-language catalogs translate these for free.
    if (type == L"account_number")  return tr("Account number");
    if (type == L"private_address") return tr("Address");
    if (type == L"private_date")    return tr("Date");
    if (type == L"private_email")   return tr("Email");
    if (type == L"private_person")  return tr("Person");
    if (type == L"private_phone")   return tr("Phone");
    if (type == L"private_url")     return tr("URL");
    if (type == L"secret")          return tr("Secret");
    // Unknown future type: raw type name, humanized (English fallback).
    QString s = QString::fromStdWString(type);
    s.replace(QLatin1Char('_'), QLatin1Char(' '));
    if (!s.isEmpty()) s[0] = s[0].toUpper();
    return s;
}

// ---------------------------------------------------------------------------
// Poll-driven refresh
// ---------------------------------------------------------------------------

void MainWindow::onStatusUpdated() {
    statusBar()->clearMessage();

    const json& status = appState_->lastStatus();
    const bool unlocked = status.value("unlocked", true);

    // Lock state: show the overlay when protection is on and the session is
    // locked; the poll also lifts it after an external CLI unlock path.
    if (isProtected() && !unlocked) {
        showLockOverlay();
    } else if (centralStack_->currentIndex() == 1 && (!isProtected() || unlocked)) {
        hideLockOverlay();
    }
    if (unlocked) inactivityTimer_->start();

    // Stats + session matches refresh every tick (Windows: UpdateStats +
    // LoadMatchesList on the same cadence).
    if (json* p = selectedProfile(); p && !dirty_) {
        // Stats change on every proxied request without bumping
        // profilesRevision, so the cached profile json goes stale between
        // reloads; refresh just the stats from the engine.
        json live;
        if (appState_->client().GetProfiles(live) && live.is_array()) {
            const std::string id = (*p).value("id", std::string());
            for (const auto& lp : live) {
                if (lp.value("id", std::string()) == id) {
                    (*p)["stats"] = lp.value("stats", json::object());
                    break;
                }
            }
        }
        refreshStats();

        const std::wstring id = w(QString::fromStdString((*p)["id"].get<std::string>()));
        json matches;
        if (appState_->client().GetMatches(id, matches) && matches.is_array()) {
            matchesList_->clear();
            for (auto it = matches.rbegin(); it != matches.rend(); ++it) {
                const QString line = QStringLiteral("[%1] %2 (%3): %4")
                    .arg(QString::fromStdString(it->value("timestamp", std::string())))
                    .arg(QString::fromStdString(it->value("type", std::string())))
                    .arg(QString::fromStdString(it->value("detail", std::string())))
                    .arg(QString::fromStdString(it->value("matchedText", std::string())));
                matchesList_->addItem(line);
            }
        }
        matchesEmptyLabel_->setVisible(matchesList_->count() == 0);
    }

    // The port verdict depends on the profiles snapshot (cross-profile
    // conflicts) and on proxyRunning, both of which change under the feet of
    // a debounced textChanged evaluation; recompute every poll so the label
    // never stays stale (Windows: UpdateProxyStatus on the same cadence).
    updatePortStatus();
}

void MainWindow::onSettingsChanged() {
    const json& settings = appState_->lastSettings();

    const bool startOnBoot = settings.value("startOnBoot", false);
    {
        QSignalBlocker b(startOnBootCheck_);
        startOnBootCheck_->setChecked(startOnBoot);
        startOnBootCheck_->setText(startOnBoot ? tr("On") : tr("Off"));
    }
    tray_->setStartOnBoot(startOnBoot);

    {
        QSignalBlocker b1(loggingCheck_);
        QSignalBlocker b2(showSensitiveCheck_);
        loggingCheck_->setChecked(settings.value("loggingEnabled", false));
        showSensitiveCheck_->setChecked(settings.value("showSensitive", false));
    }

    translator_->applyLanguage(
        QString::fromStdString(settings.value("appLanguage", std::string())));

    const QString langTag = QString::fromStdString(settings.value("appLanguage", std::string()));
    {
        QSignalBlocker b(languageCombo_);
        const int idx = languageCombo_->findData(langTag);
        languageCombo_->setCurrentIndex(idx < 0 ? 0 : idx);
    }
    tray_->setCurrentLanguage(langTag);

    {
        QSignalBlocker b(requirePasswordCheck_);
        requirePasswordCheck_->setChecked(isProtected());
    }

    if (settings.contains("ui") && settings["ui"].is_object()) {
        const bool qe = settings["ui"].value("quickstart_expanded", true);
        if (qe != quickStartExpanded_) {
            uiSettingsGuard_ = true;
            updateQuickStartUi(qe, false);
            uiSettingsGuard_ = false;
        }
        const bool de = settings["ui"].value("disabled_packages_expanded", false);
        if (de != disabledPackagesExpanded_) {
            disabledPackagesExpanded_ = de;
            if (rulesPage_) {
                retranslateRulesUi();
                renderPackageList();
            }
        }
    }

    const uint64_t revision = settings.value("profilesRevision", uint64_t{0});
    if (revision != prevProfilesRevision_) {
        prevProfilesRevision_ = revision;
        if (!dirty_ && !promptDirty_) reloadProfiles(true);
        if (activeMainTab_ == 1 && rulesPage_ && !isRulesRowEditing()) {
            loadPackagesOverview(true);
            if (rulesSubTab_ == 1) loadAllowlist();
        }
    }

    ensureLockState(false);
}

void MainWindow::onModelDownloadChanged() {
    updateModelDownloadDialog();
}

void MainWindow::onConnectionLost() {
    statusBar()->showMessage(tr("Engine is not running — retrying…"));
}

// ---------------------------------------------------------------------------
// Profiles: load / select / save
// ---------------------------------------------------------------------------

// Snapshot the four profile text fields while the form has uncommitted edits
// (dirty_). reloadProfiles() unconditionally rebuilds the whole form from the
// engine snapshot, which would discard those edits; the row-mutation handlers
// snapshot before their reload and restore afterwards (Windows HomePage
// formDirty_ parity).
std::array<QString, 4> MainWindow::savePendingFormText() const {
    std::array<QString, 4> fields{};
    if (dirty_) {
        fields[0] = aliasBox_->text();
        fields[1] = portBox_->text();
        fields[2] = urlBox_->text();
        fields[3] = apiKeyBox_->text();
    }
    return fields;
}

void MainWindow::restorePendingFormText(const std::array<QString, 4>& fields,
    bool wasDirty) {
    if (!wasDirty) return;
    // Re-apply pending edits over the freshly reloaded values. Only set a
    // field that actually differs, so the textChanged dirty-tracking does not
    // re-mark the form dirty for fields that were never edited.
    if (aliasBox_->text() != fields[0]) aliasBox_->setText(fields[0]);
    if (portBox_->text() != fields[1]) portBox_->setText(fields[1]);
    if (urlBox_->text() != fields[2]) urlBox_->setText(fields[2]);
    if (apiKeyBox_->text() != fields[3]) apiKeyBox_->setText(fields[3]);
}

void MainWindow::reloadProfiles(bool keepSelection) {
    if (reloadingProfiles_) {
        // A reload is already on the stack (e.g. the poll fired inside a
        // nested event loop); run one more pass when it finishes.
        reloadPending_ = true;
        return;
    }
    reloadingProfiles_ = true;
    struct ReloadGuard {
        bool& flag;
        ~ReloadGuard() { flag = false; }
    } guard{reloadingProfiles_};

    json profiles;
    if (!appState_->client().GetProfiles(profiles) || !profiles.is_array()) {
        qWarning("[MainWindow] reloadProfiles: GetProfiles failed");
        return;
    }

    if (profiles.empty()) {
        // Mirror the Windows GUI (HomePage::LoadProfileList): seed a default
        // profile on first run so the user never lands on an empty form.
        const int port = FindAvailablePort(8080, {});
        json profile = {
            {"alias", tr("Default").toStdString()},
            {"upstream_url", ""},
            {"api_key", ""},
            {"port", port > 0 ? port : 8080},
            {"use_openai_model", true},
            {"protocol_mode", "none"},
            {"enabled_pii_types", json::array()},
            {"pii_confidence_threshold", 0.9},
            {"regex_patterns", json::array()},
            {"keywords", json::array()},
            {"stats", {{"total_requests", 0}, {"total_pii_detected", 0},
                       {"total_regex_matches", 0}, {"total_keyword_matches", 0},
                       {"pii_type_breakdown", json::object()}}},
            {"enabled", true},
        };
        for (const auto& t : DEFAULT_PII_TYPES)
            profile["enabled_pii_types"].push_back(Utils::WideToUtf8(t));
        std::wstring id;
        if (appState_->client().PostProfile(profile, id)) {
            // POST /profiles already restarts the listeners engine-side.
            // The re-entry guard defers this to a follow-up pass below.
            reloadProfiles(keepSelection);
        }
    } else {
        const QString previousId = keepSelection ? selectedProfileId() : QString();
        profiles_ = profiles;

        loading_ = true;
        profileList_->clear();
        int selectRow = 0;
        for (size_t i = 0; i < profiles_.size(); ++i) {
            const auto& p = profiles_[i];
            profileList_->addItem(QString::fromStdString(p.value("alias", std::string())));
            if (!previousId.isEmpty() &&
                previousId == QString::fromStdString(p.value("id", std::string()))) {
                selectRow = static_cast<int>(i);
            }
        }
        if (!profiles_.empty()) {
            profileList_->setCurrentRow(selectRow);
            loadProfileIntoForm(selectRow);
        }
        removeProfileBtn_->setEnabled(profiles_.size() > 1);
        loading_ = false;
        dirty_ = false;
    }

    // A nested reload request arrived while this pass was running; do one
    // follow-up pass with fresh data once the guard releases the flag.
    if (reloadPending_) {
        reloadPending_ = false;
        reloadingProfiles_ = false;
        reloadProfiles(keepSelection);
    }
}

void MainWindow::loadProfileIntoForm(int index) {
    if (index < 0 || index >= static_cast<int>(profiles_.size())) return;
    loading_ = true;
    const json& p = profiles_[index];

    aliasBox_->setText(QString::fromStdString(p.value("alias", std::string())));
    portBox_->setText(QString::number(p.value("port", 0)));
    urlBox_->setText(QString::fromStdString(p.value("upstream_url", std::string())));

    const std::wstring id = w(QString::fromStdString(p.value("id", std::string())));
    std::wstring key;
    if (appState_->client().GetApiKey(id, key)) {
        apiKeyBox_->setText(q(key));
    } else {
        apiKeyBox_->setText(QString::fromStdString(p.value("api_key", std::string())));
    }
    apiKeyBox_->setEchoMode(QLineEdit::Password);
    {
        QSignalBlocker b(showKeyCheck_);
        showKeyCheck_->setChecked(false);
    }

    {
        QSignalBlocker b(useAiCheck_);
        useAiCheck_->setChecked(p.value("use_openai_model", true));
    }
    useAiCheck_->setText(useAiCheck_->isChecked() ? tr("On") : tr("Off"));
    confidenceBox_->setText(QString::number(p.value("pii_confidence_threshold", 0.9)));

    const std::vector<std::string> enabledTypes =
        p.value("enabled_pii_types", std::vector<std::string>{});
    for (auto& [type, check] : piiChecks_) {
        QSignalBlocker b(check);
        check->setChecked(std::find(enabledTypes.begin(), enabledTypes.end(),
            Utils::WideToUtf8(type)) != enabledTypes.end());
    }

    const std::string pid = p.value("id", std::string());
    if (pid != promptLoadedId_ || !promptDirty_) {
        QSignalBlocker b1(promptEnabledCheck_);
        QSignalBlocker b2(promptEdit_);
        promptEnabledCheck_->setChecked(p.value("prompt_enabled", true));
        promptEdit_->setPlainText(QString::fromStdString(p.value("effective_prompt", std::string())));
        promptStatusLabel_->clear();
        promptLoadedId_ = pid;
        promptDirty_ = false;
    }

    loading_ = false;
    dirty_ = false;
    updatePortStatus();
}

QString MainWindow::selectedProfileId() const {
    const int row = profileList_->currentRow();
    if (row < 0 || row >= static_cast<int>(profiles_.size())) return {};
    return QString::fromStdString(profiles_[row].value("id", std::string()));
}

json* MainWindow::selectedProfile() {
    const int row = profileList_->currentRow();
    if (row < 0 || row >= static_cast<int>(profiles_.size())) return nullptr;
    return &profiles_[row];
}

void MainWindow::onProfileSelectionChanged() {
    if (!loading_) {
        loadProfileIntoForm(profileList_->currentRow());
        if (rulesPage_ && !isRulesRowEditing()) {
            loadPackagesOverview(true);
            if (rulesSubTab_ == 1) loadAllowlist();
        }
    }
}

bool MainWindow::validateProxyForm(QString& error, bool& httpWarning) {
    httpWarning = false;
    bool ok = false;
    const int port = portBox_->text().toInt(&ok);
    if (!ok || port < 1024 || port > 65535) {
        error = tr("Port must be between 1024 and 65535.");
        return false;
    }
    for (size_t i = 0; i < profiles_.size(); ++i) {
        if (static_cast<int>(i) == profileList_->currentRow()) continue;
        if (profiles_[i].value("port", 0) == port) {
            error = tr("Port %1 is already used by profile '%2'.")
                .arg(port)
                .arg(QString::fromStdString(profiles_[i].value("alias", std::string())));
            return false;
        }
    }

    const QString url = urlBox_->text().trimmed();
    const QUrl parsed(url);
    if (url.isEmpty() ||
        !(url.startsWith(QLatin1String("http://")) || url.startsWith(QLatin1String("https://"))) ||
        parsed.host().isEmpty()) {
        error = tr("Forward To URL must start with http:// or https://.");
        return false;
    }
    if (url.startsWith(QLatin1String("http://")) &&
        parsed.host() != QLatin1String("localhost") &&
        !parsed.host().startsWith(QLatin1String("127."))) {
        httpWarning = true;
    }
    return true;
}

void MainWindow::onSaveProfile() {
    json* p = selectedProfile();
    if (!p) return;

    QString error;
    bool httpWarning = false;
    if (!validateProxyForm(error, httpWarning)) {
        QMessageBox::warning(this, tr("Validation Error"), error);
        dirty_ = false;
        reloadProfiles(true);
        return;
    }
    if (httpWarning) {
        const auto answer = QMessageBox::warning(this, tr("Security Warning"),
            tr("You are using an HTTP (unencrypted) upstream URL. Your API key will be "
               "sent in plaintext over the network."),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) return;
    }

    json body = {
        {"alias", aliasBox_->text().trimmed().toStdString()},
        {"port", portBox_->text().toInt()},
        {"upstreamUrl", urlBox_->text().trimmed().toStdString()},
        {"apiKey", apiKeyBox_->text().trimmed().toStdString()}
    };
    json out;
    if (!appState_->client().PutJson(L"/profiles/" + w(selectedProfileId()) + L"/connection", body, out)) {
        QString msg = q(out.value("message", std::string()).empty()
            ? L"The engine rejected the connection settings."
            : Utils::Utf8ToWide(out.value("message", std::string())));
        QMessageBox::warning(this, tr("Validation Error"), msg);
        dirty_ = false;
        reloadProfiles(true);
        return;
    }
    dirty_ = false;
    reloadProfiles(true);
}

void MainWindow::onAddProfile() {
    // First free port from 8080, excluding ports used by other profiles.
    std::vector<int> exclude;
    for (const auto& p : profiles_) exclude.push_back(p.value("port", 0));
    const int port = FindAvailablePort(8080, exclude);

    json profile = {
        {"alias", tr("Profile %1").arg(profiles_.size() + 1).toStdString()},
        {"upstream_url", ""},
        {"api_key", ""},
        {"port", port},
        {"use_openai_model", true},
        {"protocol_mode", "none"},
        {"enabled_pii_types", json::array()},
        {"pii_confidence_threshold", 0.9},
        {"regex_patterns", json::array()},
        {"keywords", json::array()},
        {"stats", {{"total_requests", 0}, {"total_pii_detected", 0},
                   {"total_regex_matches", 0}, {"total_keyword_matches", 0},
                   {"pii_type_breakdown", json::object()}}},
        {"enabled", true},
    };
    for (const auto& t : DEFAULT_PII_TYPES) profile["enabled_pii_types"].push_back(Utils::WideToUtf8(t));

    std::wstring id;
    if (!appState_->client().PostProfile(profile, id)) {
        QMessageBox::warning(this, tr("Error"),
            tr("The engine rejected the new profile."));
        return;
    }
    // POST /profiles already restarts the listeners engine-side.
    dirty_ = false;
    reloadProfiles(false);
    // Select the new profile.
    for (int i = 0; i < profileList_->count(); ++i) {
        if (QString::fromStdString(profiles_[i].value("id", std::string())) == q(id)) {
            profileList_->setCurrentRow(i);
            break;
        }
    }
}

void MainWindow::onRemoveProfile() {
    if (profiles_.size() <= 1) return; // the last profile cannot be deleted
    const auto answer = QMessageBox::question(this, tr("Remove Profile"),
        tr("Are you sure? This operation is permanent."));
    if (answer != QMessageBox::Yes) return;

    if (appState_->client().DeleteProfile(w(selectedProfileId()))) {
        dirty_ = false;
        reloadProfiles(false);
    }
}

void MainWindow::onOpenSettings() {
    selectMainTab(5);
}

void MainWindow::onCloseSettings() {
    selectMainTab(lastContentTab_);
}

namespace {
void refreshProfileEntryInCache(const json& freshArr, const std::string& pid, json& profiles) {
    for (const auto& fp : freshArr) {
        if (fp.value("id", std::string()) == pid) {
            for (auto& p : profiles) {
                if (p.value("id", std::string()) == pid) { p = fp; break; }
            }
            return;
        }
    }
}
} // namespace

void MainWindow::onTogglePromptEnabled(bool checked) {
    if (loading_) return;
    json* p = selectedProfile();
    if (!p) return;
    const std::string pid = p->value("id", std::string());
    json out;
    if (!appState_->client().PutJson(L"/profiles/" + w(selectedProfileId()) + L"/prompt",
            json{{"promptEnabled", checked}}, out)) {
        promptStatusLabel_->setText(tr("Could not save the prompt. The engine did not accept the update."));
        QSignalBlocker b(promptEnabledCheck_);
        promptEnabledCheck_->setChecked(p->value("prompt_enabled", true));
        return;
    }
    json fresh;
    if (appState_->client().GetProfiles(fresh) && fresh.is_array())
        refreshProfileEntryInCache(fresh, pid, profiles_);
    if (!promptDirty_) promptStatusLabel_->clear();
}

void MainWindow::onSavePrompt() {
    json* p = selectedProfile();
    if (!p) return;
    const QString text = promptEdit_->toPlainText();
    if (text.trimmed().isEmpty()) {
        promptStatusLabel_->setText(tr("Prompt text cannot be empty. Use Reset to default to restore the default prompt."));
        return;
    }
    const std::string pid = p->value("id", std::string());
    json out;
    if (!appState_->client().PutJson(L"/profiles/" + w(selectedProfileId()) + L"/prompt",
            json{{"promptCustom", text.toStdString()}}, out)) {
        promptStatusLabel_->setText(tr("Could not save the prompt. The engine did not accept the update."));
        return;
    }
    json fresh;
    if (appState_->client().GetProfiles(fresh) && fresh.is_array())
        refreshProfileEntryInCache(fresh, pid, profiles_);
    promptDirty_ = false;
    promptStatusLabel_->clear();
}

void MainWindow::onResetPrompt() {
    json* p = selectedProfile();
    if (!p) return;
    const auto answer = QMessageBox::question(this, tr("Reset prompt to default?"),
        tr("Replace your custom prompt with the default prompt?"));
    if (answer != QMessageBox::Yes) return;

    const std::string pid = p->value("id", std::string());
    json out;
    if (!appState_->client().PutJson(L"/profiles/" + w(selectedProfileId()) + L"/prompt",
            json{{"promptCustom", std::string()}}, out)) {
        promptStatusLabel_->setText(tr("Could not save the prompt. The engine did not accept the update."));
        return;
    }
    json fresh;
    if (appState_->client().GetProfiles(fresh) && fresh.is_array())
        refreshProfileEntryInCache(fresh, pid, profiles_);
    loading_ = true;
    if (json* np = selectedProfile()) promptEdit_->setPlainText(QString::fromStdString(np->value("effective_prompt", std::string())));
    loading_ = false;
    promptDirty_ = false;
    promptStatusLabel_->clear();
}

void MainWindow::onReportProblem() {
    SupportReportDialog dialog(appState_, this);
    dialog.exec();
}

void MainWindow::onCopyUrl() {
    QGuiApplication::clipboard()->setText(
        QStringLiteral("http://localhost:%1/").arg(portBox_->text()));
    statusBar()->showMessage(tr("Proxy URL copied to clipboard"), 3000);
}

void MainWindow::onToggleApiKeyVisible(bool visible) {
    apiKeyBox_->setEchoMode(visible ? QLineEdit::Normal : QLineEdit::Password);
}

void MainWindow::updatePortStatus() {
    bool ok = false;
    const int port = portBox_->text().toInt(&ok);
    if (!ok || port < 1024 || port > 65535) {
        portStatusLabel_->setVisible(false);
        return;
    }
    // A port owned by another saved profile is always shown as taken,
    // mirroring Windows HomePage::UpdateProxyStatus. This must be checked
    // before the running/availability branch (an external listener would not
    // be caught by the profile loop, and another profile's running proxy would
    // otherwise be reported as "available").
    const int currentRow = profileList_->currentRow();
    for (int i = 0; i < static_cast<int>(profiles_.size()); ++i) {
        if (i == currentRow) continue;
        if (profiles_[i].value("port", 0) == port) {
            portStatusLabel_->setText(tr("Port %1 is already used by profile '%2'.")
                .arg(port)
                .arg(QString::fromStdString(profiles_[i].value("alias", std::string()))));
            portStatusLabel_->setProperty("statusOk", false);
            portStatusLabel_->setProperty("statusErr", true);
            portStatusLabel_->style()->unpolish(portStatusLabel_);
            portStatusLabel_->style()->polish(portStatusLabel_);
            portStatusLabel_->setVisible(true);
            return;
        }
    }
    // A port the engine already listens on (this profile's running proxy)
    // counts as available, mirroring Windows HomePage::UpdateProxyStatus.
    bool running = false;
    for (const auto& sp : appState_->lastStatus().value("profiles", json::array())) {
        if (sp.value("port", 0) == port && sp.value("proxyRunning", false)) {
            running = true;
            break;
        }
    }
    const bool available = running || IsPortAvailable(port);
    portStatusLabel_->setText(available
        ? tr("Port %1 is available").arg(port)
        : tr("Port %1 is already in use").arg(port));
    portStatusLabel_->setProperty("statusOk", available);
    portStatusLabel_->setProperty("statusErr", !available);
    portStatusLabel_->style()->unpolish(portStatusLabel_);
    portStatusLabel_->style()->polish(portStatusLabel_);
    portStatusLabel_->setVisible(true);
}

// ---------------------------------------------------------------------------
// Password card + lock overlay
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Password card + lock overlay
// ---------------------------------------------------------------------------

bool MainWindow::isProtected() const {
    return appState_->lastSettings().value("masterPasswordEnabled", false);
}

bool MainWindow::isUnlocked() const {
    return appState_->lastStatus().value("unlocked", true);
}

void MainWindow::onRequirePasswordToggled(bool checked) {
    if (loading_) return;
    if (checked) {
        PasswordEnableDialog dlg(this);
        if (dlg.exec() != QDialog::Accepted ||
            !appState_->client().EnableMasterPassword(dlg.password().toStdWString())) {
            QSignalBlocker b(requirePasswordCheck_);
            requirePasswordCheck_->setChecked(false);
            return;
        }
        // The session stays unlocked after enabling (Windows parity); the
        // poll picks up masterPasswordEnabled and refreshes the card.
    } else {
        // Disabling strips all protection: unlock first (the engine's disable
        // endpoint requires an unlocked session), then disable.
        PasswordUnlockDialog dlg(this);
        bool unlocked = false;
        for (;;) {
            if (dlg.exec() != QDialog::Accepted) break;
            if (!appState_->client().Unlock(dlg.password().toStdWString())) {
                dlg.setError(tr("Wrong password."));
                continue;
            }
            unlocked = true;
            break;
        }
        if (!unlocked || !appState_->client().DisableMasterPassword()) {
            QSignalBlocker b(requirePasswordCheck_);
            requirePasswordCheck_->setChecked(true);
            return;
        }
    }
}

void MainWindow::ensureLockState(bool allowPrompt) {
    if (appState_->lastSettings().empty()) return; // snapshot not ready; retry timer runs
    lockRetryTimer_->stop();

    if (isProtected() && !isUnlocked()) {
        showLockOverlay();
        if (allowPrompt) unlockBox_->setFocus();
    }
}

void MainWindow::showLockOverlay() {
    if (centralStack_->currentIndex() != 1) {
        unlockBox_->clear();
        unlockError_->setVisible(false);
        centralStack_->setCurrentIndex(1);
    }
}

void MainWindow::hideLockOverlay() {
    const bool wasLocked = centralStack_->currentIndex() == 1;
    if (wasLocked) {
        reloadProfiles(true);
        centralStack_->setCurrentIndex(0);
    }
    inactivityTimer_->start();
}

void MainWindow::onUnlockClicked() {
    const QString password = unlockBox_->text();
    if (password.isEmpty()) return;
    if (appState_->client().Unlock(password.toStdWString())) {
        hideLockOverlay();
    } else {
        unlockError_->setText(tr("Wrong password."));
        unlockError_->setVisible(true);
        unlockBox_->selectAll();
        unlockBox_->setFocus();
    }
}

// ---------------------------------------------------------------------------
// Statistics / matches / logs cards
// ---------------------------------------------------------------------------

void MainWindow::onClearStatistics() {
    json* p = selectedProfile();
    if (!p) return;
    json out;
    if (appState_->client().PostJson(L"/profiles/" + w(selectedProfileId()) + L"/clear-stats", json::object(), out)) {
        (*p)["stats"] = {{"total_requests", 0}, {"total_pii_detected", 0},
            {"total_regex_matches", 0}, {"total_keyword_matches", 0},
            {"pii_type_breakdown", json::object()}};
        refreshStats();
    }
}

void MainWindow::onClearMatches() {
    json* p = selectedProfile();
    if (!p) return;
    if (appState_->client().DeleteMatches(w(selectedProfileId()))) {
        matchesList_->clear();
        matchesEmptyLabel_->setVisible(true);
    }
}

void MainWindow::onLoggingToggled(bool checked) {
    if (loading_) return;
    if (!appState_->client().PutSetting(L"loggingEnabled", checked)) {
        QSignalBlocker b(loggingCheck_);
        loggingCheck_->setChecked(!checked);
    }
}

void MainWindow::onShowSensitiveToggled(bool checked) {
    if (loading_) return;
    if (checked) {
        const auto answer = QMessageBox::warning(this, tr("Show sensitive information"),
            tr("Sensitive logging writes raw, unredacted values (including API keys) to the "
               "log. Only enable it while debugging."),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            QSignalBlocker b(showSensitiveCheck_);
            showSensitiveCheck_->setChecked(false);
            return;
        }
    }
    if (!appState_->client().PutSetting(L"showSensitive", checked)) {
        // The engine refuses to arm sensitive logging while logging is off.
        QSignalBlocker b(showSensitiveCheck_);
        showSensitiveCheck_->setChecked(false);
        statusBar()->showMessage(tr("Enable logging first."), 3000);
    }
}

void MainWindow::onOpenLog() {
    const auto logPath = appState_->configDir() / "agent_redactor.log";
    QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(logPath.string())));
}

void MainWindow::onOpenLogFolder() {
    QDesktopServices::openUrl(
        QUrl::fromLocalFile(QString::fromStdString(appState_->configDir().string())));
}

void MainWindow::onClearLogs() {
    const auto answer = QMessageBox::question(this, tr("Delete all logs?"),
        tr("This will permanently delete the current log file and all archived session "
           "logs. This cannot be undone."));
    if (answer != QMessageBox::Yes) return;

    // Same files the Windows GUI deletes directly on disk.
    appState_->client().DeleteLogs();
    std::error_code ec;
    std::filesystem::remove(appState_->configDir() / "agent_redactor.log", ec);
    std::filesystem::remove(appState_->configDir() / "support_diagnostics.json", ec);
    std::filesystem::remove(appState_->configDir() / "support_diagnostics.previous.json", ec);
    const auto sessions = appState_->configDir() / "sessions";
    if (std::filesystem::exists(sessions)) {
        for (const auto& entry : std::filesystem::directory_iterator(sessions)) {
            std::filesystem::remove(entry.path(), ec);
        }
    }
}

// ---------------------------------------------------------------------------
// Settings card / tray
// ---------------------------------------------------------------------------

void MainWindow::onStartOnBootToggled(bool checked) {
    if (loading_) return;
    if (appState_->client().PutSetting(L"startOnBoot", checked)) {
        Autostart::SetEnabled(checked);
        tray_->setStartOnBoot(checked);
    } else {
        QSignalBlocker b(startOnBootCheck_);
        startOnBootCheck_->setChecked(!checked);
        startOnBootCheck_->setText(!checked ? tr("On") : tr("Off"));
    }
}

void MainWindow::onLanguageSelected(int index) {
    if (loading_) return;
    // Empty data = "System default"; the engine resolves it from the OS
    // locale. Apply immediately so the UI switches without waiting for the
    // settings-poll round-trip; the poll later re-applies the persisted tag.
    const QString tag = languageCombo_->itemData(index).toString();
    translator_->applyLanguage(tag);
    syncLanguageSelectors(tag);
    appState_->client().PutSetting(L"appLanguage", tag.toStdString());
}

void MainWindow::refreshStats() {
    // Mirrors Windows HomePage::UpdateStats: localize "Requests: ..." with
    // the selected profile's stats. The status poll refreshes (*p)["stats"]
    // just before calling this; a language change re-renders the cached
    // numbers so the format string follows tr() even if no new tick arrives.
    json* p = selectedProfile();
    if (!p) return;
    const json& st = (*p)["stats"];
    statsLabel_->setText(tr("Requests: %1   PII: %2   Regex: %3   Keywords: %4")
        .arg(st.value("total_requests", 0))
        .arg(st.value("total_pii_detected", 0))
        .arg(st.value("total_regex_matches", 0))
        .arg(st.value("total_keyword_matches", 0)));
}

void MainWindow::syncLanguageSelectors(const QString& tag) {
    // Keep the Settings-combo and the tray submenu agreed on the effective
    // tag. The combo entry index 0 carries an empty data tag for "System
    // default" (the engine resolves the OS locale); anything unrecognized
    // maps back to index 0, mirroring onSettingsChanged.
    {
        QSignalBlocker b(languageCombo_);
        const int idx = languageCombo_->findData(tag);
        languageCombo_->setCurrentIndex(idx < 0 ? 0 : idx);
    }
    tray_->setCurrentLanguage(tag);
}

// ---------------------------------------------------------------------------
// Model download dialog (blocking, non-dismissible)
// ---------------------------------------------------------------------------

void MainWindow::updateModelDownloadDialog() {
    const json& status = appState_->lastStatus();
    const bool required = status.value("modelDownloadRequired", false);
    const bool inProgress = status.value("modelDownloadInProgress", false);
    const bool failed = status.value("modelDownloadFailed", false);

    if (!required) {
        if (modelDialog_) {
            // Download finished (or was never needed): close the dialog, re-enable
            // the main window, and let a future required download recreate it.
            QDialog* d = modelDialog_;
            modelDialog_ = nullptr;
            modelStatusLabel_ = nullptr;
            modelProgress_ = nullptr;
            modelRetryBtn_ = nullptr;
            if (auto* cw = centralWidget()) cw->setEnabled(true);
            d->hide();
            d->deleteLater();
        }
        return;
    }

    if (!modelDialog_) {
        modelDialog_ = new NonDismissibleDialog(this);
        // Non-modal: the window manager must still allow minimizing/closing the
        // main window. We disable the central widget below to block interaction
        // with the rest of the UI while the model downloads.
        modelDialog_->setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
        auto* layout = new QVBoxLayout(modelDialog_);
        auto* titleLabel = new QLabel(tr("Downloading AI model"), modelDialog_);
        QFont titleFont = titleLabel->font();
        titleFont.setBold(true);
        titleFont.setPointSize(titleFont.pointSize() + 2);
        titleLabel->setFont(titleFont);
        titleLabel->setAlignment(Qt::AlignCenter);
        layout->addWidget(titleLabel);
        modelStatusLabel_ = new QLabel(modelDialog_);
        modelStatusLabel_->setAlignment(Qt::AlignCenter);
        modelProgress_ = new QProgressBar(modelDialog_);
        modelProgress_->setRange(0, 100);
        modelRetryBtn_ = new QPushButton(modelDialog_);
        modelRetryBtn_->setObjectName(QStringLiteral("modelRetryBtn"));
        connect(modelRetryBtn_, &QPushButton::clicked, this, [this] {
            appState_->client().DownloadModel();
        });
        layout->addWidget(modelStatusLabel_);
        layout->addWidget(modelProgress_);
        layout->addWidget(modelRetryBtn_, 0, Qt::AlignCenter);
    }
    modelRetryBtn_->setText(tr("Retry"));

    const int percent = status.value("modelDownloadPercent", 0);
    modelProgress_->setValue(percent);
    modelStatusLabel_->setText(tr("The PII detection model is downloading (%1%).").arg(percent));
    modelRetryBtn_->setEnabled(failed || status.value("modelDownloadWaitingToRetry", false));
    if (failed) {
        modelStatusLabel_->setText(tr("The model download failed. Check your internet "
            "connection, then retry. PII detection is unavailable until the download completes."));
    } else if (!inProgress) {
        // Not started yet — kick it off.
        appState_->client().DownloadModel();
    }

    if (!modelDialog_->isVisible() && isVisible() && !isMinimized()) {
        // Block interaction with the main window (like Windows' ContentDialog)
        // until the weights are present. Using show() instead of exec() lets the
        // user minimize or close-to-tray the main window while downloading.
        // Do not show the dialog while minimized: Qt still reports isVisible()
        // for minimized windows, and showing the child dialog can restore the
        // parent. showEvent re-runs this once the window is restored.
        modelDialog_->setMinimumWidth(360);
        modelDialog_->adjustSize();
        if (auto* parent = qobject_cast<QWidget*>(modelDialog_->parent())) {
            modelDialog_->move(parent->frameGeometry().center() - modelDialog_->rect().center());
        }
        if (auto* cw = centralWidget()) cw->setEnabled(false);
        modelDialog_->show();
        modelDialog_->raise();
        modelDialog_->activateWindow();
    }
}

// ---------------------------------------------------------------------------
// Close / quit / inactivity
// ---------------------------------------------------------------------------

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::MouseButtonPress:
    case QEvent::Wheel:
        if (isUnlocked()) inactivityTimer_->start();
        break;
    default:
        break;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // Hide the modal download dialog while the main window is closed/minimized
    // to tray; it will be re-shown when the window is reopened.
    if (modelDialog_) {
        modelDialog_->hide();
    }
    if (quitting_ || !tray_->available()) {
        // Real quit (control-panel mode: closing the window exits the GUI;
        // the engine keeps running).
        event->accept();
        return;
    }
    // Close-to-tray; re-lock so the next open must authenticate.
    if (isProtected() && isUnlocked()) appState_->client().Lock();
    hide();
    event->ignore();
}

void MainWindow::openWindow() {
    showNormal();
    raise();
    activateWindow();
    updateModelDownloadDialog();
    ensureLockState(true);
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (modelDialog_) {
        updateModelDownloadDialog();
    }
}

void MainWindow::hideEvent(QHideEvent* event) {
    if (modelDialog_) {
        modelDialog_->hide();
    }
    QMainWindow::hideEvent(event);
}

void MainWindow::onQuitRequested() {
    const auto answer = QMessageBox::question(this, tr("Are you sure you want to quit?"),
        tray_->available() || appState_->engineSpawned()
            ? tr("If you quit, Agent Redactor will no longer monitor and redact API traffic.")
            : tr("Quit Agent Redactor? The engine keeps running in the background."));
    if (answer != QMessageBox::Yes) return;

    quitting_ = true;
    // The actual shutdown (engine stop/lock) runs from aboutToQuit, so a bare
    // window close in control-panel mode takes the same path.
    QApplication::quit();
}

void MainWindow::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange) {
        retranslateUi();
        // Persistent/transient strings outside retranslateUi: the tray menu
        // (built once), plus package list/detail/rule and allowlist rows which
        // are only rebuilt from cached/fresh package data.
        tray_->retranslate();
        if (!dirty_ && !promptDirty_ && !profiles_.empty()) reloadProfiles(true);
        if (rulesPage_ && !isRulesRowEditing()) {
            loadPackagesOverview(true);
            if (rulesSubTab_ == 1) loadAllowlist();
        }
    }
    QMainWindow::changeEvent(event);
}
