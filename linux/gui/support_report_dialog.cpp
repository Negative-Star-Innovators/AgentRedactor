#include "support_report_dialog.h"

#include "app_state.h"
#include "constants.h"

#include <QCheckBox>
#include <QClipboard>
#include <QDesktopServices>
#include <QFrame>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QStackedLayout>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

SupportReportDialog::SupportReportDialog(AppState* appState, QWidget* parent)
    : QDialog(parent), appState_(appState), network_(new QNetworkAccessManager(this)) {
    setObjectName(QStringLiteral("supportReportDialog"));
    setWindowTitle(tr("Report a problem"));
    setModal(true);
    resize(680, 720);

    formPage_ = new QWidget(this);
    auto* formPageLayout = new QVBoxLayout(formPage_);
    formPageLayout->setContentsMargins(20, 12, 20, 12);
    formPageLayout->setSpacing(8);
    auto* formScroll = new QScrollArea(formPage_);
    formScroll->setObjectName(QStringLiteral("supportReportScroll"));
    formScroll->setFrameShape(QFrame::NoFrame);
    formScroll->setWidgetResizable(true);
    formScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* formContent = new QWidget(formScroll);
    auto* layout = new QVBoxLayout(formContent);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    auto* intro = new QLabel(tr("Send a report to Negative Star Innovators. Nothing is sent until you review the information below and select Send report."), formContent);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* links = new QHBoxLayout;
    links->setContentsMargins(0, 0, 0, 0);
    links->setSpacing(16);
    const QString linkSide = layoutDirection() == Qt::RightToLeft ? QStringLiteral("right") : QStringLiteral("left");
    const QString linkStyle = QStringLiteral(
        "QPushButton { border: none; background: transparent; padding: 0px; text-align: %1; color: %2; text-decoration: underline; }")
        .arg(linkSide, palette().color(QPalette::Link).name());
    auto* privacy = new QPushButton(tr("Privacy policy"), formContent);
    privacy->setFlat(true);
    privacy->setMinimumHeight(28);
    privacy->setStyleSheet(linkStyle);
    connect(privacy, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://agentredactor.negativestarinnovators.com/privacy")));
    });
    auto* support = new QPushButton(QStringLiteral("support@negativestarinnovators.com"), formContent);
    support->setFlat(true);
    support->setMinimumHeight(28);
    support->setStyleSheet(linkStyle);
    connect(support, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("mailto:support@negativestarinnovators.com")));
    });
    links->addWidget(privacy);
    links->addWidget(support);
    links->addStretch(1);
    layout->addLayout(links);

    QString engineVersion = QStringLiteral("unavailable");
    if (appState_ && appState_->lastStatus().is_object()) {
        engineVersion = QString::fromStdString(appState_->lastStatus().value("engineVersion", std::string("unavailable")));
    }
#ifdef AR_SELFRELEASE
    const QString channel = QStringLiteral("self-release");
    const QString package = QStringLiteral("appimage");
#else
    const QString channel = QStringLiteral("development");
    const QString package = QStringLiteral("development");
#endif
    const QString architecture = QSysInfo::currentCpuArchitecture().contains(QStringLiteral("arm"), Qt::CaseInsensitive)
        ? QStringLiteral("arm64") : QStringLiteral("x64");
#ifdef AR_VERSION_STRING
    const QString appVersion = QStringLiteral(AR_VERSION_STRING);
#else
    const QString appVersion = QStringLiteral("dev");
#endif
    build_ = QJsonObject{
        {QStringLiteral("appVersion"), appVersion},
        {QStringLiteral("engineVersion"), engineVersion},
        {QStringLiteral("os"), QStringLiteral("linux")},
        {QStringLiteral("osVersion"), QSysInfo::productVersion()},
        {QStringLiteral("arch"), architecture},
        {QStringLiteral("channel"), channel},
        {QStringLiteral("package"), package},
    };
    auto* buildHeader = new QLabel(tr("Information that will be sent"), formContent);
    buildHeader->setWordWrap(true);
    layout->addWidget(buildHeader);
    auto* buildCard = new QFrame(formContent);
    buildCard->setObjectName(QStringLiteral("supportReportBuildCard"));
    buildCard->setStyleSheet(QStringLiteral(
        "QFrame#supportReportBuildCard { border: 1px solid rgba(128, 128, 128, 90); border-radius: 6px; }"));
    auto* buildLayout = new QVBoxLayout(buildCard);
    buildLayout->setContentsMargins(10, 8, 10, 8);
    buildLayout->setSpacing(0);
    auto* buildText = new QLabel(buildCard);
    buildText->setWordWrap(true);
    buildText->setTextFormat(Qt::PlainText);
    buildText->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    buildText->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    buildText->setText(tr("App: %1 (engine %2)\nOS: %3 %4 | Arch: %5\nChannel: %6 | Package: %7")
        .arg(appVersion, engineVersion, QStringLiteral("Linux"), QSysInfo::productVersion(), architecture, channel, package));
    buildLayout->addWidget(buildText);
    layout->addWidget(buildCard);

    emailEdit_ = new QLineEdit(formContent);
    emailEdit_->setObjectName(QStringLiteral("supportReportEmail"));
    emailEdit_->setMaxLength(254);
    emailEdit_->setPlaceholderText(QStringLiteral("you@example.com"));
    auto* emailLabel = new QLabel(tr("Email address (optional, only for replies about this report)"), formContent);
    emailLabel->setWordWrap(true);
    emailLabel->setBuddy(emailEdit_);
    layout->addWidget(emailLabel);
    layout->addWidget(emailEdit_);

    descriptionEdit_ = new QPlainTextEdit(formContent);
    descriptionEdit_->setObjectName(QStringLiteral("supportReportDescription"));
    descriptionEdit_->setPlaceholderText(tr("Describe the problem, what you expected, and steps to reproduce it."));
    descriptionEdit_->setFixedHeight(80);
    auto* descriptionLabel = new QLabel(tr("What went wrong? (required)"), formContent);
    descriptionLabel->setWordWrap(true);
    descriptionLabel->setBuddy(descriptionEdit_);
    layout->addWidget(descriptionLabel);
    layout->addWidget(descriptionEdit_);

    includeLogsCheck_ = new QCheckBox(tr("Include logs"), formContent);
    includeLogsCheck_->setObjectName(QStringLiteral("supportReportIncludeLogs"));
    includeLogsCheck_->setChecked(true);
    includeLogsCheck_->setMinimumHeight(28);
    layout->addWidget(includeLogsCheck_);
    auto* hint = new QLabel(tr("Review the logs below. If anything looks sensitive, deselect Include logs."), formContent);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    logsStatus_ = new QLabel(formContent);
    logsStatus_->setWordWrap(true);
    logsStatus_->setVisible(true);
    layout->addWidget(logsStatus_);
    logsContainer_ = new QWidget(formContent);
    logsContainer_->setObjectName(QStringLiteral("supportReportLogs"));
    logsItemsLayout_ = new QVBoxLayout(logsContainer_);
    logsItemsLayout_->setContentsMargins(0, 0, 0, 0);
    logsItemsLayout_->setSpacing(6);
    logsContainer_->setVisible(true);
    layout->addWidget(logsContainer_);
    layout->addStretch(1);

    formScroll->setWidget(formContent);
    formPageLayout->addWidget(formScroll, 1);

    statusLabel_ = new QLabel(formPage_);
    statusLabel_->setObjectName(QStringLiteral("supportReportStatus"));
    statusLabel_->setWordWrap(true);
    formPageLayout->addWidget(statusLabel_);

    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->setSpacing(8);
    sendButton_ = new QPushButton(tr("Send report"), formPage_);
    sendButton_->setObjectName(QStringLiteral("supportReportSend"));
    closeButton_ = new QPushButton(tr("Cancel"), formPage_);
    closeButton_->setObjectName(QStringLiteral("supportReportCancel"));
    sendButton_->setMinimumHeight(36);
    closeButton_->setMinimumHeight(36);
    buttons->addWidget(sendButton_, 1);
    buttons->addWidget(closeButton_, 1);
    formPageLayout->addLayout(buttons);

    stateStack_ = new QStackedLayout(this);
    stateStack_->addWidget(formPage_);

    sendingPage_ = new QWidget(this);
    auto* sendingLayout = new QVBoxLayout(sendingPage_);
    auto* sendingLabel = new QLabel(tr("Sending your report…"), sendingPage_);
    sendingLabel->setObjectName(QStringLiteral("supportReportSending"));
    sendingLabel->setAlignment(Qt::AlignCenter);
    sendingLabel->setWordWrap(true);
    sendingLayout->addWidget(sendingLabel);
    stateStack_->addWidget(sendingPage_);

    confirmationPage_ = new QWidget(this);
    auto* confirmationLayout = new QVBoxLayout(confirmationPage_);
    confirmationLayout->setSpacing(20);
    confirmationLayout->addStretch(1);
    confirmationLabel_ = new QLabel(confirmationPage_);
    confirmationLabel_->setObjectName(QStringLiteral("supportReportConfirmation"));
    confirmationLabel_->setAlignment(Qt::AlignCenter);
    confirmationLabel_->setWordWrap(true);
    confirmationLayout->addWidget(confirmationLabel_);

    auto* referenceCard = new QFrame(confirmationPage_);
    referenceCard->setObjectName(QStringLiteral("supportReportReferenceCard"));
    referenceCard->setStyleSheet(QStringLiteral(
        "QFrame#supportReportReferenceCard { border: 1px solid rgba(128, 128, 128, 90); border-radius: 8px; }"));
    auto* cardLayout = new QHBoxLayout(referenceCard);
    cardLayout->setContentsMargins(16, 12, 16, 12);
    cardLayout->setSpacing(14);
    referenceLabel_ = new QLabel(referenceCard);
    referenceLabel_->setObjectName(QStringLiteral("supportReportReference"));
    referenceLabel_->setAlignment(Qt::AlignCenter);
    referenceLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    referenceLabel_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    copyReferenceButton_ = new QPushButton(tr("Copy reference"), referenceCard);
    copyReferenceButton_->setObjectName(QStringLiteral("supportReportCopyReference"));
    copyReferenceButton_->setMinimumWidth(120);
    connect(copyReferenceButton_, &QPushButton::clicked, this, &SupportReportDialog::copyReference);
    cardLayout->addWidget(referenceLabel_);
    cardLayout->addWidget(copyReferenceButton_);
    auto* cardRow = new QHBoxLayout;
    cardRow->addStretch(1);
    cardRow->addWidget(referenceCard);
    cardRow->addStretch(1);
    confirmationLayout->addLayout(cardRow);

    auto* doneButton = new QPushButton(tr("Done"), confirmationPage_);
    doneButton->setObjectName(QStringLiteral("supportReportDone"));
    doneButton->setMinimumWidth(120);
    doneButton->setDefault(true);
    connect(doneButton, &QPushButton::clicked, this, &QDialog::accept);
    auto* doneRow = new QHBoxLayout;
    doneRow->addStretch(1);
    doneRow->addWidget(doneButton);
    doneRow->addStretch(1);
    confirmationLayout->addLayout(doneRow);
    confirmationLayout->addStretch(1);
    stateStack_->addWidget(confirmationPage_);
    stateStack_->setCurrentWidget(formPage_);

    connect(includeLogsCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        logsContainer_->setVisible(checked);
        logsStatus_->setVisible(checked);
        if (checked && !diagnosticsLoaded_) loadDiagnostics();
        updateSendState();
    });
    connect(descriptionEdit_, &QPlainTextEdit::textChanged, this, &SupportReportDialog::updateSendState);
    connect(sendButton_, &QPushButton::clicked, this, &SupportReportDialog::sendReport);
    connect(closeButton_, &QPushButton::clicked, this, &QDialog::accept);
    loadDiagnostics();
    updateSendState();

    QString warmEndpoint = qEnvironmentVariable("AGENTREDACTOR_SUPPORT_URL",
        QStringLiteral("https://api.agentredactor.negativestarinnovators.com/support/report"));
    if (warmEndpoint.endsWith(QStringLiteral("/support/report"))) {
        warmEndpoint.chop(QStringLiteral("/support/report").size());
        warmEndpoint += QStringLiteral("/health");
    }
    auto* warmReply = network_->get(QNetworkRequest{QUrl(warmEndpoint)});
    QTimer::singleShot(15000, warmReply, &QNetworkReply::abort);
    connect(warmReply, &QNetworkReply::finished, warmReply, [warmReply]() {
        warmReply->readAll();
        warmReply->deleteLater();
    });
}

void SupportReportDialog::loadDiagnostics() {
    diagnosticsLoaded_ = true;
    diagnostics_ = QJsonArray();
    while (QLayoutItem* item = logsItemsLayout_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    if (appState_) {
        json entries;
        if (appState_->client().GetSupportDiagnostics(entries) && entries.is_array()) {
            for (const auto& entry : entries) {
                if (!entry.is_object() || entry.value("sensitivity", std::string()) != "shareable") continue;
                if (!entry.contains("id") || !entry.contains("timestamp") || !entry.contains("session") ||
                    !entry.contains("summary") || !entry.contains("details")) continue;
                diagnostics_.append(QJsonDocument::fromJson(QByteArray::fromStdString(entry.dump())).object());
            }
        }
    }
    for (const auto& value : diagnostics_) {
        const auto entry = value.toObject();
        QString text = QStringLiteral("[%1] [%2] %3")
            .arg(entry.value(QStringLiteral("timestamp")).toString(),
                 entry.value(QStringLiteral("session")).toString(),
                 entry.value(QStringLiteral("summary")).toString());
        const QString details = entry.value(QStringLiteral("details")).toString();
        if (!details.isEmpty()) text += QStringLiteral("\n") + details;
        auto* label = new QLabel(text, logsContainer_);
        label->setObjectName(QStringLiteral("supportReportLogEntry"));
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        logsItemsLayout_->addWidget(label);
    }
    logsStatus_->setText(diagnostics_.isEmpty()
        ? tr("No standard logs recorded. Turn on Enable logging and reproduce the issue to include traffic logs, or send your description without logs.")
        : tr("%1 log entries shown below.").arg(diagnostics_.size()));
}

void SupportReportDialog::updateSendState() {
    sendButton_->setEnabled(!sending_ && !descriptionEdit_->toPlainText().trimmed().isEmpty());
}

QJsonObject SupportReportDialog::buildReport() const {
    QJsonArray logs;
    if (includeLogsCheck_->isChecked()) {
        for (const auto& entry : diagnostics_) logs.append(entry);
    }
    QJsonObject report{
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("description"), descriptionEdit_->toPlainText()},
        {QStringLiteral("build"), build_},
        {QStringLiteral("logs"), logs},
    };
    const QString email = emailEdit_->text().trimmed();
    if (!email.isEmpty()) report.insert(QStringLiteral("email"), email);
    return report;
}

void SupportReportDialog::setSending(bool sending) {
    sending_ = sending;
    setWindowTitle(sending ? QString() : tr("Report a problem"));
    stateStack_->setCurrentWidget(sending ? sendingPage_ : formPage_);
    emailEdit_->setEnabled(!sending);
    descriptionEdit_->setEnabled(!sending);
    includeLogsCheck_->setEnabled(!sending);
    logsContainer_->setEnabled(!sending);
    closeButton_->setEnabled(!sending);
    updateSendState();
}

void SupportReportDialog::sendReport() {
    const QString email = emailEdit_->text().trimmed();
    static const QRegularExpression emailPattern(QStringLiteral("^[^\\s@]+@[^\\s@]+\\.[^\\s@]+$"));
    if (!email.isEmpty() && !emailPattern.match(email).hasMatch()) {
        statusLabel_->setText(tr("Enter a valid email address or leave it empty."));
        return;
    }
    const auto report = buildReport();
    if (descriptionEdit_->toPlainText().trimmed().isEmpty()) {
        statusLabel_->setText(tr("Enter a description before sending your report."));
        return;
    }
    setSending(true);
    statusLabel_->setText(tr("Sending your report…"));
    const QString endpoint = qEnvironmentVariable("AGENTREDACTOR_SUPPORT_URL",
        QStringLiteral("https://api.agentredactor.negativestarinnovators.com/support/report"));
    QNetworkRequest request{QUrl(endpoint)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
    auto* reply = network_->post(request, QJsonDocument(report).toJson(QJsonDocument::Compact));
    QTimer::singleShot(30000, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::finished, this, [this, reply] { finishReply(reply); });
}

void SupportReportDialog::finishReply(QNetworkReply* reply) {
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto document = QJsonDocument::fromJson(reply->readAll());
    reply->deleteLater();
    const auto object = document.object();
    if (status == 201 && object.value(QStringLiteral("reference")).isString()) {
        sending_ = false;
        reference_ = object.value(QStringLiteral("reference")).toString();
        referenceLabel_->setText(tr("Reference: %1").arg(reference_));
        confirmationLabel_->setText(emailEdit_->text().trimmed().isEmpty()
            ? tr("Report submitted successfully. For follow-up, email support@negativestarinnovators.com and include your reference number.")
            : tr("Report submitted successfully. We may reply to you at %1.").arg(emailEdit_->text().trimmed()));
        stateStack_->setCurrentWidget(confirmationPage_);
        return;
    }
    setSending(false);
    QString error = object.value(QStringLiteral("error")).toString();
    if (error.isEmpty()) error = reply->errorString();
    if (error.isEmpty()) error = tr("The support service returned an unexpected response.");
    statusLabel_->setText(tr("Report not sent: %1").arg(error));
}

void SupportReportDialog::copyReference() {
    if (!reference_.isEmpty()) QGuiApplication::clipboard()->setText(reference_);
}
