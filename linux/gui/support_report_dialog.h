#pragma once

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>

class AppState;
class QCheckBox;
class QLabel;
class QLineEdit;
class QNetworkAccessManager;
class QNetworkReply;
class QPlainTextEdit;
class QPushButton;
class QStackedLayout;
class QVBoxLayout;

class SupportReportDialog : public QDialog {
    Q_OBJECT
public:
    explicit SupportReportDialog(AppState* appState, QWidget* parent = nullptr);

private slots:
    void loadDiagnostics();
    void updateSendState();
    void sendReport();
    void copyReference();

private:
    QJsonObject buildReport() const;
    void setSending(bool sending);
    void finishReply(QNetworkReply* reply);

    AppState* appState_ = nullptr;
    QNetworkAccessManager* network_ = nullptr;
    QJsonObject build_;
    QJsonArray diagnostics_;
    QLineEdit* emailEdit_ = nullptr;
    QPlainTextEdit* descriptionEdit_ = nullptr;
    QCheckBox* includeLogsCheck_ = nullptr;
    QWidget* logsContainer_ = nullptr;
    QVBoxLayout* logsItemsLayout_ = nullptr;
    QLabel* logsStatus_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QLabel* referenceLabel_ = nullptr;
    QLabel* confirmationLabel_ = nullptr;
    QStackedLayout* stateStack_ = nullptr;
    QWidget* formPage_ = nullptr;
    QWidget* sendingPage_ = nullptr;
    QWidget* confirmationPage_ = nullptr;
    QPushButton* sendButton_ = nullptr;
    QPushButton* closeButton_ = nullptr;
    QPushButton* copyReferenceButton_ = nullptr;
    QString reference_;
    bool diagnosticsLoaded_ = false;
    bool sending_ = false;
};
