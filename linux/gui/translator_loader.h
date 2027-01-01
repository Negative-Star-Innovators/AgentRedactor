#pragma once

// Live UI translation for the Linux GUI. Loads the embedded
// `agentredactor_<tag>.qm` catalog plus Qt's own qtbase/qt catalogs (for
// standard QDialogButtonBox buttons like OK/Cancel/Yes/No) when the app's
// appLanguage setting names another supported language, and flips the layout
// direction for RTL languages.

#include <QObject>
#include <QString>
#include <QTranslator>

class QApplication;

class TranslatorLoader : public QObject {
    Q_OBJECT
public:
    explicit TranslatorLoader(QApplication& app, QObject* parent = nullptr);

public slots:
    // tag: BCP-47 code from settings; empty = system locale. Unknown tags or
    // missing .qm files fall back to English source strings (tr() defaults).
    void applyLanguage(const QString& tag);
    QString currentTag() const;

private:
    QApplication& app_;
    QTranslator translator_;       // app catalog (kept alive while installed)
    QTranslator qtBaseTranslator_; // Qt base strings (QDialogButtonBox etc.)
    QTranslator qtTranslator_;     // Qt library strings
    QString currentTag_ = QStringLiteral("en");
};
