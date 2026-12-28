#include "main_window.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QInputDialog>
#include <QLayout>
#include <QSignalBlocker>
#include <QFileDialog>
#include <QFile>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

#include "app_state.h"
#include "utils.h"

using namespace AgentRedactor;

namespace {

QString qUtf8(const std::string& s) { return QString::fromUtf8(s.c_str(), static_cast<int>(s.size())); }
std::string u8(const QString& s) { return s.toUtf8().toStdString(); }

std::wstring wpath(const std::string& s) { return Utils::Utf8ToWide(s); }

void clearLayoutWidgets(QLayout* layout) {
    if (!layout) return;
    while (QLayoutItem* item = layout->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        if (QLayout* child = item->layout()) clearLayoutWidgets(child);
        delete item;
    }
}

} // namespace

std::wstring MainWindow::rulesProfileWid() const {
    return Utils::Utf8ToWide(selectedProfileId().toStdString());
}

bool MainWindow::ruleApiGet(const std::wstring& path, json& out) {
    return appState_->client().GetJson(path, out);
}

bool MainWindow::ruleApiPost(const std::wstring& path, const json& body, json& out, bool showError) {
    bool ok = appState_->client().PostJson(path, body, out);
    if (!ok && showError) {
        QString msg = qUtf8(out.value("message", std::string()));
        if (msg.isEmpty()) msg = tr("The engine rejected the change.");
        QMessageBox::warning(this, tr("Validation Error"), msg);
    }
    return ok;
}

bool MainWindow::ruleApiPut(const std::wstring& path, const json& body, json& out, bool showError) {
    bool ok = appState_->client().PutJson(path, body, out);
    if (!ok && showError) {
        QString msg = qUtf8(out.value("message", std::string()));
        if (msg.isEmpty()) msg = tr("The engine rejected the change.");
        QMessageBox::warning(this, tr("Validation Error"), msg);
    }
    return ok;
}

bool MainWindow::ruleApiDelete(const std::wstring& path, json& out, bool showError) {
    bool ok = appState_->client().DeleteJson(path, out);
    if (!ok && showError) {
        QString msg = qUtf8(out.value("message", std::string()));
        if (msg.isEmpty()) msg = tr("The engine rejected the change.");
        QMessageBox::warning(this, tr("Validation Error"), msg);
    }
    return ok;
}

QString MainWindow::packageDisplayName(const json& meta) const {
    const std::string id = meta.value("id", std::string());
    if (id == "com.agentredactor.packs.cloud-secrets") return tr("Cloud & AI API Keys");
    if (id == "com.agentredactor.packs.private-keys-credentials") return tr("Private Keys & Credentials");
    if (id == "com.agentredactor.packs.financial-cards-iban") return tr("Financial Cards & IBAN");
    if (id == "com.agentredactor.packs.government-ids") return tr("Government IDs");
    const std::string name = meta.value("name", std::string());
    return name.empty() ? tr("Unnamed") : qUtf8(name);
}

QString MainWindow::packageDescriptionText(const json& meta) const {
    const std::string id = meta.value("id", std::string());
    if (id == "com.agentredactor.packs.cloud-secrets")
        return tr("High-signal API key prefixes from cloud, AI, and developer platforms.");
    if (id == "com.agentredactor.packs.private-keys-credentials")
        return tr("PEM private keys, bearer tokens, JWTs, and labeled secret assignments.");
    if (id == "com.agentredactor.packs.financial-cards-iban")
        return tr("Payment card numbers verified by Luhn checksum and IBAN account numbers verified by mod-97.");
    if (id == "com.agentredactor.packs.government-ids")
        return tr("National ID formats from multiple countries (opt-in). Each country rule can be toggled individually.");
    return qUtf8(meta.value("description", std::string()));
}

void MainWindow::buildRulesPage() {
    rulesPage_ = new QWidget(this);
    auto* pageLayout = new QVBoxLayout(rulesPage_);
    pageLayout->setContentsMargins(12, 12, 12, 12);
    pageLayout->setSpacing(10);

    // Top row: Packages / Allowlist sub-tabs + New/Import/Export on Packages bar.
    auto* subBar = new QHBoxLayout;
    rulesPackagesSubBtn_ = new QPushButton(tr("Packages"), rulesPage_);
    rulesPackagesSubBtn_->setObjectName(QStringLiteral("rulesPackagesSubTab"));
    rulesPackagesSubBtn_->setCheckable(false);
    rulesAllowlistSubBtn_ = new QPushButton(tr("Allowlist"), rulesPage_);
    rulesAllowlistSubBtn_->setObjectName(QStringLiteral("rulesAllowlistSubTab"));
    rulesAllowlistSubBtn_->setCheckable(false);
    connect(rulesPackagesSubBtn_, &QPushButton::clicked, this, [this] { showRulesSubTab(0); });
    connect(rulesAllowlistSubBtn_, &QPushButton::clicked, this, [this] { showRulesSubTab(1); });
    subBar->addWidget(rulesPackagesSubBtn_);
    subBar->addWidget(rulesAllowlistSubBtn_);
    subBar->addStretch();
    newPackageBtn_ = new QPushButton(rulesPage_);
    newPackageBtn_->setObjectName(QStringLiteral("newPackageBtn"));
    importPackageBtn_ = new QPushButton(rulesPage_);
    importPackageBtn_->setObjectName(QStringLiteral("importPackageBtn"));
    exportPackageBtn_ = new QPushButton(rulesPage_);
    exportPackageBtn_->setObjectName(QStringLiteral("exportPackageBtn"));
    subBar->addWidget(newPackageBtn_);
    subBar->addWidget(importPackageBtn_);
    subBar->addWidget(exportPackageBtn_);
    auto* subBarHost = new QWidget(rulesPage_);
    subBarHost->setAccessibleName(QStringLiteral("rulesSubTabBar"));
    subBarHost->setLayout(subBar);
    pageLayout->addWidget(subBarHost);

    connect(newPackageBtn_, &QPushButton::clicked, this, &MainWindow::onNewPackage);
    connect(importPackageBtn_, &QPushButton::clicked, this, &MainWindow::onImportPackage);
    connect(exportPackageBtn_, &QPushButton::clicked, this, &MainWindow::onExportPackage);

    rulesSubStack_ = new QStackedWidget(rulesPage_);
    rulesSubStack_->setObjectName(QStringLiteral("rulesSubStack"));

    // ---- Packages sub-page ----
    auto* pkgPage = new QWidget(rulesSubStack_);
    auto* pkgOuter = new QVBoxLayout(pkgPage);
    pkgOuter->setContentsMargins(0, 0, 0, 0);

    auto* pkgSplit = new QHBoxLayout;
    auto* leftBox = new QGroupBox(tr("Packages"), pkgPage);
    leftBox->setObjectName(QStringLiteral("packageListCard"));
    leftBox->setMinimumWidth(230);
    leftBox->setMaximumWidth(280);
    auto* leftLayout = new QVBoxLayout(leftBox);
    packageSearchBox_ = new QLineEdit(leftBox);
    packageSearchBox_->setObjectName(QStringLiteral("packageSearchBox"));
    packageSearchBox_->setAccessibleName(tr("Search packages"));
    packageSearchBox_->setPlaceholderText(tr("Search packages or rules"));
    leftLayout->addWidget(packageSearchBox_);
    packageList_ = new QListWidget(leftBox);
    packageList_->setObjectName(QStringLiteral("packageList"));
    packageList_->setWordWrap(true);
    packageList_->setTextElideMode(Qt::ElideNone);
    packageList_->setAccessibleName(tr("Package list"));
    leftLayout->addWidget(packageList_);
    disabledGroupBtn_ = new QPushButton(leftBox);
    disabledGroupBtn_->setObjectName(QStringLiteral("disabledPackagesGroupBtn"));
    disabledGroupBtn_->setAccessibleName(tr("Disabled packages"));
    leftLayout->addWidget(disabledGroupBtn_);
    pkgSplit->addWidget(leftBox);

    auto* rightDetail = new QVBoxLayout;
    auto* detailCard = new QGroupBox(tr("Package details"), pkgPage);
    detailCard->setObjectName(QStringLiteral("packageDetailsCard"));
    auto* detailLayout = new QVBoxLayout(detailCard);
    pkgTitleLabel_ = new QLabel(detailCard);
    QFont tf = pkgTitleLabel_->font();
    tf.setBold(true);
    tf.setPointSize(tf.pointSize() + 2);
    pkgTitleLabel_->setFont(tf);
    pkgTitleLabel_->setWordWrap(true);
    detailLayout->addWidget(pkgTitleLabel_);

    pkgMetaLabel_ = new QLabel(detailCard);
    pkgMetaLabel_->setProperty("hint", true);
    pkgMetaLabel_->setWordWrap(true);
    detailLayout->addWidget(pkgMetaLabel_);

    detailLayout->addWidget(pkgEnableCheck_ = new QCheckBox(detailCard));
    pkgEnableCheck_->setObjectName(QStringLiteral("pkgEnableCheck"));
    pkgEnableCheck_->setAccessibleName(tr("Enable package"));

    pkgDescLabel_ = new QLabel(detailCard);
    pkgDescLabel_->setWordWrap(true);
    pkgDescLabel_->setProperty("hint", true);
    detailLayout->addWidget(pkgDescLabel_);

    auto* pkgBtnsRow1 = new QHBoxLayout;
    renamePackageBtn_ = new QPushButton(detailCard);
    renamePackageBtn_->setObjectName(QStringLiteral("renamePackageBtn"));
    duplicatePackageBtn_ = new QPushButton(detailCard);
    duplicatePackageBtn_->setObjectName(QStringLiteral("duplicatePackageBtn"));
    deletePackageBtn_ = new QPushButton(detailCard);
    deletePackageBtn_->setObjectName(QStringLiteral("deletePackageBtn"));
    resetPackageBtn_ = new QPushButton(detailCard);
    resetPackageBtn_->setObjectName(QStringLiteral("resetPackageBtn"));
    pkgBtnsRow1->addWidget(renamePackageBtn_);
    pkgBtnsRow1->addWidget(duplicatePackageBtn_);
    pkgBtnsRow1->addWidget(deletePackageBtn_);
    pkgBtnsRow1->addWidget(resetPackageBtn_);
    pkgUpBtn_ = new QPushButton(tr("Move up"), detailCard);
    pkgDownBtn_ = new QPushButton(tr("Move down"), detailCard);
    pkgUpBtn_->setObjectName(QStringLiteral("pkgMoveUpBtn"));
    pkgDownBtn_->setObjectName(QStringLiteral("pkgMoveDownBtn"));
    pkgBtnsRow1->addWidget(pkgUpBtn_);
    pkgBtnsRow1->addWidget(pkgDownBtn_);
    pkgBtnsRow1->addStretch();
    detailLayout->addLayout(pkgBtnsRow1);

    auto* rulesCard = new QGroupBox(tr("Package rules"), pkgPage);
    rulesCard->setObjectName(QStringLiteral("packageRulesCard"));
    auto* rulesCardLayout = new QVBoxLayout(rulesCard);
    auto* rulesScroll = new QScrollArea(rulesCard);
    rulesScroll->setWidgetResizable(true);
    rulesScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    rulesScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    rulesScroll->setMinimumHeight(180);
    ruleRowsWidget_ = new QWidget(rulesScroll);
    ruleRowsLayout_ = new QVBoxLayout(ruleRowsWidget_);
    ruleRowsLayout_->setContentsMargins(0, 0, 0, 0);
    ruleRowsLayout_->setSpacing(0);
    rulesScroll->setWidget(ruleRowsWidget_);
    rulesCardLayout->addWidget(rulesScroll);

    // Collapsible Add rule bar above the rule list (own title so AT-SPI helpers can scope Add cleanly).
    addRuleToggleBtn_ = new QPushButton(tr("Add rule"), pkgPage);
    addRuleToggleBtn_->setObjectName(QStringLiteral("addRuleToggleBtn"));
    addRuleToggleBtn_->setAccessibleName(tr("Add rule"));
    addRuleToggleBtn_->setFlat(true);
    addRuleToggleBtn_->setStyleSheet(QStringLiteral("text-align: left; font-weight: bold;"));
    rightDetail->addWidget(addRuleToggleBtn_);

    addCard_ = new QGroupBox(tr("Add rule"), pkgPage);
    addCard_->setObjectName(QStringLiteral("addRuleCard"));
    auto* addCardLayout = new QVBoxLayout(addCard_);
    auto* typeRow = new QHBoxLayout;
    addRuleTypeKeyword_ = new QRadioButton(tr("Keyword"), addCard_);
    addRuleTypeKeyword_->setObjectName(QStringLiteral("addRuleTypeKeyword"));
    addRuleTypeKeyword_->setChecked(true);
    addRuleTypeRegex_ = new QRadioButton(tr("Regex"), addCard_);
    addRuleTypeRegex_->setObjectName(QStringLiteral("addRuleTypeRegex"));
    typeRow->addWidget(addRuleTypeKeyword_);
    typeRow->addWidget(addRuleTypeRegex_);
    addToLabel_ = new QLabel(addCard_);
    addToLabel_->setProperty("hint", true);
    typeRow->addWidget(addToLabel_, 1);
    addCardLayout->addLayout(typeRow);

    auto* valRow = new QHBoxLayout;
    newRuleValueBox_ = new QLineEdit(addCard_);
    newRuleValueBox_->setAccessibleName(tr("New rule value"));
    newRuleValueBox_->setObjectName(QStringLiteral("newRuleValueBox"));
    newRuleNameBox_ = new QLineEdit(addCard_);
    newRuleNameBox_->setAccessibleName(tr("Rule name (optional)"));
    newRuleNameBox_->setObjectName(QStringLiteral("newRuleNameBox"));
    valRow->addWidget(newRuleValueBox_, 2);
    valRow->addWidget(newRuleNameBox_, 1);
    addCardLayout->addLayout(valRow);

    auto* optRow = new QHBoxLayout;
    newRuleCaseCheck_ = new QCheckBox(tr("Case sensitive"), addCard_);
    newRuleCaseCheck_->setObjectName(QStringLiteral("newRuleCaseCheck"));
    newRuleWholeWordCheck_ = new QCheckBox(tr("Whole word"), addCard_);
    newRuleWholeWordCheck_->setObjectName(QStringLiteral("newRuleWholeWordCheck"));
    addRuleBtn_ = new QPushButton(tr("Add"), addCard_);
    addRuleBtn_->setObjectName(QStringLiteral("addRuleBtn"));
    addRuleBtn_->setProperty("accent", true);
    optRow->addWidget(newRuleCaseCheck_);
    optRow->addWidget(newRuleWholeWordCheck_);
    optRow->addStretch();
    optRow->addWidget(addRuleBtn_);
    addCardLayout->addLayout(optRow);
    addCard_->setVisible(false);
    rightDetail->addWidget(addCard_);
    rightDetail->addWidget(rulesCard, 1);

    rulesStatusLabel_ = new QLabel(pkgPage);
    rulesStatusLabel_->setWordWrap(true);
    rightDetail->addWidget(rulesStatusLabel_);
    pkgSplit->addLayout(rightDetail, 1);
    pkgOuter->addWidget(detailCard);
    pkgOuter->addLayout(pkgSplit, 1);
    rulesSubStack_->addWidget(pkgPage);

    // ---- Allowlist sub-page ----
    auto* allowPage = new QWidget(rulesSubStack_);
    auto* allowOuter = new QVBoxLayout(allowPage);
    allowOuter->setContentsMargins(0, 0, 0, 0);
    auto* allowMasterRow = new QHBoxLayout;
    allowMasterCheck_ = new QCheckBox(allowPage);
    allowMasterCheck_->setObjectName(QStringLiteral("allowlistMasterCheck"));
    allowMasterCheck_->setAccessibleName(tr("Enable allowlist"));
    allowOffStatusLabel_ = new QLabel(allowPage);
    allowOffStatusLabel_->setStyleSheet(QStringLiteral("color: #d9534f;"));
    allowMasterRow->addWidget(allowMasterCheck_);
    allowMasterRow->addWidget(allowOffStatusLabel_);
    allowMasterRow->addStretch();
    allowOuter->addLayout(allowMasterRow);

    auto* allowAddCard = new QGroupBox(tr("Add to allowlist"), allowPage);
    allowAddCard->setObjectName(QStringLiteral("allowAddCard"));
    auto* allowAddLayout = new QVBoxLayout(allowAddCard);
    auto* allowTypeRow = new QHBoxLayout;
    allowTypeKeyword_ = new QRadioButton(tr("Keyword"), allowAddCard);
    allowTypeKeyword_->setChecked(true);
    allowTypeRegex_ = new QRadioButton(tr("Regex"), allowAddCard);
    allowTypeRow->addWidget(allowTypeKeyword_);
    allowTypeRow->addWidget(allowTypeRegex_);
    allowTypeRow->addStretch();
    allowAddLayout->addLayout(allowTypeRow);
    auto* allowValRow = new QHBoxLayout;
    allowNewValueBox_ = new QLineEdit(allowAddCard);
    allowNewValueBox_->setObjectName(QStringLiteral("allowNewValueBox"));
    allowNewValueBox_->setAccessibleName(tr("New allowlist value"));
    allowNewNameBox_ = new QLineEdit(allowAddCard);
    allowNewNameBox_->setAccessibleName(tr("Allowlist note (optional)"));
    allowValRow->addWidget(allowNewValueBox_, 2);
    allowValRow->addWidget(allowNewNameBox_, 1);
    allowAddLayout->addLayout(allowValRow);
    auto* allowOptRow = new QHBoxLayout;
    allowNewCaseCheck_ = new QCheckBox(tr("Case sensitive"), allowAddCard);
    allowNewCaseCheck_->setAccessibleName(tr("Allowlist case sensitive"));
    allowNewWholeCheck_ = new QCheckBox(tr("Whole word"), allowAddCard);
    allowNewWholeCheck_->setChecked(true);
    allowAddBtn_ = new QPushButton(tr("Add"), allowAddCard);
    allowAddBtn_->setObjectName(QStringLiteral("allowAddBtn"));
    allowAddBtn_->setProperty("accent", true);
    allowOptRow->addWidget(allowNewCaseCheck_);
    allowOptRow->addWidget(allowNewWholeCheck_);
    allowOptRow->addStretch();
    allowOptRow->addWidget(allowAddBtn_);
    allowAddLayout->addLayout(allowOptRow);
    allowOuter->addWidget(allowAddCard);

    auto* allowListCard = new QGroupBox(tr("Allowlist entries"), allowPage);
    allowListCard->setObjectName(QStringLiteral("allowListCard"));
    auto* allowListLayout = new QVBoxLayout(allowListCard);
    auto* allowScroll = new QScrollArea(allowListCard);
    allowScroll->setWidgetResizable(true);
    allowScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    allowScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    allowRowsWidget_ = new QWidget(allowScroll);
    allowRowsLayout_ = new QVBoxLayout(allowRowsWidget_);
    allowRowsLayout_->setContentsMargins(0, 0, 0, 0);
    allowRowsLayout_->setSpacing(6);
    allowScroll->setWidget(allowRowsWidget_);
    allowListLayout->addWidget(allowScroll);
    allowOuter->addWidget(allowListCard, 1);
    rulesSubStack_->addWidget(allowPage);

    pageLayout->addWidget(rulesSubStack_, 1);

    // Wiring.


    connect(packageSearchBox_, &QLineEdit::textChanged, this, [this] { renderPackageList(); });
    connect(packageList_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* cur, QListWidgetItem*) {
        if (rulesLoading_ || !cur) return;
        std::string id = cur->data(Qt::UserRole).toString().toStdString();
        if (!id.empty() && id != selectedPackageId_) loadPackageDetail(id);
    });
    connect(disabledGroupBtn_, &QPushButton::clicked, this, &MainWindow::onToggleDisabledPackagesGroup);
    connect(pkgEnableCheck_, &QCheckBox::toggled, this, &MainWindow::onTogglePackageForProfile);
    connect(renamePackageBtn_, &QPushButton::clicked, this, &MainWindow::onRenamePackage);
    connect(duplicatePackageBtn_, &QPushButton::clicked, this, &MainWindow::onDuplicatePackage);
    connect(deletePackageBtn_, &QPushButton::clicked, this, &MainWindow::onDeletePackage);
    connect(resetPackageBtn_, &QPushButton::clicked, this, &MainWindow::onResetPackage);
    connect(pkgUpBtn_, &QPushButton::clicked, this, [this] { onMoveSelectedPackage(-1); });
    connect(pkgDownBtn_, &QPushButton::clicked, this, [this] { onMoveSelectedPackage(1); });
    connect(addRuleTypeKeyword_, &QRadioButton::toggled, this, [this](bool on) { if (on) updateAddRuleFormForType(); });
    connect(addRuleTypeRegex_, &QRadioButton::toggled, this, [this](bool on) { if (on) updateAddRuleFormForType(); });
    connect(addRuleBtn_, &QPushButton::clicked, this, &MainWindow::onAddRuleFromForm);
    connect(addRuleToggleBtn_, &QPushButton::clicked, this, [this] {
        addRuleExpanded_ = !addRuleExpanded_;
        if (addCard_) addCard_->setVisible(addRuleExpanded_);
        retranslateRulesUi();
    });
    connect(allowMasterCheck_, &QCheckBox::toggled, this, &MainWindow::onToggleAllowlistMaster);
    connect(allowTypeKeyword_, &QRadioButton::toggled, this, [this](bool on) { if (on) updateAllowAddFormForType(); });
    connect(allowTypeRegex_, &QRadioButton::toggled, this, [this](bool on) { if (on) updateAllowAddFormForType(); });
    connect(allowAddBtn_, &QPushButton::clicked, this, &MainWindow::onAddAllowlistFromForm);

    retranslateRulesUi();
    updateAddRuleFormForType();
    updateAllowAddFormForType();
}

void MainWindow::retranslateRulesUi() {
    if (!rulesPage_) return;
    rulesPackagesSubBtn_->setText(tr("Packages"));
    rulesAllowlistSubBtn_->setText(tr("Allowlist"));
    newPackageBtn_->setText(tr("New package"));
    importPackageBtn_->setText(tr("Import..."));
    exportPackageBtn_->setText(tr("Export..."));
    disabledGroupBtn_->setText(QStringLiteral("%1 %2 (%3)")
        .arg(disabledPackagesExpanded_ ? QString::fromUtf8("▼") : QString::fromUtf8("▶"))
        .arg(tr("Disabled packages"))
        .arg([&] {
            int n = 0;
            for (const auto& m : packagesOverview_) if (!m.value("enabledForProfile", false)) ++n;
            return n;
        }()));
    renamePackageBtn_->setText(tr("Rename"));
    duplicatePackageBtn_->setText(tr("Duplicate as custom"));
    deletePackageBtn_->setText(tr("Delete package"));
    resetPackageBtn_->setText(tr("Reset to default"));
    pkgUpBtn_->setText(tr("Move up"));
    pkgDownBtn_->setText(tr("Move down"));
    addRuleTypeKeyword_->setText(tr("Keyword"));
    addRuleTypeRegex_->setText(tr("Regex"));
    newRuleWholeWordCheck_->setText(tr("Whole word"));
    addRuleBtn_->setText(tr("Add"));
    pkgEnableCheck_->setText(tr("Enabled for this profile"));
    allowMasterCheck_->setText(tr("Enable allowlist for this profile"));
    allowTypeKeyword_->setText(tr("Keyword"));
    allowTypeRegex_->setText(tr("Regex"));
    allowNewWholeCheck_->setText(tr("Whole word"));
    allowNewCaseCheck_->setText(tr("Case sensitive"));
    allowAddBtn_->setText(tr("Add"));
    if (testRunBtn_) {
        testRunBtn_->setText(tr("Run test"));
        testRunBtn_->setAccessibleName(tr("Run test"));
    }
    if (testClearBtn_) testClearBtn_->setText(tr("Clear"));
    if (testInputEdit_)
        testInputEdit_->setPlaceholderText(tr("Paste sample text here to preview redactions and allowlist matches..."));
    if (testModeRulesBtn_) testModeRulesBtn_->setText(tr("Rules only"));
    if (testModeModelBtn_) testModeModelBtn_->setText(tr("Model only"));
    if (testModeAllBtn_) testModeAllBtn_->setText(tr("Rules + Model"));
    if (addRuleToggleBtn_) {
        addRuleToggleBtn_->setAccessibleName(tr("Add rule"));
        addRuleToggleBtn_->setText((addRuleExpanded_ ? QString::fromUtf8("▼  ") : QString::fromUtf8("▶  ")) + tr("Add rule"));
    }
    auto setBoxTitle = [this](const char* obj, const QString& title) {
        if (auto* g = findChild<QGroupBox*>(QString::fromLatin1(obj))) g->setTitle(title);
    };
    setBoxTitle("packageListCard", tr("Packages"));
    setBoxTitle("packageRulesCard", tr("Package rules"));
    setBoxTitle("addRuleCard", tr("Add rule"));
    setBoxTitle("allowAddCard", tr("Add to allowlist"));
    setBoxTitle("allowListCard", tr("Allowlist entries"));
    setBoxTitle("testRulesCard", tr("Test rules"));
    if (auto* d = findChild<QGroupBox*>(QStringLiteral("packageDetailsCard"))) d->setTitle(tr("Package details"));
    updateAddRuleFormForType();
    updateAllowAddFormForType();
    updateTestModeUi();
}

void MainWindow::updateQuickStartUi(bool expanded, bool persist) {
    quickStartExpanded_ = expanded;
    if (quickStartBody_) quickStartBody_->setVisible(expanded);
    if (quickStartToggleBtn_)
        quickStartToggleBtn_->setText((expanded ? QString::fromUtf8("▼  ") : QString::fromUtf8("▶  ")) + tr("How to use Agent Redactor"));
    if (persist && !uiSettingsGuard_) {
        json out;
        appState_->client().PutJson(L"/settings/ui", json{{"quickstart_expanded", expanded}}, out);
    }
}

void MainWindow::showRulesSubTab(int index) {
    rulesSubTab_ = index;
    if (!rulesSubStack_) return;
    rulesSubStack_->setCurrentIndex(index);
    rulesPackagesSubBtn_->setStyleSheet(index == 0
        ? QStringLiteral("QPushButton { font-weight: bold; background-color: palette(highlight); color: palette(highlighted-text); }") : QString());
    rulesAllowlistSubBtn_->setStyleSheet(index == 1
        ? QStringLiteral("QPushButton { font-weight: bold; background-color: palette(highlight); color: palette(highlighted-text); }") : QString());
    newPackageBtn_->setVisible(index == 0);
    importPackageBtn_->setVisible(index == 0);
    exportPackageBtn_->setVisible(index == 0);
    if (index == 0 && !isRulesRowEditing()) loadPackagesOverview(true);
    if (index == 1) loadAllowlist();
}

QWidget* MainWindow::buildTestPage() {
    auto* testPage = new QWidget(mainTabsStack_);
    auto* outer = new QVBoxLayout(testPage);
    outer->setContentsMargins(16, 14, 16, 14);
    outer->setSpacing(10);

    auto* modeRow = new QHBoxLayout;
    testModeRulesBtn_ = new QPushButton(tr("Rules only"), testPage);
    testModeRulesBtn_->setObjectName(QStringLiteral("testModeRulesBtn"));
    testModeModelBtn_ = new QPushButton(tr("Model only"), testPage);
    testModeModelBtn_->setObjectName(QStringLiteral("testModeModelBtn"));
    testModeAllBtn_ = new QPushButton(tr("Rules + Model"), testPage);
    testModeAllBtn_->setObjectName(QStringLiteral("testModeAllBtn"));
    modeRow->addWidget(testModeRulesBtn_);
    modeRow->addWidget(testModeModelBtn_);
    modeRow->addWidget(testModeAllBtn_);
    modeRow->addStretch(1);
    testScopeLabel_ = new QLabel(testPage);
    testScopeLabel_->setObjectName(QStringLiteral("testScopeLabel"));
    modeRow->addWidget(testScopeLabel_);
    outer->addLayout(modeRow);

    auto* testBox = new QGroupBox(tr("Test rules"), testPage);
    testBox->setObjectName(QStringLiteral("testRulesCard"));
    auto* testBodyLayout = new QVBoxLayout(testBox);
    testInputEdit_ = new QPlainTextEdit(testBox);
    testInputEdit_->setObjectName(QStringLiteral("testInputBox"));
    testInputEdit_->setAccessibleName(tr("Test input text"));
    testInputEdit_->setMinimumHeight(100);
    testInputEdit_->setMaximumHeight(220);
    QFont testMono = testInputEdit_->font();
    testMono.setFamily(QStringLiteral("monospace"));
    testInputEdit_->setFont(testMono);
    testBodyLayout->addWidget(testInputEdit_);
    auto* testBtnRow = new QHBoxLayout;
    testBtnRow->addStretch(1);
    testRunBtn_ = new QPushButton(tr("Run test"), testBox);
    testRunBtn_->setObjectName(QStringLiteral("testRunBtn"));
    testRunBtn_->setProperty("accent", true);
    testBtnRow->addWidget(testRunBtn_);
    testClearBtn_ = new QPushButton(tr("Clear"), testBox);
    testClearBtn_->setObjectName(QStringLiteral("testClearBtn"));
    testBtnRow->addWidget(testClearBtn_);
    testBodyLayout->addLayout(testBtnRow);
    testOutputEdit_ = new QPlainTextEdit(testBox);
    testOutputEdit_->setReadOnly(true);
    testOutputEdit_->setObjectName(QStringLiteral("testOutputBox"));
    testOutputEdit_->setAccessibleName(tr("Test output text"));
    testOutputEdit_->setMinimumHeight(120);
    testOutputEdit_->setFont(testMono);
    testBodyLayout->addWidget(testOutputEdit_, 1);
    testSummaryLabel_ = new QLabel(testBox);
    testSummaryLabel_->setWordWrap(true);
    testSummaryLabel_->setObjectName(QStringLiteral("testSummaryLabel"));
    testBodyLayout->addWidget(testSummaryLabel_);
    outer->addWidget(testBox, 1);

    auto clearTestResults = [this] {
        if (testOutputEdit_) testOutputEdit_->clear();
        if (testSummaryLabel_) testSummaryLabel_->clear();
    };
    connect(testModeRulesBtn_, &QPushButton::clicked, this, [this, clearTestResults] { testMode_ = 0; clearTestResults(); updateTestModeUi(); });
    connect(testModeModelBtn_, &QPushButton::clicked, this, [this, clearTestResults] { testMode_ = 1; clearTestResults(); updateTestModeUi(); });
    connect(testModeAllBtn_, &QPushButton::clicked, this, [this, clearTestResults] { testMode_ = 2; clearTestResults(); updateTestModeUi(); });
    connect(testClearBtn_, &QPushButton::clicked, this, [this, clearTestResults] {
        if (testInputEdit_) testInputEdit_->clear();
        clearTestResults();
    });
    connect(testRunBtn_, &QPushButton::clicked, this, &MainWindow::onRunTestRules);

    retranslateRulesUi();
    return testPage;
}

void MainWindow::updateTestModeUi() {
    if (!testModeRulesBtn_) return;
    auto style = [](QPushButton* b, bool sel) {
        b->setStyleSheet(sel
            ? QStringLiteral("QPushButton { font-weight: bold; background-color: palette(highlight); color: palette(highlighted-text); }")
            : QString());
    };
    style(testModeRulesBtn_, testMode_ == 0);
    style(testModeModelBtn_, testMode_ == 1);
    style(testModeAllBtn_, testMode_ == 2);
    if (testScopeLabel_) {
        QString alias = (profileList_ && profileList_->currentItem()) ? profileList_->currentItem()->text() : selectedProfileId();
        testScopeLabel_->setText(tr("Testing profile: %1").arg(alias));
    }
}

bool MainWindow::isRulesRowEditing() const {
    if (!rulesPage_) return false;
    QWidget* fw = QApplication::focusWidget();
    return fw && rulesPage_->isAncestorOf(fw) && (qobject_cast<QLineEdit*>(fw) != nullptr);
}

void MainWindow::onToggleDisabledPackagesGroup() {
    disabledPackagesExpanded_ = !disabledPackagesExpanded_;
    retranslateRulesUi();
    renderPackageList();
    json out;
    appState_->client().PutJson(L"/settings/ui", json{{"disabled_packages_expanded", disabledPackagesExpanded_}}, out);
}

void MainWindow::loadPackagesOverview(bool preserveSelection) {
    if (!rulesPage_ || isRulesRowEditing()) return;
    const std::string prevId = preserveSelection ? selectedPackageId_ : std::string();
    json out;
    if (!ruleApiGet(L"/packages?profile=" + rulesProfileWid(), out)) return;
    packagesOverview_ = out.value("packages", json::array());
    selectedPackageId_ = prevId;

    bool found = false;
    for (const auto& m : packagesOverview_) {
        if (m.value("id", std::string()) == selectedPackageId_) found = true;
    }
    if (!found || selectedPackageId_.empty()) {
        selectedPackageId_ = "user.custom.default";
        found = false;
        for (const auto& m : packagesOverview_) {
            if (m.value("id", std::string()) == selectedPackageId_) found = true;
        }
        if (!found && !packagesOverview_.empty()) selectedPackageId_ = packagesOverview_[0].value("id", std::string());
    }
    renderPackageList();
    if (!selectedPackageId_.empty()) loadPackageDetail(selectedPackageId_);
    retranslateRulesUi();
}

void MainWindow::renderPackageList() {
    if (!packageList_) return;
    const QString filter = packageSearchBox_ ? packageSearchBox_->text().trimmed().toLower() : QString();
    rulesLoading_ = true;
    packageList_->clear();
    int selectRow = -1;
    std::vector<json> ordered;
    for (const auto& m : packagesOverview_) {
        if (m.value("enabledForProfile", false)) ordered.push_back(m);
    }
    if (disabledPackagesExpanded_) {
        for (const auto& m : packagesOverview_) {
            if (!m.value("enabledForProfile", false)) ordered.push_back(m);
        }
    }
    for (const auto& m : ordered) {
        const QString name = packageDisplayName(m);
        if (!filter.isEmpty() && !name.toLower().contains(filter)) continue;
        auto* item = new QListWidgetItem(name, packageList_);
        item->setToolTip(name);
        item->setData(Qt::UserRole, qUtf8(m.value("id", std::string())));
        const std::string pid = m.value("id", std::string());
        if (pid == selectedPackageId_) selectRow = packageList_->count() - 1;
    }
    if (selectRow >= 0) packageList_->setCurrentRow(selectRow);
    rulesLoading_ = false;
}

void MainWindow::loadPackageDetail(const std::string& pkgId) {
    if (!rulesPage_ || pkgId.empty()) return;
    json detail;
    if (!ruleApiGet(L"/packages/" + wpath(pkgId) + L"?profile=" + rulesProfileWid(), detail)) return;
    const bool packageChanged = (selectedPackageId_ != pkgId);
    selectedPackageId_ = pkgId;
    packageDetailMeta_ = detail.value("package", json::object());
    packageDetailRules_ = detail.value("rules", json::array());
    if (packageChanged) addRuleExpanded_ = packageDetailRules_.empty();
    if (addCard_) addCard_->setVisible(addRuleExpanded_);
    renderPackageList();
    renderRuleRows();
    if (addRuleToggleBtn_) {
        addRuleToggleBtn_->setText((addRuleExpanded_ ? QString::fromUtf8("▼  ") : QString::fromUtf8("▶  ")) + tr("Add rule"));
    }
}

void MainWindow::renderRuleRows() {
    if (!ruleRowsLayout_) return;
    clearLayoutWidgets(ruleRowsLayout_);
    const bool builtin = packageDetailMeta_.value("builtin", false);
    const std::string pkgId = selectedPackageId_;
    const QString pidQString = selectedProfileId();

    pkgTitleLabel_->setText(packageDisplayName(packageDetailMeta_));
    pkgMetaLabel_->setText(tr("Used by %1 profile(s) | %2 | %3 rule(s)")
        .arg(packageDetailMeta_.value("enabledProfileCount", 0))
        .arg(builtin ? tr("Built-in") : tr("Custom"))
        .arg(packageDetailMeta_.value("ruleCount", 0)));
    pkgDescLabel_->setText(packageDescriptionText(packageDetailMeta_));
    pkgDescLabel_->setVisible(!packageDescriptionText(packageDetailMeta_).isEmpty());
    addToLabel_->setText(tr("Adding to: %1").arg(packageDisplayName(packageDetailMeta_)));

    {
        QSignalBlocker b(pkgEnableCheck_);
        pkgEnableCheck_->setChecked(packageDetailMeta_.value("enabledForProfile", false));
    }
    renamePackageBtn_->setEnabled(!builtin);
    deletePackageBtn_->setEnabled(!builtin);
    resetPackageBtn_->setVisible(builtin && packageDetailMeta_.value("customized", false));

    for (const auto& r : packageDetailRules_) {
        const bool isKw = r.value("type", std::string()) == "keyword";
        const std::string rid = r.value("id", std::string());
        const std::string pkgCopy = pkgId;
        const std::string ridCopy = rid;
        const bool baseEnabled = r.value("enabledForProfile", r.value("enabled", true));

        auto* rowWidget = new QWidget(ruleRowsWidget_);
        rowWidget->setAttribute(Qt::WA_StyledBackground, true);
        rowWidget->setStyleSheet(QStringLiteral("background-color: transparent; border-bottom: 1px solid rgba(128, 128, 128, 90);"));
        auto* colLayout = new QVBoxLayout(rowWidget);
        colLayout->setContentsMargins(2, 6, 2, 6);
        colLayout->setSpacing(6);
        auto* topRow = new QHBoxLayout;
        topRow->setSpacing(8);

        auto* enabled = new QCheckBox(rowWidget);
        enabled->setProperty("roleTag", QStringLiteral("enabled"));
        enabled->setChecked(baseEnabled);
        enabled->setAccessibleName(isKw ? tr("Enable keyword") : tr("Enable pattern"));
        topRow->addWidget(enabled);

        auto* valueBox = new QLineEdit(rowWidget);
        valueBox->setText(qUtf8(r.value("value", std::string())));
        valueBox->setAccessibleName(isKw ? tr("Keyword text") : tr("Regex pattern"));
        valueBox->setProperty("roleTag", QStringLiteral("value"));
        QFont f = valueBox->font();
        f.setFamily(QStringLiteral("monospace"));
        valueBox->setFont(f);

        auto* nameBox = new QLineEdit(rowWidget);
        nameBox->setText(qUtf8(r.value("name", std::string())));
        nameBox->setPlaceholderText(tr("Rule name (optional)"));
        nameBox->setAccessibleName(tr("Rule name"));
        nameBox->setProperty("roleTag", QStringLiteral("name"));
        nameBox->setMinimumWidth(90);
        topRow->addWidget(nameBox, 1);

        if (isKw) {
            auto* caseBtn = new QPushButton(r.value("case_sensitive", true) ? tr("Yes") : tr("No"), rowWidget);
            caseBtn->setFixedWidth(64);
            topRow->addWidget(caseBtn);
            connect(caseBtn, &QPushButton::clicked, this, [this, caseBtn, pkgCopy, ridCopy](void) {
                bool next = caseBtn->text() != tr("Yes");
                json out;
                if (ruleApiPut(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy),
                        json{{"case_sensitive", next}}, out)) {
                    caseBtn->setText(next ? tr("Yes") : tr("No"));
                }
            });
        }

        if (isKw) {
            auto* ww = new QCheckBox(tr("Whole word"), rowWidget);
            ww->setChecked(r.value("whole_word", false));
            ww->setAccessibleName(tr("Keyword whole word"));
            topRow->addWidget(ww);
            connect(ww, &QCheckBox::toggled, this, [this, pkgCopy, ridCopy](bool on) {
                if (rulesLoading_) return;
                json out;
                ruleApiPut(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy), json{{"whole_word", on}}, out, false);
            });
        } else {
            auto* ic = new QCheckBox(tr("Ignore case"), rowWidget);
            std::string v = r.value("value", std::string());
            ic->setChecked(v.rfind("(?i)", 0) == 0);
            ic->setAccessibleName(tr("Regex ignore case"));
            topRow->addWidget(ic);
            connect(ic, &QCheckBox::toggled, this, [this, ic, valueBox, pkgCopy, ridCopy](bool on) {
                if (rulesLoading_) return;
                std::string cur = valueBox->text().toStdString();
                std::string bare = cur.rfind("(?i)", 0) == 0 ? cur.substr(4) : cur;
                std::string nextPat = on ? std::string("(?i)") + bare : bare;
                json out;
                if (ruleApiPut(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy),
                        json{{"value", nextPat}}, out, false)) {
                    QSignalBlocker b(valueBox);
                    valueBox->setText(qUtf8(nextPat));
                } else {
                    QSignalBlocker b(ic);
                    ic->setChecked(!on);
                }
            });
        }

        auto* del = new QPushButton(QString::fromUtf8("✕"), rowWidget);
        del->setProperty("danger", true);
        del->setAccessibleName(tr("Delete"));
        topRow->addWidget(del);
        colLayout->addLayout(topRow);
        colLayout->addWidget(valueBox, 1);

        connect(enabled, &QCheckBox::toggled, this, [this, enabled, pkgCopy, ridCopy](bool on) {
            if (rulesLoading_) return;
            json out;
            bool ok = appState_->client().PostJson(
                L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy) + L"/enabled",
                json{{"enabled", on}, {"profileId", u8(selectedProfileId())}}, out);
            if (!ok) {
                QSignalBlocker b(enabled);
                enabled->setChecked(!on);
            }
        });

        // Autosave text edits on editingFinished AND after a short debounce so
        // assistive-tech setText calls (which never emit editingFinished) also
        // persist. Updates in place without rebuilding rows to keep focus.
        auto* saveTimer = new QTimer(valueBox);
        saveTimer->setSingleShot(true);
        saveTimer->setInterval(800);
        auto persistValue = [this, valueBox, pkgCopy, ridCopy]() {
            if (rulesLoading_) return;
            QString txt = valueBox->text();
            if (txt.trimmed().isEmpty()) return;
            std::string bodyVal = txt.toStdString();
            // Preserve explicit (?i) ignore-case state for regex rows.
            for (auto& pr : packageDetailRules_) {
                if (pr.value("id", std::string()) == ridCopy) {
                    std::string oldV = pr.value("value", std::string());
                    if (oldV.rfind("(?i)", 0) == 0 && bodyVal.rfind("(?i)", 0) != 0)
                        bodyVal = "(?i)" + bodyVal;
                    break;
                }
            }
            json out;
            if (ruleApiPut(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy),
                    json{{"value", bodyVal}}, out, false)) {
                for (auto& pr : packageDetailRules_) {
                    if (pr.value("id", std::string()) == ridCopy) pr["value"] = bodyVal;
                }
                rulesStatusLabel_->setText(tr("Saved"));
            } else {
                QMessageBox::warning(this, tr("Validation Error"), qUtf8(out.value("message", std::string())));
            }
        };
        connect(valueBox, &QLineEdit::editingFinished, this, persistValue);
        connect(valueBox, &QLineEdit::textChanged, this, [this, saveTimer](const QString&) {
            if (!rulesLoading_) saveTimer->start();
        });
        connect(saveTimer, &QTimer::timeout, this, persistValue);

        auto* nameTimer = new QTimer(nameBox);
        nameTimer->setSingleShot(true);
        nameTimer->setInterval(900);
        auto persistName = [this, nameBox, pkgCopy, ridCopy]() {
            if (rulesLoading_) return;
            std::string nv = nameBox->text().trimmed().toStdString();
            json out;
            ruleApiPut(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy),
                json{{"name", nv}}, out, false);
        };
        connect(nameBox, &QLineEdit::editingFinished, this, persistName);
        connect(nameBox, &QLineEdit::textChanged, this, [this, nameTimer](const QString&) {
            if (!rulesLoading_) nameTimer->start();
        });
        connect(nameTimer, &QTimer::timeout, this, persistName);

        connect(del, &QPushButton::clicked, this, [this, pkgCopy, ridCopy, valueBox]() {
            json out;
            if (ruleApiDelete(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy), out)) {
                std::string gone = valueBox->text().toStdString();
                for (auto it = packageDetailRules_.begin(); it != packageDetailRules_.end(); ++it) {
                    if (it->value("id", std::string()) == ridCopy) { packageDetailRules_.erase(it); break; }
                }
                (void)gone;
                renderRuleRows();
            }
        });

        ruleRowsLayout_->addWidget(rowWidget);
    }
    ruleRowsLayout_->addStretch();
}

void MainWindow::updateAddRuleFormForType() {
    if (!newRuleCaseCheck_) return;
    bool isRegex = addRuleTypeRegex_ && addRuleTypeRegex_->isChecked();
    if (newRuleCaseCheck_) {
        QSignalBlocker b(newRuleCaseCheck_);
        newRuleCaseCheck_->setText(isRegex ? tr("Ignore case") : tr("Case sensitive"));
        newRuleCaseCheck_->setAccessibleName(isRegex ? tr("New rule ignore case") : tr("New keyword case sensitive"));
        const QString mode = isRegex ? QStringLiteral("regex") : QStringLiteral("keyword");
        if (newRuleCaseCheck_->property("mode").toString() != mode) {
            newRuleCaseCheck_->setProperty("mode", mode);
            newRuleCaseCheck_->setChecked(false);
        }
    }
    if (newRuleWholeWordCheck_) newRuleWholeWordCheck_->setVisible(!isRegex);
    if (newRuleValueBox_) newRuleValueBox_->setPlaceholderText(isRegex ? tr("e.g. sk-[a-zA-Z0-9]{20,}") : tr("e.g. password"));
}

void MainWindow::onTogglePackageForProfile(bool enabled) {
    if (rulesLoading_ || selectedPackageId_.empty()) return;
    json out;
    bool ok = appState_->client().PutJson(
        L"/profiles/" + rulesProfileWid() + L"/packages/" + wpath(selectedPackageId_),
        json{{"enabled", enabled}}, out);
    if (!ok) {
        QSignalBlocker b(pkgEnableCheck_);
        pkgEnableCheck_->setChecked(!enabled);
        QMessageBox::warning(this, tr("Error"), qUtf8(out.value("message", std::string())));
        return;
    }
    for (auto& m : packagesOverview_) {
        if (m.value("id", std::string()) == selectedPackageId_) m["enabledForProfile"] = enabled;
    }
    retranslateRulesUi();
}

void MainWindow::onMoveSelectedPackage(int delta) {
    if (selectedPackageId_.empty()) return;
    json order = json::array();
    std::vector<std::string> ids;
    for (const auto& m : packagesOverview_) {
        if (m.value("enabledForProfile", false)) ids.push_back(m.value("id", std::string()));
    }
    auto it = std::find(ids.begin(), ids.end(), selectedPackageId_);
    if (it == ids.end()) {
        // Disabled packages move within disabled group.
        std::vector<std::string> dids;
        for (const auto& m : packagesOverview_) {
            if (!m.value("enabledForProfile", false)) dids.push_back(m.value("id", std::string()));
        }
        auto dit = std::find(dids.begin(), dids.end(), selectedPackageId_);
        if (dit == dids.end()) return;
        size_t idx = static_cast<size_t>(dit - dids.begin());
        long target = static_cast<long>(idx) + delta;
        if (target < 0 || target >= static_cast<long>(dids.size())) return;
        std::swap(dids[idx], dids[static_cast<size_t>(target)]);
        for (const auto& s : ids) order.push_back(s);
        for (const auto& s : dids) order.push_back(s);
    } else {
        size_t idx = static_cast<size_t>(it - ids.begin());
        long target = static_cast<long>(idx) + delta;
        if (target < 0 || target >= static_cast<long>(ids.size())) return;
        std::swap(ids[idx], ids[static_cast<size_t>(target)]);
        for (const auto& s : ids) order.push_back(s);
        for (const auto& m : packagesOverview_) {
            std::string mid = m.value("id", std::string());
            if (std::find(ids.begin(), ids.end(), mid) == ids.end()) order.push_back(mid);
        }
    }
    json out;
    if (ruleApiPost(L"/packages/reorder", json{{"order", order}}, out)) loadPackagesOverview(true);
}

void MainWindow::onNewPackage() {
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("New package"), tr("Package name:"), QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    json out;
    json body = {{"name", u8(name.trimmed())}, {"profileId", u8(selectedProfileId())}, {"enableOnProfile", true}};
    if (ruleApiPost(L"/packages", body, out)) {
        std::string newId = out.value("package", json::object()).value("id", std::string());
        loadPackagesOverview(false);
        if (!newId.empty()) loadPackageDetail(newId);
    }
}

void MainWindow::onRenamePackage() {
    if (packageDetailMeta_.value("builtin", false)) return;
    const std::string curName = packageDetailMeta_.value("name", std::string());
    const std::string curDesc = packageDetailMeta_.value("description", std::string());
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Rename package"));
    auto* form = new QFormLayout(&dlg);
    auto* nameEdit = new QLineEdit(qUtf8(curName), &dlg);
    nameEdit->setAccessibleName(tr("Package name"));
    auto* descEdit = new QLineEdit(qUtf8(curDesc), &dlg);
    descEdit->setAccessibleName(tr("Package description"));
    form->addRow(tr("Package name"), nameEdit);
    form->addRow(tr("Description"), descEdit);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted || nameEdit->text().trimmed().isEmpty()) return;
    json out;
    if (ruleApiPut(L"/packages/" + wpath(selectedPackageId_),
            json{{"name", u8(nameEdit->text().trimmed())}, {"description", u8(descEdit->text())}}, out)) {
        loadPackagesOverview(true);
    }
}

void MainWindow::onDuplicatePackage() {
    if (selectedPackageId_.empty()) return;
    QString suggested = packageDisplayName(packageDetailMeta_) + tr(" (copy)");
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("Duplicate as custom"), tr("Package name:"), QLineEdit::Normal, suggested, &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    json body = {
        {"duplicateFromPackageId", selectedPackageId_},
        {"name", u8(name.trimmed())},
        {"profileId", u8(selectedProfileId())},
        {"enableOnProfile", true}
    };
    json out;
    if (ruleApiPost(L"/packages", body, out)) {
        std::string newId = out.value("package", json::object()).value("id", std::string());
        loadPackagesOverview(false);
        if (!newId.empty()) loadPackageDetail(newId);
    }
}

void MainWindow::onDeletePackage() {
    if (packageDetailMeta_.value("builtin", false)) return;
    const auto answer = QMessageBox::question(this, tr("Delete package?"),
        tr("Delete this custom package and its rules from all profiles?"));
    if (answer != QMessageBox::Yes) return;
    json out;
    if (ruleApiDelete(L"/packages/" + wpath(selectedPackageId_), out)) {
        selectedPackageId_.clear();
        loadPackagesOverview(false);
    }
}

void MainWindow::onResetPackage() {
    if (!packageDetailMeta_.value("builtin", false)) return;
    const auto answer = QMessageBox::question(this, tr("Reset package to default?"),
        tr("Reset this built-in package's rules to defaults? Your profile's enable/disable choice is kept."));
    if (answer != QMessageBox::Yes) return;
    json out;
    if (ruleApiPost(L"/packages/" + wpath(selectedPackageId_) + L"/reset", json::object(), out)) {
        loadPackagesOverview(true);
    }
}

void MainWindow::onExportPackage() {
    if (selectedPackageId_.empty()) return;
    json out;
    if (!ruleApiGet(L"/packages/" + wpath(selectedPackageId_) + L"/export", out)) {
        QMessageBox::warning(this, tr("Error"), tr("Could not export package."));
        return;
    }
    const QString fileName = QString::fromStdString(selectedPackageId_) + QStringLiteral(".arpkg.json");
    QString path = QFileDialog::getSaveFileName(this, tr("Export package"), fileName,
        tr("Agent Redactor package (*.arpkg.json *.json)"));
    if (path.isEmpty()) return;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("Error"), tr("Could not write package file."));
        return;
    }
    f.write(QJsonDocument::fromJson(out.dump().c_str()).toJson(QJsonDocument::Indented));
}

void MainWindow::onImportPackage() {
    QString path = QFileDialog::getOpenFileName(this, tr("Import package"), QString(),
        tr("Agent Redactor package (*.arpkg.json *.json)"));
    if (path.isEmpty()) return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("Error"), tr("Could not read package file."));
        return;
    }
    const QByteArray bytes = f.readAll();
    auto parsed = json::parse(bytes.toStdString(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        QMessageBox::warning(this, tr("Invalid package"), tr("The selected file is not valid JSON package data."));
        return;
    }
    json dryBody = {{"document", parsed}, {"dryRun", true}};
    json dryOut;
    if (!ruleApiPost(L"/packages/import", dryBody, dryOut, false)) {
        QString msg = qUtf8(dryOut.value("message", std::string()));
        QMessageBox::warning(this, tr("Invalid package"), msg.isEmpty() ? tr("Package validation failed.") : msg);
        return;
    }
    std::string mode = "rename";
    if (dryOut.value("conflict", std::string()) != "none") {
        QMessageBox box(this);
        box.setWindowTitle(tr("Package already exists"));
        box.setText(tr("A package with the same name or ID already exists. Import as a new package instead?"));
        QPushButton* keepBtn = box.addButton(tr("Import as new"), QMessageBox::AcceptRole);
        QPushButton* repBtn = box.addButton(tr("Replace custom package"), QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel);
        box.exec();
        QAbstractButton* clicked = box.clickedButton();
        if (clicked == keepBtn) mode = "rename";
        else if (clicked == repBtn) mode = "replace";
        else return;
    }
    json body = {
        {"document", parsed},
        {"onConflict", mode},
        {"profileId", u8(selectedProfileId())},
        {"enableOnProfileId", u8(selectedProfileId())},
        {"enableOnProfile", true}
    };
    json out;
    if (ruleApiPost(L"/packages/import", body, out)) {
        std::string newId = out.value("package", json::object()).value("id", std::string());
        loadPackagesOverview(false);
        if (!newId.empty()) loadPackageDetail(newId);
    }
}

void MainWindow::onAddRuleFromForm() {
    if (selectedPackageId_.empty()) return;
    std::string value = u8(newRuleValueBox_->text().trimmed());
    if (value.empty()) return;
    bool isRegex = addRuleTypeRegex_->isChecked();
    json body;
    if (isRegex) {
        if (newRuleCaseCheck_->isChecked() && value.rfind("(?i)", 0) != 0) value = "(?i)" + value;
        body = {{"type", "regex"}, {"value", value}};
    } else {
        body = {
            {"type", "keyword"},
            {"value", value},
            {"case_sensitive", newRuleCaseCheck_->isChecked()},
            {"whole_word", newRuleWholeWordCheck_->isChecked()}
        };
    }
    std::string nm = u8(newRuleNameBox_->text().trimmed());
    if (!nm.empty()) body["name"] = nm;
    body["profileId"] = u8(selectedProfileId());
    json out;
    if (ruleApiPost(L"/packages/" + wpath(selectedPackageId_) + L"/rules", body, out)) {
        newRuleValueBox_->clear();
        newRuleNameBox_->clear();
        rulesStatusLabel_->setText(tr("Rule added."));
        loadPackageDetail(selectedPackageId_);
        loadPackagesOverview(true);
    }
}

void MainWindow::loadAllowlist() {
    if (!rulesPage_) return;
    json out;
    if (!ruleApiGet(L"/profiles/" + rulesProfileWid() + L"/allowlist", out)) return;
    allowlistEnabled_ = out.value("enabled", true);
    allowlistEntries_ = out.value("entries", json::array());
    renderAllowlistRows();
}

void MainWindow::renderAllowlistRows() {
    if (!allowRowsLayout_) return;
    {
        QSignalBlocker b(allowMasterCheck_);
        allowMasterCheck_->setChecked(allowlistEnabled_);
    }
    allowOffStatusLabel_->setText(allowlistEnabled_ ? QString() : tr("Allowlist is off: entries are ignored."));
    clearLayoutWidgets(allowRowsLayout_);
    const std::wstring pidW = rulesProfileWid();

    for (const auto& e : allowlistEntries_) {
        const bool isKw = e.value("type", std::string()) == "keyword";
        const std::string eid = e.value("id", std::string());
        auto* rowWidget = new QWidget(allowRowsWidget_);
        auto* rowLayout = new QHBoxLayout(rowWidget);
        rowLayout->setContentsMargins(2, 2, 2, 2);

        auto* enabled = new QCheckBox(rowWidget);
        enabled->setChecked(e.value("enabled", true));
        enabled->setAccessibleName(tr("Enable allowlist entry"));
        rowLayout->addWidget(enabled);

        if (isKw) {
            auto* caseBtn = new QPushButton(e.value("case_sensitive", false) ? tr("Yes") : tr("No"), rowWidget);
            caseBtn->setAccessibleName(tr("Allowlist case"));
            rowLayout->addWidget(caseBtn);
            connect(caseBtn, &QPushButton::clicked, this, [this, caseBtn, eid, pidW](void) {
                bool next = caseBtn->text() != tr("Yes");
                json out;
                if (ruleApiPut(L"/profiles/" + pidW + L"/allowlist/" + wpath(eid), json{{"case_sensitive", next}}, out, false)) {
                    caseBtn->setText(next ? tr("Yes") : tr("No"));
                }
            });
        }

        auto* valBox = new QLineEdit(qUtf8(e.value("value", std::string())), rowWidget);
        valBox->setAccessibleName(isKw ? tr("Allowlist keyword value") : tr("Allowlist regex value"));
        rowLayout->addWidget(valBox, 2);

        auto* nameBox = new QLineEdit(qUtf8(e.value("name", std::string())), rowWidget);
        nameBox->setAccessibleName(tr("Allowlist note"));
        nameBox->setPlaceholderText(tr("Note (optional)"));
        rowLayout->addWidget(nameBox, 1);

        if (isKw) {
            auto* ww = new QCheckBox(tr("Whole word"), rowWidget);
            ww->setChecked(e.value("whole_word", true));
            ww->setAccessibleName(tr("Allowlist whole word"));
            rowLayout->addWidget(ww);
            connect(ww, &QCheckBox::toggled, this, [this, eid, pidW](bool on) {
                if (rulesLoading_) return;
                json out;
                if (!ruleApiPut(L"/profiles/" + pidW + L"/allowlist/" + wpath(eid), json{{"whole_word", on}}, out, true)) loadAllowlist();
            });
        } else {
            auto* ic = new QCheckBox(tr("Ignore case"), rowWidget);
            std::string v = e.value("value", std::string());
            ic->setChecked(v.rfind("(?i)", 0) == 0);
            ic->setAccessibleName(tr("Allowlist regex ignore case"));
            rowLayout->addWidget(ic);
            connect(ic, &QCheckBox::toggled, this, [this, valBox, eid, pidW](bool on) {
                if (rulesLoading_) return;
                std::string cur = valBox->text().toStdString();
                std::string bare = cur.rfind("(?i)", 0) == 0 ? cur.substr(4) : cur;
                std::string nextPat = on ? std::string("(?i)") + bare : bare;
                json out;
                if (ruleApiPut(L"/profiles/" + pidW + L"/allowlist/" + wpath(eid), json{{"value", nextPat}}, out, true)) {
                    QSignalBlocker b(valBox);
                    valBox->setText(qUtf8(nextPat));
                }
            });
        }

        auto* del = new QPushButton(QString::fromUtf8("✕"), rowWidget);
        del->setAccessibleName(tr("Delete"));
        rowLayout->addWidget(del);

        connect(enabled, &QCheckBox::toggled, this, [this, enabled, eid, pidW](bool on) {
            if (rulesLoading_) return;
            json out;
            if (!ruleApiPut(L"/profiles/" + pidW + L"/allowlist/" + wpath(eid), json{{"enabled", on}}, out, false)) {
                QSignalBlocker b(enabled);
                enabled->setChecked(!on);
            }
        });
        connect(valBox, &QLineEdit::editingFinished, this, [this, valBox, eid, pidW]() {
            json out;
            ruleApiPut(L"/profiles/" + pidW + L"/allowlist/" + wpath(eid), json{{"value", u8(valBox->text().trimmed())}}, out);
        });
        connect(nameBox, &QLineEdit::editingFinished, this, [this, nameBox, eid, pidW]() {
            json out;
            ruleApiPut(L"/profiles/" + pidW + L"/allowlist/" + wpath(eid), json{{"name", u8(nameBox->text().trimmed())}}, out, false);
        });
        connect(del, &QPushButton::clicked, this, [this, eid]() {
            json out;
            if (appState_->client().DeleteJson(L"/profiles/" + rulesProfileWid() + L"/allowlist/" + wpath(eid), out)) loadAllowlist();
        });

        allowRowsLayout_->addWidget(rowWidget);
    }
    allowRowsLayout_->addStretch();
}

void MainWindow::updateAllowAddFormForType() {
    if (!allowTypeRegex_ || !allowNewCaseCheck_ || !allowNewWholeCheck_) return;
    bool isRegex = allowTypeRegex_->isChecked();
    QSignalBlocker b(allowNewCaseCheck_);
    allowNewCaseCheck_->setText(isRegex ? tr("Ignore case") : tr("Case sensitive"));
    allowNewWholeCheck_->setVisible(!isRegex);
    allowNewValueBox_->setPlaceholderText(tr("Text or regex to keep unredacted"));
}

void MainWindow::onToggleAllowlistMaster(bool on) {
    if (rulesLoading_) return;
    json out;
    if (!appState_->client().PutJson(L"/profiles/" + rulesProfileWid() + L"/allowlist-enabled",
            json{{"enabled", on}}, out)) {
        QSignalBlocker b(allowMasterCheck_);
        allowMasterCheck_->setChecked(!on);
        return;
    }
    allowlistEnabled_ = on;
    allowOffStatusLabel_->setText(allowlistEnabled_ ? QString() : tr("Allowlist is off: entries are ignored."));
}

void MainWindow::onAddAllowlistFromForm() {
    std::string rawVal = u8(allowNewValueBox_->text());
    if (rawVal.empty()) return;
    bool isRegex = allowTypeRegex_->isChecked();
    json body;
    if (isRegex) {
        std::string v = rawVal;
        if (allowNewCaseCheck_->isChecked() && v.rfind("(?i)", 0) != 0) v = "(?i)" + v;
        body = {{"type", "regex"}, {"value", v}};
    } else {
        body = {
            {"type", "keyword"},
            {"value", rawVal},
            {"case_sensitive", allowNewCaseCheck_->isChecked()},
            {"whole_word", allowNewWholeCheck_->isChecked()}
        };
    }
    std::string nm = u8(allowNewNameBox_->text().trimmed());
    if (!nm.empty()) body["name"] = nm;

    json out;
    bool ok = appState_->client().PostJson(L"/profiles/" + rulesProfileWid() + L"/allowlist", body, out);
    if (!ok && out.value("error", std::string()) == "broad_allow_entry") {
        const auto answer = QMessageBox::warning(this, tr("Allowlist entry is very broad"),
            tr("This entry could suppress redaction for many secrets or large parts of prompts. Are you sure you want to add it?"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer == QMessageBox::Yes) {
            body["confirmBroad"] = true;
            ok = appState_->client().PostJson(L"/profiles/" + rulesProfileWid() + L"/allowlist", body, out);
        }
    }
    if (ok) {
        allowNewValueBox_->clear();
        allowNewNameBox_->clear();
        loadAllowlist();
    } else {
        QMessageBox::warning(this, tr("Validation Error"), qUtf8(out.value("message", std::string())));
    }
}

void MainWindow::onRunTestRules() {
    const std::string text = u8(testInputEdit_->toPlainText());
    json body = {{"text", text}, {"includeRules", testMode_ != 1}, {"includeAiModel", testMode_ != 0}};
    json out;
    if (!ruleApiPost(L"/profiles/" + rulesProfileWid() + L"/test-redaction", body, out, false)) {
        testSummaryLabel_->setText(qUtf8(out.value("message", std::string())));
        return;
    }
    testOutputEdit_->setPlainText(qUtf8(out.value("redactedText", std::string())));
    json reds = out.value("redactions", json::array());
    json als = out.value("allowlisted", json::array());
    QString summary = tr("Redacted (%1) and allowlisted (%2)").arg(reds.size()).arg(als.size()) + QStringLiteral("\n");
    for (const auto& r : reds) {
        summary += qUtf8(r.value("label", std::string())) + QStringLiteral("  <-  ")
            + qUtf8(r.value("matchedText", std::string()));
        const QString rn = qUtf8(r.value("ruleName", std::string()));
        const QString pt = qUtf8(r.value("piiType", std::string()));
        if (!rn.isEmpty()) summary += QStringLiteral("  (") + rn + QStringLiteral(")");
        else if (!pt.isEmpty()) summary += QStringLiteral("  (") + pt + QStringLiteral(")");
        summary += QStringLiteral("\n");
    }
    testSummaryLabel_->setText(summary);
}
