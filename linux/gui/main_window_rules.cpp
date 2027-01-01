#include "main_window.h"
#include "agent_radio_button.h"
#include "translator_loader.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QIcon>
#include <QFrame>
#include <QMouseEvent>
#include <QTextDocument>
#include <QTextBlock>
#include <QTextLayout>
#include <QResizeEvent>
#include <cmath>
#include <QStyle>
#include <QDialog>
#include <QDialogButtonBox>
#include <QInputDialog>
#include <QSet>
#include <QLayout>
#include <QSignalBlocker>
#include <QFileDialog>
#include <QFile>
#include <QFormLayout>
#include <QFontDatabase>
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
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cctype>
#include <functional>
#include <set>

#include "app_state.h"
#include "utils.h"

using namespace AgentRedactor;

namespace {

QString qUtf8(const std::string& s) { return QString::fromUtf8(s.c_str(), static_cast<int>(s.size())); }
std::string u8(const QString& s) { return s.toUtf8().toStdString(); }

std::wstring wpath(const std::string& s) { return Utils::Utf8ToWide(s); }

QFont rowFont() {
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPixelSize(13);
    return f;
}

class PackageRowFrame : public QFrame {
public:
    std::function<void()> onActivate;
    explicit PackageRowFrame(QWidget* parent = nullptr) : QFrame(parent) {
        setAttribute(Qt::WA_StyledBackground, true);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    }

protected:
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && onActivate) onActivate();
        QFrame::mouseReleaseEvent(event);
    }
};

class RuleValueEdit : public QPlainTextEdit {
public:
    std::function<void()> onFocusOut;
    bool fitting_ = false;

    explicit RuleValueEdit(QWidget* parent = nullptr) : QPlainTextEdit(parent) {
        setFont(rowFont());
        setLineWrapMode(QPlainTextEdit::WidgetWidth);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setTabChangesFocus(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(document(), &QTextDocument::contentsChanged, this, [this] { fitHeight(); });
    }

    void fitHeight() {
        if (fitting_) return;
        fitting_ = true;
        if (viewport() && viewport()->width() > 0)
            document()->setTextWidth(viewport()->width());
        int docH = 0;
        for (QTextBlock b = document()->begin(); b.isValid(); b = b.next())
            docH = qMax(docH, static_cast<int>(std::ceil(
                document()->documentLayout()->blockBoundingRect(b).bottom())));
        // QSS padding 4px top/bottom (8) + 1px border (2) + ~4px slack (4) = 14px.
        const int needed = docH + 14;
        const int target = qBound(32, needed, 320);
        if (height() != target) setFixedHeight(target);
        const auto policy = needed > 320 ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff;
        if (verticalScrollBarPolicy() != policy) setVerticalScrollBarPolicy(policy);
        fitting_ = false;
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QPlainTextEdit::resizeEvent(event);
        fitHeight();
    }

    void focusOutEvent(QFocusEvent* event) override {
        QPlainTextEdit::focusOutEvent(event);
        if (onFocusOut) onFocusOut();
    }
};

QString i18nFieldText(const json& obj, const char* field, QString tag) {
    tag.replace(QLatin1Char('_'), QLatin1Char('-'));
    auto it = obj.find("i18n");
    if (it == obj.end() || !it->is_object()) return QString();
    const json& map = *it;
    auto readField = [&](const std::string& key) -> QString {
        auto e = map.find(key);
        if (e == map.end() || !e->is_object()) return QString();
        auto f = e->find(field);
        if (f == e->end() || !f->is_string() || f->get<std::string>().empty()) return QString();
        return qUtf8(f->get<std::string>());
    };
    std::string t = u8(tag);
    QString out = readField(t);
    if (!out.isEmpty()) return out;
    size_t dash = t.find('-');
    if (dash != std::string::npos) {
        out = readField(t.substr(0, dash));
        if (!out.isEmpty()) return out;
    }
    for (auto m = map.begin(); m != map.end(); ++m) {
        if (m.value().is_object() && m.value().value("default", false)) {
            out = readField(m.key());
            if (!out.isEmpty()) return out;
        }
    }
    return QString();
}

void clearLayoutWidgets(QLayout* layout) {
    if (!layout) return;
    while (QLayoutItem* item = layout->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        if (QLayout* child = item->layout()) clearLayoutWidgets(child);
        delete item;
    }
}

QString collapsedDisclosure(Qt::LayoutDirection dir) {
    return dir == Qt::RightToLeft ? QString::fromUtf8("\u25c0  ") : QString::fromUtf8("\u25b6  ");
}

void applyPatternBoxDirection(QLineEdit* edit, bool isRegex) {
    if (!edit) return;
    if (isRegex) {
        edit->setLayoutDirection(Qt::LeftToRight);
        edit->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    } else {
        edit->unsetLayoutDirection();
        edit->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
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
    const QString tag = translator_ ? translator_->currentTag() : QStringLiteral("en");
    if (meta.contains("i18n")) {
        QString s = i18nFieldText(meta, "name", tag);
        if (!s.isEmpty()) return s;
    }
    const std::string id = meta.value("id", std::string());
    const std::string name = meta.value("name", std::string());
    if (id == "user.custom.default" && name == "Custom rules") return tr("Custom rules");
    return name.empty() ? tr("(unnamed)") : qUtf8(name);
}

QString MainWindow::packageDescriptionText(const json& meta) const {
    const QString tag = translator_ ? translator_->currentTag() : QStringLiteral("en");
    if (meta.contains("i18n")) {
        QString s = i18nFieldText(meta, "description", tag);
        if (!s.isEmpty()) return s;
    }
    return qUtf8(meta.value("description", std::string()));
}

QString MainWindow::ruleDisplayName(const json& r) const {
    const QString tag = translator_ ? translator_->currentTag() : QStringLiteral("en");
    if (r.contains("i18n")) {
        QString s = i18nFieldText(r, "name", tag);
        if (!s.isEmpty()) return s;
    }
    return qUtf8(r.value("name", std::string()));
}

void MainWindow::buildRulesPage() {
    rulesPage_ = new QWidget(this);
    auto* pageLayout = new QVBoxLayout(rulesPage_);
    pageLayout->setContentsMargins(22, 16, 22, 16);
    pageLayout->setSpacing(10);

    // Top bar of Rules area: Packages/Allowlist sub-tabs on the left, scope on the right.
    auto* subBar = new QHBoxLayout;
    subBar->setSpacing(8);
    rulesPackagesSubBtn_ = new QPushButton(tr("Packages"), rulesPage_);
    rulesPackagesSubBtn_->setObjectName(QStringLiteral("rulesPackagesSubTab"));
    rulesPackagesSubBtn_->setCheckable(false);
    rulesAllowlistSubBtn_ = new QPushButton(tr("Allowlist"), rulesPage_);
    rulesAllowlistSubBtn_->setObjectName(QStringLiteral("rulesAllowlistSubTab"));
    rulesAllowlistSubBtn_->setCheckable(false);
    for (auto* b : {rulesPackagesSubBtn_, rulesAllowlistSubBtn_}) {
        b->setProperty("topTab", true);
        b->setProperty("sel", false);
    }
    connect(rulesPackagesSubBtn_, &QPushButton::clicked, this, [this] { showRulesSubTab(0); });
    connect(rulesAllowlistSubBtn_, &QPushButton::clicked, this, [this] { showRulesSubTab(1); });
    subBar->addWidget(rulesPackagesSubBtn_);
    subBar->addWidget(rulesAllowlistSubBtn_);
    subBar->addStretch();
    newPackageBtn_ = new QPushButton(rulesPage_);
    newPackageBtn_->setObjectName(QStringLiteral("newPackageBtn"));
    addBuiltinBtn_ = new QPushButton(rulesPage_);
    addBuiltinBtn_->setObjectName(QStringLiteral("addBuiltinPackagesBtn"));
    importPackageBtn_ = new QPushButton(rulesPage_);
    importPackageBtn_->setObjectName(QStringLiteral("importPackageBtn"));
    exportPackageBtn_ = new QPushButton(rulesPage_);
    exportPackageBtn_->setObjectName(QStringLiteral("exportPackageBtn"));
    for (auto* b : {newPackageBtn_, addBuiltinBtn_, importPackageBtn_, exportPackageBtn_}) {
        b->setProperty("compact", true);
    }
    rulesScopeLabel_ = new QLabel(rulesPage_);
    rulesScopeLabel_->setObjectName(QStringLiteral("rulesScopeLabel"));
    rulesScopeLabel_->setProperty("hint", true);
    rulesScopeLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    subBar->addWidget(rulesScopeLabel_);
    auto* subBarHost = new QWidget(rulesPage_);
    subBarHost->setAccessibleName(QStringLiteral("rulesSubTabBar"));
    subBarHost->setLayout(subBar);
    pageLayout->addWidget(subBarHost);

    connect(newPackageBtn_, &QPushButton::clicked, this, &MainWindow::onNewPackage);
    connect(addBuiltinBtn_, &QPushButton::clicked, this, &MainWindow::onAddBuiltinPackages);
    connect(importPackageBtn_, &QPushButton::clicked, this, &MainWindow::onImportPackage);
    connect(exportPackageBtn_, &QPushButton::clicked, this, &MainWindow::onExportPackage);
    connect(profileList_, &QListWidget::currentRowChanged, this, [this](int) {
        if (rulesScopeLabel_) {
            QString alias = (profileList_ && profileList_->currentItem()) ? profileList_->currentItem()->text() : QString();
            rulesScopeLabel_->setText(tr("Profile: %1").arg(alias));
        }
        updateTestModeUi();
    });

    rulesSubStack_ = new QStackedWidget(rulesPage_);
    rulesSubStack_->setObjectName(QStringLiteral("rulesSubStack"));

    // ---- Packages sub-page (Windows PackagesPanel layout) ----
    auto* pkgPage = new QWidget(rulesSubStack_);
    auto* pkgOuter = new QVBoxLayout(pkgPage);
    pkgOuter->setContentsMargins(0, 0, 0, 0);
    pkgOuter->setSpacing(0);

    // Package header banner spanning both columns below.
    auto* detailCard = new QGroupBox(QString(), pkgPage);
    detailCard->setProperty("card", true);
    detailCard->setObjectName(QStringLiteral("packageDetailsCard"));
    detailCard->setAccessibleName(tr("Package details"));
    auto* detailLayout = new QVBoxLayout(detailCard);
    detailLayout->setContentsMargins(0, 0, 0, 0);
    detailLayout->setSpacing(6);

    auto* detailTopRow = new QHBoxLayout;
    detailTopRow->setSpacing(6);
    pkgTitleLabel_ = new QLabel(detailCard);
    pkgTitleLabel_->setProperty("cardTitle", true);
    pkgTitleLabel_->setWordWrap(true);
    detailTopRow->addWidget(pkgTitleLabel_, 1);

    renamePackageBtn_ = new QPushButton(detailCard);
    renamePackageBtn_->setObjectName(QStringLiteral("renamePackageBtn"));
    duplicatePackageBtn_ = new QPushButton(detailCard);
    duplicatePackageBtn_->setObjectName(QStringLiteral("duplicatePackageBtn"));
    deletePackageBtn_ = new QPushButton(detailCard);
    deletePackageBtn_->setObjectName(QStringLiteral("deletePackageBtn"));
    for (auto* b : {renamePackageBtn_, duplicatePackageBtn_, deletePackageBtn_}) {
        b->setProperty("compact", true);
        detailTopRow->addWidget(b, 0, Qt::AlignVCenter);
    }
    detailLayout->addLayout(detailTopRow);

    pkgMetaLabel_ = new QLabel(detailCard);
    pkgMetaLabel_->setProperty("hint", true);
    pkgMetaLabel_->setWordWrap(true);
    detailLayout->addWidget(pkgMetaLabel_);

    pkgDescBox_ = new QLineEdit(detailCard);
    pkgDescBox_->setObjectName(QStringLiteral("packageDescriptionBox"));
    pkgDescBox_->setAccessibleName(tr("Package description"));
    detailLayout->addWidget(pkgDescBox_);
    pkgOuter->addWidget(detailCard);

    connect(pkgDescBox_, &QLineEdit::editingFinished, this, [this] {
        if (rulesLoading_ || packageDetailMeta_.value("builtin", false) || selectedPackageId_.empty()) return;
        const QString cur = pkgDescBox_->text();
        const QString orig = packageDescriptionText(packageDetailMeta_);
        if (cur == orig) return;
        json out;
        if (ruleApiPut(L"/packages/" + wpath(selectedPackageId_), json{{"description", u8(cur)}}, out, false)) {
            packageDetailMeta_["description"] = u8(cur);
            for (auto& m : packagesOverview_) {
                if (m.value("id", std::string()) == selectedPackageId_) m["description"] = u8(cur);
            }
            rulesStatusLabel_->setText(tr("Saved"));
        } else {
            pkgDescBox_->setText(orig);
            QMessageBox::warning(this, tr("Error"), qUtf8(out.value("message", std::string())));
        }
    });

    auto* bodyRow = new QHBoxLayout;
    bodyRow->setSpacing(12);
    bodyRow->setContentsMargins(0, 10, 0, 0);

    // Left package list card (280 px, Windows PkgListCardBorder).
    auto* leftBox = new QGroupBox(QString(), pkgPage);
    leftBox->setProperty("card", true);
    leftBox->setObjectName(QStringLiteral("packageListCard"));
    leftBox->setAccessibleName(tr("Packages"));
    leftBox->setFixedWidth(280);
    auto* leftLayout = new QVBoxLayout(leftBox);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(6);

    packageSearchBox_ = new QLineEdit(leftBox);
    packageSearchBox_->setObjectName(QStringLiteral("packageSearchBox"));
    packageSearchBox_->setAccessibleName(tr("Search packages"));
    packageSearchBox_->setPlaceholderText(tr("Search packages or rules"));
    leftLayout->addWidget(packageSearchBox_);

    auto* listScroll = new QScrollArea(leftBox);
    listScroll->setObjectName(QStringLiteral("packageListScroll"));
    listScroll->setWidgetResizable(true);
    listScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    listScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    packageListRowsWidget_ = new QWidget(listScroll);
    packageListLayout_ = new QVBoxLayout(packageListRowsWidget_);
    packageListLayout_->setContentsMargins(0, 0, 0, 0);
    packageListLayout_->setSpacing(4);
    listScroll->setWidget(packageListRowsWidget_);
    leftLayout->addWidget(listScroll, 1);

    auto* pkgActionGrid = new QGridLayout;
    pkgActionGrid->setContentsMargins(0, 4, 0, 0);
    pkgActionGrid->setHorizontalSpacing(8);
    pkgActionGrid->setVerticalSpacing(4);
    for (auto* b : { newPackageBtn_, addBuiltinBtn_, importPackageBtn_, exportPackageBtn_ }) {
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    pkgActionGrid->addWidget(newPackageBtn_, 0, 0);
    pkgActionGrid->addWidget(addBuiltinBtn_, 0, 1);
    pkgActionGrid->addWidget(importPackageBtn_, 1, 0);
    pkgActionGrid->addWidget(exportPackageBtn_, 1, 1);
    leftLayout->addLayout(pkgActionGrid);
    bodyRow->addWidget(leftBox, 0);

    // Right column: one scroll area over section header, add toggle/card, and flat rule rows.
    auto* rulesScroll = new QScrollArea(pkgPage);
    rulesScroll->setObjectName(QStringLiteral("rulesColumnScroll"));
    rulesScroll->setWidgetResizable(true);
    rulesScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    rulesScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    rulesScroll->setMinimumHeight(180);

    auto* rightContent = new QWidget(rulesScroll);
    auto* rightContentLayout = new QVBoxLayout(rightContent);
    rightContentLayout->setContentsMargins(2, 0, 2, 0);
    rightContentLayout->setSpacing(8);

    auto* sectionHeaderRow = new QHBoxLayout;
    sectionHeaderRow->setSpacing(10);
    rulesCountTitleLabel_ = new QLabel(rightContent);
    rulesCountTitleLabel_->setProperty("sectionTitle", true);
    sectionHeaderRow->addWidget(rulesCountTitleLabel_, 1);
    rulesStatusLabel_ = new QLabel(rightContent);
    rulesStatusLabel_->setProperty("hint", true);
    rulesStatusLabel_->setWordWrap(true);
    rulesStatusLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    sectionHeaderRow->addWidget(rulesStatusLabel_, 1);
    rightContentLayout->addLayout(sectionHeaderRow);

    addRuleToggleBtn_ = new QPushButton(rightContent);
    addRuleToggleBtn_->setObjectName(QStringLiteral("addRuleToggleBtn"));
    addRuleToggleBtn_->setProperty("addToggle", true);
    addRuleToggleBtn_->setAccessibleName(tr("Add rule"));
    rightContentLayout->addWidget(addRuleToggleBtn_);

    addCard_ = new QGroupBox(tr("Add rule"), rightContent);
    addCard_->setObjectName(QStringLiteral("addRuleCard"));
    auto* addCardLayout = new QVBoxLayout(addCard_);
    addCardLayout->setContentsMargins(0, 0, 0, 0);
    addCardLayout->setSpacing(8);

    addToLabel_ = new QLabel(addCard_);
    addToLabel_->setProperty("hint", true);
    addCardLayout->addWidget(addToLabel_);

    auto* typeRow = new QHBoxLayout;
    typeRow->setSpacing(16);
    addRuleTypeKeyword_ = new AgentRadioButton(tr("Keyword"), addCard_);
    addRuleTypeKeyword_->setObjectName(QStringLiteral("addRuleTypeKeyword"));
    addRuleTypeKeyword_->setChecked(true);
    addRuleTypeRegex_ = new AgentRadioButton(tr("Regex"), addCard_);
    addRuleTypeRegex_->setObjectName(QStringLiteral("addRuleTypeRegex"));
    typeRow->addWidget(addRuleTypeKeyword_);
    typeRow->addWidget(addRuleTypeRegex_);
    typeRow->addStretch();
    addCardLayout->addLayout(typeRow);

    auto* valRow = new QHBoxLayout;
    valRow->setSpacing(8);
    newRuleValueBox_ = new QLineEdit(addCard_);
    newRuleValueBox_->setAccessibleName(tr("New rule value"));
    newRuleValueBox_->setObjectName(QStringLiteral("newRuleValueBox"));
    newRuleNameBox_ = new QLineEdit(addCard_);
    newRuleNameBox_->setAccessibleName(tr("Rule name (optional)"));
    newRuleNameBox_->setObjectName(QStringLiteral("newRuleNameBox"));
    newRuleNameBox_->setFixedWidth(170);
    valRow->addWidget(newRuleValueBox_, 1);
    valRow->addWidget(newRuleNameBox_, 0);
    addCardLayout->addLayout(valRow);

    auto* optRow = new QHBoxLayout;
    optRow->setSpacing(16);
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
    rightContentLayout->addWidget(addCard_);

    auto* rulesCard = new QGroupBox(QString(), rightContent);
    rulesCard->setProperty("plainContainer", true);
    rulesCard->setObjectName(QStringLiteral("packageRulesCard"));
    rulesCard->setAccessibleName(tr("Package rules"));
    auto* rulesCardLayout = new QVBoxLayout(rulesCard);
    rulesCardLayout->setContentsMargins(0, 0, 0, 0);
    ruleRowsWidget_ = new QWidget(rulesCard);
    ruleRowsLayout_ = new QVBoxLayout(ruleRowsWidget_);
    ruleRowsLayout_->setContentsMargins(0, 0, 0, 0);
    ruleRowsLayout_->setSpacing(0);
    rulesCardLayout->addWidget(ruleRowsWidget_);
    rightContentLayout->addWidget(rulesCard, 1);

    rulesScroll->setWidget(rightContent);
    bodyRow->addWidget(rulesScroll, 1);

    pkgOuter->addLayout(bodyRow, 1);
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
    allowTypeKeyword_ = new AgentRadioButton(tr("Keyword"), allowAddCard);
    allowTypeKeyword_->setChecked(true);
    allowTypeRegex_ = new AgentRadioButton(tr("Regex"), allowAddCard);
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

    connect(packageSearchBox_, &QLineEdit::textChanged, this, [this] {
        if (rulesLoading_) return;
        renderPackageList();
        if (!selectedPackageId_.empty()) renderRuleRows();
    });
    connect(renamePackageBtn_, &QPushButton::clicked, this, &MainWindow::onRenamePackage);
    connect(duplicatePackageBtn_, &QPushButton::clicked, this, &MainWindow::onDuplicatePackage);
    connect(deletePackageBtn_, &QPushButton::clicked, this, &MainWindow::onDeletePackage);
    connect(addRuleTypeKeyword_, &QRadioButton::toggled, this, [this](bool on) { if (on) updateAddRuleFormForType(); });
    connect(addRuleTypeRegex_, &QRadioButton::toggled, this, [this](bool on) { if (on) updateAddRuleFormForType(); });
    connect(addRuleBtn_, &QPushButton::clicked, this, &MainWindow::onAddRuleFromForm);
    connect(addRuleToggleBtn_, &QPushButton::clicked, this, [this] {
        if (packageDetailMeta_.value("builtin", false)) return;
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
    if (rulesScopeLabel_) {
        QString alias = (profileList_ && profileList_->currentItem()) ? profileList_->currentItem()->text() : QString();
        rulesScopeLabel_->setText(tr("Profile: %1").arg(alias));
    }
    newPackageBtn_->setText(tr("New"));
    newPackageBtn_->setToolTip(tr("New package"));
    newPackageBtn_->setAccessibleName(tr("New package"));
    addBuiltinBtn_->setText(tr("Built-in"));
    addBuiltinBtn_->setToolTip(tr("Add built-in packages"));
    addBuiltinBtn_->setAccessibleName(tr("Add built-in packages"));
    importPackageBtn_->setText(tr("Import"));
    importPackageBtn_->setToolTip(tr("Import..."));
    importPackageBtn_->setAccessibleName(tr("Import..."));
    exportPackageBtn_->setText(tr("Export"));
    exportPackageBtn_->setToolTip(tr("Export..."));
    exportPackageBtn_->setAccessibleName(tr("Export..."));
    renamePackageBtn_->setText(tr("Rename"));
    duplicatePackageBtn_->setText(tr("Duplicate as custom"));
    deletePackageBtn_->setText(tr("Delete package"));
    addRuleTypeKeyword_->setText(tr("Keyword"));
    addRuleTypeRegex_->setText(tr("Regex"));
    newRuleWholeWordCheck_->setText(tr("Whole word"));
    addRuleBtn_->setText(tr("Add"));
    pkgDescBox_->setPlaceholderText(tr("Description (optional)"));
    pkgDescBox_->setAccessibleName(tr("Package description"));
    allowMasterCheck_->setText(tr("Enable allowlist for this profile"));
    allowTypeKeyword_->setText(tr("Keyword"));
    allowTypeRegex_->setText(tr("Regex"));
    allowNewWholeCheck_->setText(tr("Whole word"));
    allowNewCaseCheck_->setText(tr("Case sensitive"));
    allowAddBtn_->setText(tr("Add"));
    if (packageSearchBox_) {
        packageSearchBox_->setPlaceholderText(tr("Search packages or rules"));
        packageSearchBox_->setAccessibleName(tr("Search packages"));
    }
    if (testRunBtn_) {
        testRunBtn_->setText(tr("Run test"));
        testRunBtn_->setAccessibleName(tr("Run test"));
    }
    if (testCopyBtn_) {
        testCopyBtn_->setText(tr("Copy"));
        testCopyBtn_->setAccessibleName(tr("Copy"));
    }
    if (testClearBtn_) testClearBtn_->setText(tr("Clear"));
    if (testInputEdit_) {
        testInputEdit_->setPlaceholderText(tr("Paste sample text here to preview redactions and allowlist matches..."));
        testInputEdit_->setAccessibleName(tr("Test input text"));
        testOutputEdit_->setAccessibleName(tr("Test output text"));
    }
    if (testModeRulesBtn_) testModeRulesBtn_->setText(tr("Rules only"));
    if (testModeModelBtn_) testModeModelBtn_->setText(tr("Model only"));
    if (testModeAllBtn_) testModeAllBtn_->setText(tr("Rules + Model"));
    if (addRuleToggleBtn_) {
        addRuleToggleBtn_->setAccessibleName(tr("Add rule"));
        addRuleToggleBtn_->setText((addRuleExpanded_ ? QString::fromUtf8("▼  ") : collapsedDisclosure(layoutDirection())) + tr("Add rule"));
    }
    if (auto* g = findChild<QGroupBox*>(QStringLiteral("addRuleCard"))) g->setTitle(tr("Add rule"));
    if (auto* d = findChild<QGroupBox*>(QStringLiteral("packageDetailsCard"))) d->setAccessibleName(tr("Package details"));
    if (auto* p = findChild<QGroupBox*>(QStringLiteral("packageRulesCard"))) p->setAccessibleName(tr("Package rules"));
    if (auto* l = findChild<QGroupBox*>(QStringLiteral("packageListCard"))) l->setAccessibleName(tr("Packages"));
    if (auto* g = findChild<QGroupBox*>(QStringLiteral("allowAddCard"))) g->setTitle(tr("Add to allowlist"));
    if (auto* g = findChild<QGroupBox*>(QStringLiteral("allowListCard"))) g->setTitle(tr("Allowlist entries"));
    updateAddRuleFormForType();
    updateAllowAddFormForType();
    updateTestModeUi();
}

void MainWindow::updateQuickStartUi(bool expanded, bool persist) {
    quickStartExpanded_ = expanded;
    if (quickStartBody_) quickStartBody_->setVisible(expanded);
    if (quickStartToggleBtn_) {
        quickStartToggleBtn_->setText(expanded ? QString::fromUtf8("▼") : collapsedDisclosure(layoutDirection()).trimmed());
        quickStartToggleBtn_->setAccessibleName(tr("How to use Agent Redactor"));
    }
    if (quickStartTitleLabel_) quickStartTitleLabel_->setText(tr("How to use Agent Redactor"));
    if (persist && !uiSettingsGuard_) {
        json out;
        appState_->client().PutJson(L"/settings/ui", json{{"quickstart_expanded", expanded}}, out);
    }
}

void MainWindow::showRulesSubTab(int index) {
    rulesSubTab_ = index;
    if (!rulesSubStack_) return;
    rulesSubStack_->setCurrentIndex(index);
    for (auto* b : {rulesPackagesSubBtn_, rulesAllowlistSubBtn_}) {
        const bool sel = (b == rulesPackagesSubBtn_) ? (index == 0) : (index == 1);
        b->setProperty("sel", sel);
        b->style()->unpolish(b);
        b->style()->polish(b);
    }
    if (index == 0 && !isRulesRowEditing()) loadPackagesOverview(true);
    if (index == 1) loadAllowlist();
}

QWidget* MainWindow::buildTestPage() {
    auto* testPage = new QWidget(mainTabsStack_);
    auto* outer = new QVBoxLayout(testPage);
    outer->setContentsMargins(22, 16, 22, 16);
    outer->setSpacing(0);

    // Windows PanelTest: one card containing mode buttons, input, buttons, output, summary.
    auto* testBox = new QGroupBox(QString(), testPage);
    testBox->setProperty("card", true);
    testBox->setObjectName(QStringLiteral("testRulesCard"));
    testBox->setAccessibleName(tr("Test rules"));
    auto* testBodyLayout = new QVBoxLayout(testBox);
    testBodyLayout->setContentsMargins(0, 0, 0, 0);
    testBodyLayout->setSpacing(0);

    auto* modeRow = new QHBoxLayout;
    modeRow->setSpacing(8);
    modeRow->setContentsMargins(0, 0, 0, 4);
    testModeRulesBtn_ = new QPushButton(tr("Rules only"), testBox);
    testModeRulesBtn_->setObjectName(QStringLiteral("testModeRulesBtn"));
    testModeModelBtn_ = new QPushButton(tr("Model only"), testBox);
    testModeModelBtn_->setObjectName(QStringLiteral("testModeModelBtn"));
    testModeAllBtn_ = new QPushButton(tr("Rules + Model"), testBox);
    testModeAllBtn_->setObjectName(QStringLiteral("testModeAllBtn"));
    for (auto* b : {testModeRulesBtn_, testModeModelBtn_, testModeAllBtn_}) {
        b->setProperty("topTab", true);
        b->setProperty("sel", false);
        modeRow->addWidget(b, 0);
    }
    testScopeLabel_ = new QLabel(testBox);
    testScopeLabel_->setObjectName(QStringLiteral("testScopeLabel"));
    testScopeLabel_->setProperty("hint", true);
    modeRow->addSpacing(8);
    modeRow->addWidget(testScopeLabel_, 1);
    testBodyLayout->addLayout(modeRow);

    testInputEdit_ = new QPlainTextEdit(testBox);
    testInputEdit_->setObjectName(QStringLiteral("testInputBox"));
    testInputEdit_->setAccessibleName(tr("Test input text"));
    testInputEdit_->setMinimumHeight(80);
    testInputEdit_->setMaximumHeight(170);
    testInputEdit_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    QFont testMono = rowFont();
    testInputEdit_->setFont(testMono);
    testBodyLayout->addWidget(testInputEdit_, 0);

    auto* testBtnRow = new QHBoxLayout;
    testBtnRow->setSpacing(12);
    testBtnRow->setContentsMargins(0, 6, 0, 6);
    testRunBtn_ = new QPushButton(tr("Run test"), testBox);
    testRunBtn_->setObjectName(QStringLiteral("testRunBtn"));
    testRunBtn_->setProperty("accent", true);
    testCopyBtn_ = new QPushButton(tr("Copy"), testBox);
    testCopyBtn_->setObjectName(QStringLiteral("testCopyBtn"));
    testClearBtn_ = new QPushButton(tr("Clear"), testBox);
    testClearBtn_->setObjectName(QStringLiteral("testClearBtn"));
    testBtnRow->addWidget(testRunBtn_, 0);
    testBtnRow->addWidget(testCopyBtn_, 0);
    testBtnRow->addWidget(testClearBtn_, 0);
    testBtnRow->addStretch(1);
    testBodyLayout->addLayout(testBtnRow);

    testOutputEdit_ = new QPlainTextEdit(testBox);
    testOutputEdit_->setReadOnly(true);
    testOutputEdit_->setObjectName(QStringLiteral("testOutputBox"));
    testOutputEdit_->setAccessibleName(tr("Test output text"));
    testOutputEdit_->setMinimumHeight(100);
    testOutputEdit_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    testOutputEdit_->setFont(testMono);
    testBodyLayout->addWidget(testOutputEdit_, 1);

    auto* summaryScroll = new QScrollArea(testBox);
    summaryScroll->setObjectName(QStringLiteral("testSummaryScroll"));
    summaryScroll->setWidgetResizable(true);
    summaryScroll->setMaximumHeight(170);
    summaryScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    summaryScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    testSummaryLabel_ = new QLabel(summaryScroll);
    testSummaryLabel_->setWordWrap(true);
    testSummaryLabel_->setObjectName(QStringLiteral("testSummaryLabel"));
    summaryScroll->setWidget(testSummaryLabel_);
    testBodyLayout->addWidget(summaryScroll, 0);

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
    connect(testCopyBtn_, &QPushButton::clicked, this, [this] {
        if (QClipboard* cb = QGuiApplication::clipboard())
            cb->setText(testOutputEdit_ ? testOutputEdit_->toPlainText() : QString());
    });
    connect(testRunBtn_, &QPushButton::clicked, this, &MainWindow::onRunTestRules);

    retranslateRulesUi();
    return testPage;
}

void MainWindow::updateTestModeUi() {
    if (!testModeRulesBtn_) return;
    for (auto* b : {testModeRulesBtn_, testModeModelBtn_, testModeAllBtn_}) {
        int idx = (b == testModeRulesBtn_) ? 0 : (b == testModeModelBtn_ ? 1 : 2);
        const bool sel = (testMode_ == idx);
        if (b->property("sel").toBool() != sel) {
            b->setProperty("sel", sel);
            b->style()->unpolish(b);
            b->style()->polish(b);
        }
    }
    if (testScopeLabel_) {
        QString alias = (profileList_ && profileList_->currentItem()) ? profileList_->currentItem()->text() : selectedProfileId();
        testScopeLabel_->setText(tr("Testing profile: %1").arg(alias));
    }
}

bool MainWindow::isRulesRowEditing() const {
    if (!rulesPage_) return false;
    QWidget* fw = QApplication::focusWidget();
    if (auto* edit = qobject_cast<QLineEdit*>(fw))
        return !edit->isReadOnly() && rulesPage_->isAncestorOf(edit);
    if (auto* edit = qobject_cast<QPlainTextEdit*>(fw))
        return !edit->isReadOnly() && rulesPage_->isAncestorOf(edit);
    return false;
}

void MainWindow::onToggleDisabledPackagesGroup() {
    disabledPackagesExpanded_ = !disabledPackagesExpanded_;
    renderPackageList();
    retranslateRulesUi();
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
    if (selectedPackageId_ != prevId) addRuleExpanded_ = false;
    renderPackageList();
    if (!selectedPackageId_.empty()) loadPackageDetail(selectedPackageId_);
    retranslateRulesUi();
}

void MainWindow::renderPackageList() {
    if (!packageListLayout_ || !packageListRowsWidget_) return;
    const QString filter = packageSearchBox_ ? packageSearchBox_->text().trimmed().toLower() : QString();
    rulesLoading_ = true;
    clearLayoutWidgets(packageListLayout_);
    disabledGroupBtn_ = nullptr;

    int enabledCount = 0, disabledCount = 0;
    for (const auto& m : packagesOverview_) {
        if (m.value("enabledForProfile", false)) ++enabledCount; else ++disabledCount;
    }

    auto matchesFilter = [&](const json& m) {
        if (filter.isEmpty()) return true;
        return packageDisplayName(m).toLower().contains(filter) ||
            packageDescriptionText(m).toLower().contains(filter);
    };

    auto makeRow = [&](const json& m) {
        const std::string pkgId = m.value("id", std::string());
        const QString name = packageDisplayName(m);
        const bool isEnabled = m.value("enabledForProfile", false);
        const bool isSelected = (pkgId == selectedPackageId_);
        const bool builtin = m.value("builtin", false);

        auto* rowWidget = new PackageRowFrame(packageListRowsWidget_);
        rowWidget->setObjectName(QStringLiteral("PkgRow_") + qUtf8(pkgId));
        rowWidget->setProperty("pkgRowCard", true);
        rowWidget->setProperty("selected", isSelected);
        rowWidget->setAccessibleName(name);
        rowWidget->setToolTip(name);
        auto* rowHBox = new QHBoxLayout(rowWidget);
        rowHBox->setContentsMargins(6, 6, 4, 6);
        rowHBox->setSpacing(6);

        auto* enableCb = new QCheckBox(rowWidget);
        enableCb->setChecked(isEnabled);
        enableCb->setAccessibleName(tr("Enable package") + QStringLiteral(": ") + name);
        enableCb->setToolTip(tr("Enable package") + QStringLiteral(": ") + name);
        enableCb->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        enableCb->setCursor(Qt::ArrowCursor);
        connect(enableCb, &QCheckBox::toggled, this, [this, pkgId](bool on) {
            if (rulesLoading_) return;
            onTogglePackageForProfile(pkgId, on);
        });
        rowHBox->addWidget(enableCb, 0, Qt::AlignVCenter);

        auto* textCol = new QWidget(rowWidget);
        auto* textLayout = new QVBoxLayout(textCol);
        textLayout->setContentsMargins(0, 0, 0, 0);
        textLayout->setSpacing(2);

        auto* titleLbl = new QLabel(name, textCol);
        QFont nf = titleLbl->font();
        nf.setWeight(QFont::DemiBold);
        titleLbl->setFont(nf);
        titleLbl->setWordWrap(true);
        titleLbl->setAttribute(Qt::WA_TransparentForMouseEvents);
        titleLbl->setFocusPolicy(Qt::NoFocus);
        textLayout->addWidget(titleLbl);

        const QString badges = builtin ? tr("Built-in") : tr("Custom");
        auto* subLbl = new QLabel(tr("Used by %1 profiles").arg(m.value("enabledProfileCount", 0)) + QStringLiteral("  |  ") + badges, textCol);
        subLbl->setProperty("pkgSub", true);
        subLbl->setWordWrap(true);
        subLbl->setAttribute(Qt::WA_TransparentForMouseEvents);
        subLbl->setFocusPolicy(Qt::NoFocus);
        textLayout->addWidget(subLbl);
        rowHBox->addWidget(textCol, 1);

        auto* arrows = new QVBoxLayout;
        arrows->setSpacing(2);
        arrows->setContentsMargins(0, 0, 0, 0);
        auto* upBtn = new QPushButton(QString::fromUtf8("\u25B2"), rowWidget);
        auto* downBtn = new QPushButton(QString::fromUtf8("\u25BC"), rowWidget);
        for (auto* ab : {upBtn, downBtn}) {
            ab->setProperty("pkgArrow", true);
            ab->setFixedSize(24, 18);
            ab->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
            ab->setCursor(Qt::ArrowCursor);
        }
        upBtn->setAccessibleName(tr("Move up"));
        upBtn->setToolTip(tr("Move up"));
        downBtn->setAccessibleName(tr("Move down"));
        downBtn->setToolTip(tr("Move down"));
        connect(upBtn, &QPushButton::clicked, this, [this, pkgId] { movePackage(pkgId, -1); });
        connect(downBtn, &QPushButton::clicked, this, [this, pkgId] { movePackage(pkgId, 1); });
        arrows->addWidget(upBtn, 0, Qt::AlignTop);
        arrows->addWidget(downBtn, 0, Qt::AlignTop);
        arrows->addStretch(1);
        rowHBox->addLayout(arrows, 0);

        rowWidget->onActivate = [this, pkgId](void) {
            if (pkgId == selectedPackageId_ && packageDetailMeta_.value("id", std::string()) == pkgId) return;
            addRuleExpanded_ = false;
            selectedPackageId_ = pkgId;
            loadPackageDetail(pkgId);
        };
        return rowWidget;
    };

    auto* headerLbl = new QLabel(tr("Enabled (%1)").arg(enabledCount), packageListRowsWidget_);
    headerLbl->setProperty("colHeader", true);
    packageListLayout_->addWidget(headerLbl);

    for (const auto& m : packagesOverview_) {
        if (!m.value("enabledForProfile", false) || !matchesFilter(m)) continue;
        packageListLayout_->addWidget(makeRow(m));
    }

    disabledGroupBtn_ = new QPushButton(
        (disabledPackagesExpanded_ ? QString::fromUtf8("▼  ") : collapsedDisclosure(layoutDirection()))
            + tr("Disabled packages") + QStringLiteral(" (") + QString::number(disabledCount) + QStringLiteral(")"),
        packageListRowsWidget_);
    disabledGroupBtn_->setObjectName(QStringLiteral("disabledPackagesGroupBtn"));
    disabledGroupBtn_->setProperty("groupHeader", true);
    disabledGroupBtn_->setAccessibleName(tr("Disabled packages"));
    disabledGroupBtn_->setFlat(true);
    connect(disabledGroupBtn_, &QPushButton::clicked, this, &MainWindow::onToggleDisabledPackagesGroup);
    packageListLayout_->addWidget(disabledGroupBtn_);

    if (disabledPackagesExpanded_) {
        for (const auto& m : packagesOverview_) {
            if (m.value("enabledForProfile", false) || !matchesFilter(m)) continue;
            packageListLayout_->addWidget(makeRow(m));
        }
    }
    packageListLayout_->addStretch(1);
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
    const bool builtinDetail = packageDetailMeta_.value("builtin", false);
    if (builtinDetail || packageChanged) addRuleExpanded_ = false;
    renderPackageList();
    renderRuleRows();
}

void MainWindow::renderRuleRows() {
    if (!ruleRowsLayout_) return;
    clearLayoutWidgets(ruleRowsLayout_);
    const bool builtin = packageDetailMeta_.value("builtin", false);
    const std::string pkgId = selectedPackageId_;

    pkgTitleLabel_->setText(packageDisplayName(packageDetailMeta_));
    pkgMetaLabel_->setText(
        tr("Used by %1 profiles").arg(packageDetailMeta_.value("enabledProfileCount", 0))
        + QStringLiteral("  |  ") + (builtin ? tr("Built-in") : tr("Custom"))
        + QStringLiteral("  |  ")
        + tr("%1 rules").arg(packageDetailMeta_.value("ruleCount", packageDetailRules_.size())));
    const QString descText = packageDescriptionText(packageDetailMeta_);
    {
        QSignalBlocker b(pkgDescBox_);
        pkgDescBox_->setText(descText);
    }
    pkgDescBox_->setReadOnly(builtin);
    pkgDescBox_->setProperty("borderless", builtin);
    pkgDescBox_->style()->unpolish(pkgDescBox_);
    pkgDescBox_->style()->polish(pkgDescBox_);
    addToLabel_->setText(tr("Add to package: %1").arg(packageDisplayName(packageDetailMeta_)));
    addToLabel_->setVisible(!builtin);
    if (addRuleToggleBtn_) {
        addRuleToggleBtn_->setVisible(!builtin);
        addRuleToggleBtn_->setText((addRuleExpanded_ ? QString::fromUtf8("▼  ") : collapsedDisclosure(layoutDirection())) + tr("Add rule"));
    }
    if (addCard_) addCard_->setVisible(!builtin && addRuleExpanded_);

    renamePackageBtn_->setVisible(!builtin);
    duplicatePackageBtn_->setVisible(builtin);
    deletePackageBtn_->setVisible(true);
    if (rulesCountTitleLabel_)
        rulesCountTitleLabel_->setText(tr("%1 rules").arg(packageDetailRules_.size()));

    const QString searchQ = packageSearchBox_ ? packageSearchBox_->text().trimmed().toLower() : QString();

    for (const auto& r : packageDetailRules_) {
        const bool isKw = r.value("type", std::string()) == "keyword";
        const std::string rid = r.value("id", std::string());
        const std::string pkgCopy = pkgId;
        const std::string ridCopy = rid;
        const std::string val = r.value("value", std::string());
        const QString nm = builtin ? ruleDisplayName(r) : qUtf8(r.value("name", std::string()));

        if (!searchQ.isEmpty()) {
            const QString hay = (nm + QLatin1Char(' ') + qUtf8(r.value("name", std::string())) + QLatin1Char(' ') + qUtf8(val)).toLower();
            if (!hay.contains(searchQ)) continue;
        }

        const bool baseEnabled = r.value("enabledForProfile", r.value("enabled", true));

        auto* rowWidget = new QWidget(ruleRowsWidget_);
        rowWidget->setAttribute(Qt::WA_StyledBackground, true);
        rowWidget->setStyleSheet(QStringLiteral("background-color: transparent; border-bottom: 1px solid rgba(128, 128, 128, 70);"));
        auto* colLayout = new QVBoxLayout(rowWidget);
        colLayout->setContentsMargins(2, 2, 2, 6);
        colLayout->setSpacing(4);

        auto* topRow = new QHBoxLayout;
        topRow->setSpacing(8);

        auto* enabled = new QCheckBox(rowWidget);
        enabled->setProperty("roleTag", QStringLiteral("enabled"));
        enabled->setChecked(baseEnabled);
        enabled->setAccessibleName(isKw ? tr("Enable keyword") : tr("Enable pattern"));
        topRow->addWidget(enabled, 0, Qt::AlignVCenter);

        auto* typeLabel = new QLabel(isKw ? tr("Keyword") : tr("Regex"), rowWidget);
        typeLabel->setProperty("ruleType", true);
        typeLabel->setProperty("roleTag", QStringLiteral("type"));
        typeLabel->setMinimumWidth(54);
        topRow->addWidget(typeLabel, 0, Qt::AlignVCenter);

        auto* nameBox = new QLineEdit(rowWidget);
        nameBox->setText(nm);
        nameBox->setPlaceholderText(tr("Name (optional)"));
        nameBox->setAccessibleName(tr("Rule name"));
        nameBox->setProperty("roleTag", QStringLiteral("name"));
        nameBox->setMinimumWidth(80);
        nameBox->setReadOnly(builtin);
        topRow->addWidget(nameBox, 1);

        auto* valueBox = new RuleValueEdit(rowWidget);
        valueBox->setPlainText(qUtf8(val));
        valueBox->setAccessibleName(isKw ? tr("Keyword text") : tr("Regex pattern"));
        valueBox->setProperty("roleTag", QStringLiteral("value"));
        valueBox->setReadOnly(builtin);
        if (!isKw) valueBox->setLayoutDirection(Qt::LeftToRight);
        else valueBox->unsetLayoutDirection();

        if (!builtin) {
            if (isKw) {
                auto* caseBtn = new QPushButton(r.value("case_sensitive", true) ? tr("Yes") : tr("No"), rowWidget);
                caseBtn->setFixedWidth(64);
                caseBtn->setToolTip(tr("Case sensitive"));
                topRow->addWidget(caseBtn, 0, Qt::AlignVCenter);
                connect(caseBtn, &QPushButton::clicked, this, [this, caseBtn, pkgCopy, ridCopy](void) {
                    bool next = caseBtn->text() != tr("Yes");
                    json out;
                    if (ruleApiPut(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy),
                            json{{"case_sensitive", next}}, out)) {
                        caseBtn->setText(next ? tr("Yes") : tr("No"));
                        for (auto& pr : packageDetailRules_) {
                            if (pr.value("id", std::string()) == ridCopy) pr["case_sensitive"] = next;
                        }
                    }
                });

                auto* ww = new QCheckBox(tr("Whole word"), rowWidget);
                ww->setChecked(r.value("whole_word", false));
                ww->setAccessibleName(tr("Keyword whole word"));
                topRow->addWidget(ww, 0, Qt::AlignVCenter);
                connect(ww, &QCheckBox::toggled, this, [this, pkgCopy, ridCopy](bool on) {
                    if (rulesLoading_) return;
                    json out;
                    ruleApiPut(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy), json{{"whole_word", on}}, out, false);
                });
            } else {
                auto* ic = new QCheckBox(tr("Ignore case"), rowWidget);
                std::string trimmed = val;
                while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) trimmed.erase(trimmed.begin());
                ic->setChecked(trimmed.rfind("(?i)", 0) == 0);
                ic->setAccessibleName(tr("Regex ignore case"));
                topRow->addWidget(ic, 0, Qt::AlignVCenter);
                connect(ic, &QCheckBox::toggled, this, [this, ic, valueBox, pkgCopy, ridCopy](bool on) {
                    if (rulesLoading_) return;
                    QString cur = valueBox->toPlainText();
                    int lead = 0;
                    while (lead < cur.size() && cur.at(lead).isSpace()) ++lead;
                    QString bare = (lead == 0 ? cur : cur.mid(lead));
                    if (bare.startsWith(QStringLiteral("(?i)"))) bare = bare.mid(4);
                    QString nextPat = on ? (QStringLiteral("(?i)") + bare) : bare;
                    json out;
                    if (ruleApiPut(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy),
                            json{{"value", u8(nextPat)}}, out, false)) {
                        for (auto& pr : packageDetailRules_) {
                            if (pr.value("id", std::string()) == ridCopy) pr["value"] = u8(nextPat);
                        }
                        QSignalBlocker b(valueBox);
                        valueBox->setPlainText(nextPat);
                        valueBox->fitHeight();
                    } else {
                        QSignalBlocker b(ic);
                        ic->setChecked(!on);
                    }
                });
            }

            auto* del = new QPushButton(rowWidget);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
            const QIcon trashIcon = style()->standardIcon(QStyle::SP_TrashIcon);
#else
            const QIcon trashIcon;
#endif
            if (!trashIcon.isNull()) del->setIcon(trashIcon);
            else del->setText(QString::fromUtf8("\u2715"));
            del->setToolTip(tr("Delete"));
            del->setFixedSize(34, 28);
            del->setAccessibleName(tr("Delete"));
            topRow->addWidget(del, 0, Qt::AlignVCenter);
            connect(del, &QPushButton::clicked, this, [this, pkgCopy, ridCopy]() {
                json out;
                if (ruleApiDelete(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy), out)) {
                    for (auto it = packageDetailRules_.begin(); it != packageDetailRules_.end(); ++it) {
                        if (it->value("id", std::string()) == ridCopy) { packageDetailRules_.erase(it); break; }
                    }
                    renderRuleRows();
                    renderPackageList();
                }
            });
        }

        colLayout->addLayout(topRow);
        colLayout->addWidget(valueBox, 0);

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

        if (!builtin) {
            auto* saveTimer = new QTimer(valueBox);
            saveTimer->setSingleShot(true);
            saveTimer->setInterval(800);
            auto persistValue = [this, valueBox, pkgCopy, ridCopy]() {
                if (rulesLoading_) return;
                QString txt = valueBox->toPlainText().trimmed();
                if (txt.isEmpty()) return;
                std::string bodyVal = u8(txt);
                for (auto& pr : packageDetailRules_) {
                    if (pr.value("id", std::string()) == ridCopy) {
                        if (pr.value("value", std::string()) == bodyVal) return;
                        break;
                    }
                }
                json out;
                if (ruleApiPut(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy),
                        json{{"value", bodyVal}}, out, false)) {
                    for (auto& pr : packageDetailRules_) {
                        if (pr.value("id", std::string()) == ridCopy) pr["value"] = bodyVal;
                    }
                    if (valueBox->toPlainText() != qUtf8(bodyVal)) {
                        QSignalBlocker b(valueBox);
                        valueBox->setPlainText(qUtf8(bodyVal));
                        valueBox->fitHeight();
                    }
                    rulesStatusLabel_->setText(tr("Saved"));
                } else {
                    QMessageBox::warning(this, tr("Validation Error"), qUtf8(out.value("message", std::string())));
                }
            };
            valueBox->onFocusOut = persistValue;
            connect(valueBox, &QPlainTextEdit::textChanged, this, [saveTimer](void) {
                saveTimer->start();
            });
            connect(saveTimer, &QTimer::timeout, this, persistValue);

            auto* nameTimer = new QTimer(nameBox);
            nameTimer->setSingleShot(true);
            nameTimer->setInterval(900);
            auto persistName = [this, nameBox, pkgCopy, ridCopy]() {
                if (rulesLoading_) return;
                std::string nv = nameBox->text().trimmed().toStdString();
                json out;
                if (ruleApiPut(L"/packages/" + wpath(pkgCopy) + L"/rules/" + wpath(ridCopy),
                        json{{"name", nv}}, out, false)) {
                    for (auto& pr : packageDetailRules_) {
                        if (pr.value("id", std::string()) == ridCopy) pr["name"] = nv;
                    }
                }
            };
            connect(nameBox, &QLineEdit::editingFinished, this, persistName);
            connect(nameBox, &QLineEdit::textChanged, this, [nameTimer](const QString&) {
                nameTimer->start();
            });
            connect(nameTimer, &QTimer::timeout, this, persistName);
        }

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
    applyPatternBoxDirection(newRuleValueBox_, isRegex);
}

void MainWindow::onTogglePackageForProfile(const std::string& pkgId, bool enabled) {
    if (rulesLoading_ || pkgId.empty()) return;
    json out;
    bool ok = appState_->client().PutJson(
        L"/profiles/" + rulesProfileWid() + L"/packages/" + wpath(pkgId),
        json{{"enabled", enabled}}, out);
    if (!ok) {
        QMessageBox::warning(this, tr("Error"), qUtf8(out.value("message", std::string())));
    }
    loadPackagesOverview(true);
}

void MainWindow::movePackage(const std::string& pkgId, int delta) {
    if (pkgId.empty()) return;
    json order = json::array();
    std::vector<std::string> ids, dids;
    for (const auto& m : packagesOverview_) {
        std::string mid = m.value("id", std::string());
        if (m.value("enabledForProfile", false)) ids.push_back(mid);
        else dids.push_back(mid);
    }
    std::vector<std::string>* group = nullptr;
    for (auto* g : {&ids, &dids}) {
        for (size_t i = 0; i < g->size(); ++i) if ((*g)[i] == pkgId) group = g;
    }
    if (!group) return;
    size_t idx = 0;
    for (size_t i = 0; i < group->size(); ++i) if ((*group)[i] == pkgId) idx = i;
    long target = static_cast<long>(idx) + delta;
    if (target < 0 || target >= static_cast<long>(group->size())) return;
    std::swap((*group)[idx], (*group)[static_cast<size_t>(target)]);
    for (const auto& s : ids) order.push_back(s);
    for (const auto& s : dids) order.push_back(s);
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
    const bool builtin = packageDetailMeta_.value("builtin", false);
    const auto answer = QMessageBox::question(this, tr("Delete package?"),
        builtin ? tr("Remove this built-in package from all profiles? You can add it back later with Add built-in packages.")
                : tr("Delete this custom package and its rules from all profiles?"));
    if (answer != QMessageBox::Yes) return;
    json out;
    if (ruleApiDelete(L"/packages/" + wpath(selectedPackageId_), out)) {
        selectedPackageId_.clear();
        loadPackagesOverview(false);
    }
}

void MainWindow::onAddBuiltinPackages() {
    json cat;
    if (!ruleApiGet(L"/builtin-packages/catalog?profile=" + rulesProfileWid(), cat)) return;
    std::vector<json> items;
    for (const auto& item : cat.value("packages", json::array())) items.push_back(item);

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Add built-in packages"));
    dlg.resize(820, 560);
    auto* rootLayout = new QVBoxLayout(&dlg);

    auto* filterRow = new QHBoxLayout;
    auto* availRb = new QRadioButton(tr("Available to add"), &dlg);
    auto* allRb = new QRadioButton(tr("All"), &dlg);
    availRb->setObjectName(QStringLiteral("builtinAvailFilter"));
    allRb->setObjectName(QStringLiteral("builtinAllFilter"));
    availRb->setChecked(true);
    filterRow->addWidget(availRb);
    filterRow->addWidget(allRb);
    filterRow->addStretch();
    rootLayout->addLayout(filterRow);

    auto* searchEdit = new QLineEdit(&dlg);
    searchEdit->setObjectName(QStringLiteral("builtinAddSearchBox"));
    searchEdit->setPlaceholderText(tr("Search packages or rules"));
    searchEdit->setAccessibleName(tr("Search packages or rules"));
    rootLayout->addWidget(searchEdit);

    auto* scroll = new QScrollArea(&dlg);
    scroll->setWidgetResizable(true);
    auto* rowsWidget = new QWidget(scroll);
    auto* rowsLayout = new QVBoxLayout(rowsWidget);
    rowsLayout->setContentsMargins(4, 4, 4, 4);
    scroll->setWidget(rowsWidget);
    rootLayout->addWidget(scroll, 1);

    auto* enableCheck = new QCheckBox(tr("Enable for current profile"), &dlg);
    enableCheck->setObjectName(QStringLiteral("builtinAddEnableCheck"));
    enableCheck->setAccessibleName(tr("Enable for current profile"));
    enableCheck->setChecked(true);
    rootLayout->addWidget(enableCheck);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    auto* okBtn = buttons->button(QDialogButtonBox::Ok);
    okBtn->setText(tr("Add"));
    okBtn->setAccessibleName(tr("Add"));
    okBtn->setObjectName(QStringLiteral("builtinAddOkBtn"));
    okBtn->setEnabled(false);
    rootLayout->addWidget(buttons);

    std::set<std::string> selectedIds;
    std::function<void()> refresh;
    refresh = [&]() {
        clearLayoutWidgets(rowsLayout);
        const QString q = searchEdit->text().trimmed().toLower();
        const bool showAll = allRb->isChecked();
        for (const auto& it : items) {
            const std::string id = it.value("id", std::string());
            const bool installed = it.value("installed", false);
            if (!showAll && installed) continue;
            const QString name = packageDisplayName(it);
            const QString desc = packageDescriptionText(it);
            if (!q.isEmpty() && !name.toLower().contains(q) && !desc.toLower().contains(q)) continue;

            auto* rowWidget = new QWidget(rowsWidget);
            auto* colLayout = new QVBoxLayout(rowWidget);
            colLayout->setContentsMargins(2, 4, 2, 6);
            auto* rowTop = new QHBoxLayout;
            auto* cb = new QCheckBox(rowWidget);
            cb->setObjectName(QStringLiteral("builtinAddCheck_") + qUtf8(id));
            cb->setAccessibleName(name);
            cb->setEnabled(!installed);
            cb->setChecked(selectedIds.count(id) > 0);
            rowTop->addWidget(cb);

            auto* labelsCol = new QVBoxLayout;
            auto* nameLabel = new QLabel(name, rowWidget);
            QFont nf = nameLabel->font();
            nf.setBold(true);
            nameLabel->setFont(nf);
            labelsCol->addWidget(nameLabel);
            if (!desc.isEmpty()) {
                auto* descLabel = new QLabel(desc, rowWidget);
                descLabel->setWordWrap(true);
                descLabel->setProperty("hint", true);
                labelsCol->addWidget(descLabel);
            }
            auto* metaLabel = new QLabel(
                tr("%1 rule(s)").arg(it.value("rules", json::array()).size()) + (installed ? QStringLiteral("  |  ") + tr("Added") : QString()),
                rowWidget);
            metaLabel->setProperty("hint", true);
            labelsCol->addWidget(metaLabel);
            rowTop->addLayout(labelsCol, 1);

            auto* previewBtn = new QPushButton(tr("Rules"), rowWidget);
            previewBtn->setAccessibleName(tr("Show rules: %1").arg(name));
            previewBtn->setObjectName(QStringLiteral("builtinPreviewBtn_") + qUtf8(id));
            rowTop->addWidget(previewBtn);
            colLayout->addLayout(rowTop);

            auto* previewBox = new QWidget(rowWidget);
            auto* previewLayout = new QVBoxLayout(previewBox);
            previewLayout->setContentsMargins(24, 0, 4, 4);
            for (const auto& r : it.value("rules", json::array())) {
                const QString rname = ruleDisplayName(r);
                auto* pl = new QLabel((rname.isEmpty() ? QString() : rname + QStringLiteral(": ")) + qUtf8(r.value("value", std::string())), previewBox);
                pl->setWordWrap(true);
                pl->setTextInteractionFlags(Qt::TextSelectableByMouse);
                pl->setProperty("hint", true);
                previewLayout->addWidget(pl);
            }
            previewBox->setVisible(false);
            colLayout->addWidget(previewBox);

            connect(cb, &QCheckBox::toggled, &dlg, [&, id, defEnabled = it.value("defaultEnabled", true)](bool on) {
                if (on) selectedIds.insert(id);
                else selectedIds.erase(id);
                if (on) enableCheck->setChecked(defEnabled);
                okBtn->setEnabled(!selectedIds.empty());
            });
            connect(previewBtn, &QPushButton::clicked, &dlg, [previewBox]() {
                previewBox->setVisible(!previewBox->isVisible());
            });

            rowsLayout->addWidget(rowWidget);
        }
        rowsLayout->addStretch();
    };

    connect(availRb, &QRadioButton::toggled, &dlg, [&refresh](bool) { refresh(); });
    connect(allRb, &QRadioButton::toggled, &dlg, [&refresh](bool) { refresh(); });
    connect(searchEdit, &QLineEdit::textChanged, &dlg, [&refresh](const QString&) { refresh(); });
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    refresh();
    if (dlg.exec() != QDialog::Accepted || selectedIds.empty()) return;

    json ids = json::array();
    std::string firstId;
    for (const auto& it : items) {
        const std::string id = it.value("id", std::string());
        if (selectedIds.count(id)) {
            if (firstId.empty()) firstId = id;
            ids.push_back(id);
        }
    }
    json body = {
        {"packageIds", ids},
        {"profileId", u8(selectedProfileId())},
        {"enableOnProfile", enableCheck->isChecked()}
    };
    json out;
    if (ruleApiPost(L"/builtin-packages/install", body, out)) {
        selectedPackageId_ = firstId;
        loadPackagesOverview(true);
        rulesStatusLabel_->setText(tr("Built-in packages added."));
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
    if (selectedPackageId_.empty() || packageDetailMeta_.value("builtin", false)) return;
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
        applyPatternBoxDirection(valBox, !isKw);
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
    applyPatternBoxDirection(allowNewValueBox_, isRegex);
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
        QString summary = tr("Redacted") + QStringLiteral(" (") + QString::number(reds.size()) + QStringLiteral("):\n");
    for (const auto& r : reds) {
        summary += QStringLiteral("  ") + qUtf8(r.value("label", std::string())) + QStringLiteral("  <-  ")
            + qUtf8(r.value("matchedText", std::string()));
        const QString rn = qUtf8(r.value("ruleName", std::string()));
        const QString pt = qUtf8(r.value("piiType", std::string()));
        if (!rn.isEmpty()) summary += QStringLiteral("  (") + rn + QStringLiteral(")");
        else if (!pt.isEmpty()) summary += QStringLiteral("  (") + pt + QStringLiteral(")");
        summary += QLatin1Char('\n');
    }
    summary += QLatin1Char('\n') + tr("Kept by allowlist") + QStringLiteral(" (") + QString::number(als.size()) + QStringLiteral("):\n");
    for (const auto& am : als) {
        summary += QStringLiteral("  ") + qUtf8(am.value("text", std::string()));
        const QString en = qUtf8(am.value("entryName", std::string()));
        if (!en.isEmpty()) summary += QStringLiteral("  (") + en + QStringLiteral(")");
        summary += QLatin1Char('\n');
    }
    testSummaryLabel_->setText(summary);
}
