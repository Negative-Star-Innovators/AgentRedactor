#include "support_report_dialog.h"

#include "app_state.h"
#include "constants.h"

#include <QCheckBox>
#include <QClipboard>
#include <QDesktopServices>
#include <QFormLayout>
#include <QGuiApplication>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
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

    auto* layout = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Send a report to Negative Star Innovators. Nothing is sent until you review the information below and select Send report."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* links = new QHBoxLayout;
    auto* privacy = new QPushButton(tr("Privacy policy"), this);
    privacy->setFlat(true);
    connect(privacy, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://agentredactor.negativestarinnovators.com/privacy")));
    });
    auto* support = new QPushButton(QStringLiteral("support@negativestarinnovators.com"), this);
    support->setFlat(true);
    connect(support, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("mailto:support@negativestarinnovators.com")));
    });
    links->addWidget(privacy);
    links->addWidget(support);
    links->addStretch();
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
    auto* buildGroup = new QGroupBox(tr("Information that will be sent"), this);
    auto* buildLayout = new QVBoxLayout(buildGroup);
    auto* buildText = new QPlainTextEdit(buildGroup);
    buildText->setReadOnly(true);
    buildText->setMaximumHeight(125);
    buildText->setPlainText(QStringLiteral("App version: %1\nEngine version: %2\nOS: Linux %3\nArchitecture: %4\nChannel: %5\nPackage: %6")
        .arg(appVersion, engineVersion, QSysInfo::productVersion(), architecture, channel, package));
    buildLayout->addWidget(buildText);
    layout->addWidget(buildGroup);

    auto* form = new QFormLayout;
    emailEdit_ = new QLineEdit(this);
    emailEdit_->setObjectName(QStringLiteral("supportReportEmail"));
    emailEdit_->setMaxLength(254);
    emailEdit_->setPlaceholderText(QStringLiteral("you@example.com"));
    form->addRow(tr("Email address (optional, only for replies about this report)"), emailEdit_);
    descriptionEdit_ = new QPlainTextEdit(this);
    descriptionEdit_->setObjectName(QStringLiteral("supportReportDescription"));
    descriptionEdit_->setPlaceholderText(tr("Describe the problem, what you expected, and steps to reproduce it."));
    descriptionEdit_->setMaximumHeight(110);
    form->addRow(tr("What went wrong? Required if you do not include diagnostics."), descriptionEdit_);
    layout->addLayout(form);

    includeLogsCheck_ = new QCheckBox(tr("Include up to 100 shareable diagnostic entries"), this);
    includeLogsCheck_->setObjectName(QStringLiteral("supportReportIncludeLogs"));
    layout->addWidget(includeLogsCheck_);
    auto* hint = new QLabel(tr("Only explicitly shareable operational diagnostics from the current and previous sessions are eligible. Sensitive traffic logs are never included. Review every entry and uncheck anything you do not want to send."), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    logsStatus_ = new QLabel(this);
    logsStatus_->setWordWrap(true);
    logsStatus_->setVisible(false);
    layout->addWidget(logsStatus_);
    logsList_ = new QListWidget(this);
    logsList_->setObjectName(QStringLiteral("supportReportLogs"));
    logsList_->setVisible(false);
    logsList_->setMaximumHeight(220);
    layout->addWidget(logsList_);

    progress_ = new QProgressBar(this);
    progress_->setRange(0, 0);
    progress_->setVisible(false);
    layout->addWidget(progress_);
    statusLabel_ = new QLabel(this);
    statusLabel_->setObjectName(QStringLiteral("supportReportStatus"));
    statusLabel_->setWordWrap(true);
    layout->addWidget(statusLabel_);
    referenceLabel_ = new QLabel(this);
    referenceLabel_->setObjectName(QStringLiteral("supportReportReference"));
    referenceLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    referenceLabel_->setVisible(false);
    layout->addWidget(referenceLabel_);

    copyReferenceButton_ = new QPushButton(tr("Copy reference"), this);
    copyReferenceButton_->setObjectName(QStringLiteral("supportReportCopyReference"));
    copyReferenceButton_->setVisible(false);
    connect(copyReferenceButton_, &QPushButton::clicked, this, &SupportReportDialog::copyReference);
    layout->addWidget(copyReferenceButton_);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    sendButton_ = new QPushButton(tr("Send report"), this);
    sendButton_->setObjectName(QStringLiteral("supportReportSend"));
    closeButton_ = new QPushButton(tr("Cancel"), this);
    closeButton_->setObjectName(QStringLiteral("supportReportCancel"));
    buttons->addWidget(sendButton_);
    buttons->addWidget(closeButton_);
    layout->addLayout(buttons);

    connect(includeLogsCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        logsList_->setVisible(checked);
        logsStatus_->setVisible(checked);
        if (checked && !diagnosticsLoaded_) loadDiagnostics();
        updateSendState();
    });
    connect(logsList_, &QListWidget::itemChanged, this, &SupportReportDialog::updateSendState);
    connect(descriptionEdit_, &QPlainTextEdit::textChanged, this, &SupportReportDialog::updateSendState);
    connect(sendButton_, &QPushButton::clicked, this, &SupportReportDialog::sendReport);
    connect(closeButton_, &QPushButton::clicked, this, &QDialog::accept);
    updateSendState();
}

void SupportReportDialog::loadDiagnostics() {
    diagnosticsLoaded_ = true;
    diagnostics_ = QJsonArray();
    logsList_->clear();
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
        auto* item = new QListWidgetItem(text, logsList_);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
    }
    logsStatus_->setText(diagnostics_.isEmpty()
        ? tr("No shareable diagnostics are available. You can still send a description and build information.")
        : tr("Review %1 entries. Uncheck an entry to exclude it.").arg(diagnostics_.size()));
}

void SupportReportDialog::updateSendState() {
    bool hasLogs = false;
    if (includeLogsCheck_->isChecked()) {
        for (int index = 0; index < logsList_->count(); ++index) {
            if (logsList_->item(index)->checkState() == Qt::Checked) {
                hasLogs = true;
                break;
            }
        }
    }
    sendButton_->setEnabled(!sending_ && (!descriptionEdit_->toPlainText().trimmed().isEmpty() || hasLogs));
}

QJsonObject SupportReportDialog::buildReport() const {
    QJsonArray logs;
    if (includeLogsCheck_->isChecked()) {
        for (int index = 0; index < logsList_->count() && index < diagnostics_.size(); ++index) {
            if (logsList_->item(index)->checkState() == Qt::Checked) logs.append(diagnostics_[index]);
        }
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
    progress_->setVisible(sending);
    emailEdit_->setEnabled(!sending);
    descriptionEdit_->setEnabled(!sending);
    includeLogsCheck_->setEnabled(!sending);
    logsList_->setEnabled(!sending);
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
    if (descriptionEdit_->toPlainText().trimmed().isEmpty() && report.value(QStringLiteral("logs")).toArray().isEmpty()) {
        statusLabel_->setText(tr("Enter a description or include at least one diagnostic entry."));
        return;
    }
    setSending(true);
    statusLabel_->setText(tr("Sending your report…"));
    const QString endpoint = qEnvironmentVariable("AGENTREDACTOR_SUPPORT_URL",
        QStringLiteral("https://api.agentredactor.negativestarinnovators.com/support/report"));
    QNetworkRequest request{QUrl(endpoint)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
    auto* reply = network_->post(request, QJsonDocument(report).toJson(QJsonDocument::Compact));
    QTimer::singleShot(15000, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::finished, this, [this, reply] { finishReply(reply); });
}

void SupportReportDialog::finishReply(QNetworkReply* reply) {
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto document = QJsonDocument::fromJson(reply->readAll());
    reply->deleteLater();
    setSending(false);
    const auto object = document.object();
    if (status == 201 && object.value(QStringLiteral("reference")).isString()) {
        reference_ = object.value(QStringLiteral("reference")).toString();
        referenceLabel_->setText(tr("Reference: %1").arg(reference_));
        referenceLabel_->setVisible(true);
        copyReferenceButton_->setVisible(true);
        statusLabel_->setText(emailEdit_->text().trimmed().isEmpty()
            ? tr("Report submitted successfully. Reference: %1. For follow-up, email support@negativestarinnovators.com and include this reference.").arg(reference_)
            : tr("Report submitted successfully. Reference: %1. We may reply to you at %2.").arg(reference_, emailEdit_->text().trimmed()));
        sendButton_->setEnabled(false);
        closeButton_->setText(tr("Done"));
        closeButton_->setEnabled(true);
        return;
    }
    QString error = object.value(QStringLiteral("error")).toString();
    if (error.isEmpty()) error = reply->errorString();
    if (error.isEmpty()) error = tr("The support service returned an unexpected response.");
    statusLabel_->setText(tr("Report not sent: %1").arg(error));
}

void SupportReportDialog::copyReference() {
    if (!reference_.isEmpty()) QGuiApplication::clipboard()->setText(reference_);
}
