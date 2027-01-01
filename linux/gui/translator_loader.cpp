#include "translator_loader.h"

#include <QApplication>
#include <QCoreApplication>
#include <QLibraryInfo>
#include <QLocale>

#include "constants.h" // SUPPORTED_LANGUAGES, IsLanguageRtl

TranslatorLoader::TranslatorLoader(QApplication& app, QObject* parent)
    : QObject(parent), app_(app) {}

void TranslatorLoader::applyLanguage(const QString& tag) {
    app_.removeTranslator(&translator_);
    app_.removeTranslator(&qtBaseTranslator_);
    app_.removeTranslator(&qtTranslator_);

    QString effective = tag;
    if (effective.isEmpty()) effective = QLocale::system().name(); // e.g. de_DE

    // Only exact supported tags load a translation; a system locale like
    // de_DE falls back to its base language (de) when supported.
    const auto isSupported = [](const QString& t) {
        const std::wstring wt = t.toStdWString();
        for (const auto& lang : AgentRedactor::SUPPORTED_LANGUAGES) {
            if (lang.tag == wt) return true;
        }
        return false;
    };
    if (!isSupported(effective)) {
        const QString base = effective.section(QLatin1Char('_'), 0, 0);
        effective = isSupported(base) ? base : QStringLiteral("en");
    }

    currentTag_ = effective;

    if (effective != QLatin1String("en")) {
        // Translation catalogs are embedded under :/i18n, named with Qt
        // locale suffixes (zh_CN, sr_Latn) rather than BCP-47 dashes.
        QString fileTag = effective;
        fileTag.replace(QLatin1Char('-'), QLatin1Char('_'));
        if (translator_.load(QStringLiteral(":/i18n/agentredactor_") + fileTag)) {
            app_.installTranslator(&translator_);
        }

        // Standard Qt dialog buttons (QDialogButtonBox Yes/No/OK/Cancel,
        // QInputDialog buttons) live in Qt's own catalogs rather than the
        // app's .ts files. Load Qt's official translations where present.
        const QString baseTag = fileTag.section(QLatin1Char('_'), 0, 0);
        QStringList tagsToTry = {fileTag};
        if (baseTag != fileTag) tagsToTry.append(baseTag);
        const QString qtTransDir = QLibraryInfo::path(QLibraryInfo::TranslationsPath);
        const QString appDir = QCoreApplication::applicationDirPath();
        const QStringList dirs = {
            qtTransDir,
            appDir + QStringLiteral("/translations"),
            appDir + QStringLiteral("/qt/translations"),
            QStringLiteral("/usr/share/qt6/translations"),
            QStringLiteral("/usr/share/qt5/translations"),
        };
        auto loadFirst = [&](QTranslator& t, const QString& prefix) {
            for (const QString& d : dirs) {
                for (const QString& lt : tagsToTry) {
                    if (t.load(prefix + lt, d)) return true;
                }
            }
            return false;
        };
        if (loadFirst(qtBaseTranslator_, QStringLiteral("qtbase_"))) {
            app_.installTranslator(&qtBaseTranslator_);
        }
        if (loadFirst(qtTranslator_, QStringLiteral("qt_"))) {
            app_.installTranslator(&qtTranslator_);
        }
    }

    const bool rtl = AgentRedactor::IsLanguageRtl(effective.toStdWString());
    app_.setLayoutDirection(rtl ? Qt::RightToLeft : Qt::LeftToRight);
}

QString TranslatorLoader::currentTag() const {
    return currentTag_;
}
