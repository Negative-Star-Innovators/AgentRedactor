#include <utility>
#include "theme.h"

#include <QApplication>
#include <QDateTime>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QEvent>
#include <QGuiApplication>
#include <QPalette>
#include <QStyleHints>
#include <QTimer>
#include <QVariant>
#include <QWidget>

namespace {

// GNOME/KDE write the user's dark preference to xdg-desktop-portal's
// org.freedesktop.appearance interface. Qt's colorScheme() on the XCB/GTK3 path
// instead derives from GTK settings.ini (gtk-application-prefer-dark-theme),
// which stays false on a GNOME 'prefer-dark' desktop and yields a light window.
// Portal value: 0 = no preference, 1 = prefer dark, 2 = prefer light.
int portalColorScheme() {
#if defined(Q_OS_LINUX)
    static qint64 lastMs = 0;
    static int cached = -1;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (lastMs != 0 && now - lastMs < 2000) return cached;
    lastMs = now;

    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.Settings"),
        QStringLiteral("ReadOne"));
    msg.setArguments({QStringLiteral("org.freedesktop.appearance"),
                      QStringLiteral("color-scheme")});
    QDBusMessage reply = QDBusConnection::sessionBus().call(msg, QDBus::Block, 200);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
        cached = -1;
        return cached;
    }
    QVariant v = reply.arguments().at(0);
    if (v.canConvert<QDBusVariant>()) v = v.value<QDBusVariant>().variant();
    if (!v.isValid() || v.userType() == QMetaType::Bool) {
        cached = -1;
        return cached;
    }
    const uint scheme = v.toUInt();
    cached = (scheme <= 2) ? static_cast<int>(scheme) : -1;
    return cached;
#else
    return -1;
#endif
}

bool isDark() {
    const int portal = portalColorScheme();
    if (portal == 1) return true;
    if (portal == 2) return false;
    // Qt 6.8+ platform color scheme where the portal did not answer, then
    // palette fallback while the scheme is unknown.
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    const auto scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme != Qt::ColorScheme::Unknown) return scheme == Qt::ColorScheme::Dark;
#endif
    return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
}

QString stylesheet(bool dark) {
    const QString page = dark ? QStringLiteral("#1A1A1A") : QStringLiteral("#F5F5F5");
    const QString card = dark ? QStringLiteral("#1E1E1E") : QStringLiteral("#FFFFFF");
    const QString border = dark ? QStringLiteral("#444444") : QStringLiteral("#E0E0E0");
    const QString sidebar = dark ? QStringLiteral("#2B2B2B") : QStringLiteral("#F3F3F3");
    const QString hint = dark ? QStringLiteral("#B0B0B0") : QStringLiteral("#606060");
    const QString accent = dark ? QStringLiteral("#0067C0") : QStringLiteral("#005FB8");
    const QString accentHover = dark ? QStringLiteral("#1A76C2") : QStringLiteral("#0067C0");
    const QString statusOk = dark ? QStringLiteral("#64FF64") : QStringLiteral("#009600");
    const QString statusErr = QStringLiteral("#DC3545");

    // Windows-matched surface/button/textbox colors (HomePage.cpp, RulesPage.cpp).
    const QString btnBg = dark ? QStringLiteral("#303030") : QStringLiteral("#FFFFFF");
    const QString btnBgHover = dark ? QStringLiteral("#3A3A3A") : QStringLiteral("#F2F2F2");
    const QString btnBorder = dark ? QStringLiteral("#555555") : QStringLiteral("#C8C8C8");
    const QString tabBg = dark ? QStringLiteral("#2A2A2A") : QStringLiteral("#FFFFFF");
    const QString tabBorder = dark ? QStringLiteral("#464646") : QStringLiteral("#DCDCDC");
    const QString selBg = dark ? QStringLiteral("#3C5F96") : QStringLiteral("#D2E4FF");
    const QString selFg = dark ? QStringLiteral("#FFFFFF") : QStringLiteral("#1A1A1A");
    const QString selBorder = dark ? QStringLiteral("#3C78D7") : QStringLiteral("#0067C0");
    const QString textBg = dark ? QStringLiteral("#181818") : QStringLiteral("#FFFFFF");
    const QString textFg = dark ? QStringLiteral("#F5F5F5") : QStringLiteral("#1A1A1A");
    const QString textBorder = dark ? QStringLiteral("#5F5F5F") : QStringLiteral("#BEBEBE");
    const QString focusBorder = dark ? QStringLiteral("#5096DC") : QStringLiteral("#0078D7");
    const QString pkgRowBg = dark ? QStringLiteral("#2D2D2D") : QStringLiteral("#F8F8F8");
    const QString pkgRowSelBg = dark ? QStringLiteral("#375587") : QStringLiteral("#DCE8FF");
    const QString pkgRowBorder = dark ? QStringLiteral("#505050") : QStringLiteral("#D2D2D2");
    const QString addToggleBg = dark ? QStringLiteral("#282828") : QStringLiteral("#FAFAFA");
    const QString addToggleBorder = dark ? QStringLiteral("#464646") : QStringLiteral("#D7D7D7");
    const QString subBg = dark ? QStringLiteral("#282828") : QStringLiteral("#FAFAFA");
    const QString subBorder = dark ? QStringLiteral("#464646") : QStringLiteral("#D7D7D7");

    QString qss = QStringLiteral(R"QSS(
QMainWindow, QDialog {
    background: @PAGE@;
}
QWidget#topTabBar {
    background: @PAGE@;
    border-bottom: 1px solid @BORDER@;
}
QWidget#sidebar {
    background: @SIDEBAR@;
}
QScrollArea {
    border: none;
    background: transparent;
}
QScrollArea#packageListScroll, QScrollArea#rulesColumnScroll, QScrollArea#testSummaryScroll {
    border: none;
    background: transparent;
}
QSplitter::handle {
    background: transparent;
}
QGroupBox {
    background-color: @CARD@;
    border: 1px solid @BORDER@;
    border-radius: 8px;
    padding: 16px;
    padding-top: 32px;
}
QGroupBox::title {
    subcontrol-origin: padding;
    subcontrol-position: top left;
    top: 8px;
    left: 12px;
    padding: 0 4px;
}
QGroupBox[card="true"] {
    background-color: @CARD@;
    border: 1px solid @BORDER@;
    border-radius: 8px;
    padding: 12px;
}
QGroupBox[card="true"]::title {
    height: 0px;
    padding: 0px;
    margin: 0px;
}
QGroupBox#testRulesCard {
    padding: 16px;
}
QGroupBox[plainContainer="true"] {
    background: transparent;
    border: none;
    padding: 0px;
    margin: 0px;
}
QGroupBox[plainContainer="true"]::title {
    height: 0px;
    padding: 0px;
}
QLabel {
    background: transparent;
}
QLabel#profilesHeader {
    font-size: 15px;
    font-weight: 600;
}
QLabel[hint="true"] {
    color: @HINT@;
    font-size: 12px;
}
QLabel[cardTitle="true"] {
    font-size: 16px;
    font-weight: 600;
}
QLabel[sectionTitle="true"] {
    font-size: 14px;
    font-weight: 600;
}
QLabel[pkgSub="true"] {
    color: @HINT@;
    font-size: 10px;
}
QLabel[ruleType="true"] {
    color: @HINT@;
    font-size: 12px;
}
QLabel[statusOk="true"] {
    color: @STATUSOK@;
}
QLabel[statusErr="true"] {
    color: @STATUSERR@;
}
QLineEdit, QPlainTextEdit, QTextEdit, QComboBox {
    background-color: @TEXTBG@;
    color: @TEXTFG@;
    border: 1px solid @TEXTBORDER@;
    border-radius: 4px;
    padding: 4px 8px;
    selection-background-color: @ACCENT@;
    selection-color: white;
}
QLineEdit:focus, QPlainTextEdit:focus, QTextEdit:focus, QComboBox:focus {
    border: 1px solid @FOCUS@;
}
QLineEdit[borderless="true"] {
    background: transparent;
    border: none;
    padding-left: 0px;
}
QListWidget {
    border: none;
    background-color: transparent;
    color: @TEXTFG@;
    outline: none;
}
QListWidget::item {
    padding: 8px 10px;
    border-radius: 4px;
}
QListWidget::item:selected {
    background-color: @ACCENT@;
    color: white;
}
QListWidget::item:hover:!selected {
    background-color: rgba(128, 128, 128, 40);
}
QPushButton {
    background-color: @BTNBG@;
    color: @TEXTFG@;
    border: 1px solid @BTNBORDER@;
    border-radius: 4px;
    padding: 5px 12px;
}
QPushButton:hover {
    background-color: @BTNHOVER@;
}
QPushButton:disabled {
    color: @HINT@;
    background-color: @BTNBG@;
}
QPushButton[accent="true"] {
    background-color: @ACCENT@;
    color: white;
    border: 1px solid @ACCENT@;
    border-radius: 4px;
    padding: 5px 18px;
}
QPushButton[accent="true"]:hover {
    background-color: @ACCENTHOVER@;
}
QPushButton[danger="true"] {
    color: @STATUSERR@;
    background: transparent;
    border: none;
}
QPushButton[topTab="true"] {
    background-color: @TABBG@;
    color: @TEXTFG@;
    border: 1px solid @TABBORDER@;
    border-radius: 4px;
    padding: 6px 14px;
}
QPushButton[topTab="true"][sel="true"] {
    background-color: @SELBG@;
    color: @SELFILL@;
    border: 1px solid @SELBORDER@;
}
QPushButton[compact="true"] {
    padding: 3px 8px;
    font-size: 12px;
}
QPushButton[addToggle="true"] {
    background-color: @SUBBG@;
    color: @TEXTFG@;
    border: 1px solid @SUBBORDER@;
    border-radius: 4px;
    padding: 6px 10px;
    text-align: left;
}
QPushButton[groupHeader="true"] {
    background: transparent;
    border: none;
    border-radius: 4px;
    padding: 4px 2px;
    text-align: left;
}
QFrame[pkgRowCard="true"] {
    background-color: @PKGROWBG@;
    border: 1px solid @PKGROWBORDER@;
    border-radius: 6px;
}
QFrame[pkgRowCard="true"][selected="true"] {
    background-color: @PKGROWSELBG@;
}
QFrame[pkgRowCard="true"] QLabel {
    background: transparent;
    border: none;
}
QFrame[pkgRowCard="true"] QPushButton {
    border: 1px solid @PKGROWBORDER@;
}
QPushButton[pkgArrow="true"] {
    background-color: @BTNBG@;
    color: @TEXTFG@;
    border: 1px solid @BTNBORDER@;
    border-radius: 3px;
    padding: 0px;
    font-size: 9px;
}
QLabel[colHeader="true"] {
    color: @HINT@;
    font-weight: 600;
    font-size: 12px;
}
QMenu {
    background-color: @CARD@;
    color: @TEXTFG@;
    border: 1px solid @BORDER@;
}
QMenu::item:selected {
    background-color: @ACCENT@;
    color: white;
}
)QSS");

    const std::pair<const char*, QString> tokens[] = {
        {"@PAGE@", page}, {"@CARD@", card}, {"@BORDER@", border}, {"@SIDEBAR@", sidebar},
        {"@HINT@", hint}, {"@STATUSOK@", statusOk}, {"@STATUSERR@", statusErr},
        {"@ACCENT@", accent}, {"@ACCENTHOVER@", accentHover},
        {"@BTNBG@", btnBg}, {"@BTNHOVER@", btnBgHover}, {"@BTNBORDER@", btnBorder},
        {"@TABBG@", tabBg}, {"@TABBORDER@", tabBorder}, {"@SELBG@", selBg},
        {"@SELFILL@", selFg}, {"@SELBORDER@", selBorder},
        {"@TEXTBG@", textBg}, {"@TEXTFG@", textFg}, {"@TEXTBORDER@", textBorder}, {"@FOCUS@", focusBorder},
        {"@PKGROWBG@", pkgRowBg}, {"@PKGROWSELBG@", pkgRowSelBg}, {"@PKGROWBORDER@", pkgRowBorder},
        {"@SUBBG@", subBg}, {"@SUBBORDER@", addToggleBorder},
    };
    for (const auto& kv : tokens) qss.replace(QString::fromLatin1(kv.first), kv.second);

    qss += QStringLiteral(R"QSS(
QCheckBox {
    spacing: 6px;
    background: transparent;
}
QCheckBox::indicator {
    width: 14px;
    height: 14px;
    border: 1px solid @CHECKBORDER@;
    border-radius: 3px;
    background-color: @TEXTBG@;
}
QCheckBox::indicator:checked {
    background-color: @CHECKACCENT@;
    border: 1px solid @CHECKACCENT@;
    image: url(:/icons/checkmark.png);
}
QCheckBox::indicator:hover {
    border: 1px solid @FOCUS@;
}
QCheckBox::indicator:checked:hover {
    background-color: @CHECKACCENTHOVER@;
    border: 1px solid @CHECKACCENTHOVER@;
}
)QSS")
        .replace(QStringLiteral("@CHECKBORDER@"), dark ? QStringLiteral("#8A8A8A") : QStringLiteral("#4A4A4A"))
        .replace(QStringLiteral("@TEXTBG@"), textBg)
        .replace(QStringLiteral("@CHECKACCENT@"), accent)
        .replace(QStringLiteral("@CHECKACCENTHOVER@"), accentHover)
        .replace(QStringLiteral("@FOCUS@"), focusBorder);

    return qss;
}

// Full application palette matching the stylesheet above. Forcing palette and
// stylesheet together avoids hybrid light/dark windows when the platform theme
// updates asynchronously after login.
QPalette buildPalette(bool dark) {
    QPalette p;
    if (dark) {
        const QColor window("#1A1A1A"), base("#181818"), alt("#202020"),
            text("#E8E8E8"), disabled("#606060"), accent("#0067C0"), button("#303030");
        p.setColor(QPalette::Window, window);
        p.setColor(QPalette::WindowText, text);
        p.setColor(QPalette::Base, base);
        p.setColor(QPalette::AlternateBase, alt);
        p.setColor(QPalette::ToolTipBase, button);
        p.setColor(QPalette::ToolTipText, text);
        p.setColor(QPalette::Text, text);
        p.setColor(QPalette::Button, button);
        p.setColor(QPalette::ButtonText, text);
        p.setColor(QPalette::BrightText, Qt::white);
        p.setColor(QPalette::Link, QColor("#3B9BD8"));
        p.setColor(QPalette::Highlight, accent);
        p.setColor(QPalette::HighlightedText, Qt::white);
        p.setColor(QPalette::PlaceholderText, QColor("#808080"));
        p.setColor(QPalette::Disabled, QPalette::WindowText, disabled);
        p.setColor(QPalette::Disabled, QPalette::Text, disabled);
        p.setColor(QPalette::Disabled, QPalette::ButtonText, disabled);
    } else {
        const QColor window("#F5F5F5"), base("#FFFFFF"), text("#1A1A1A"),
            disabled("#A0A0A0"), accent("#005FB8");
        p.setColor(QPalette::Window, window);
        p.setColor(QPalette::WindowText, text);
        p.setColor(QPalette::Base, base);
        p.setColor(QPalette::AlternateBase, window);
        p.setColor(QPalette::ToolTipBase, base);
        p.setColor(QPalette::ToolTipText, text);
        p.setColor(QPalette::Text, text);
        p.setColor(QPalette::Button, QColor("#FFFFFF"));
        p.setColor(QPalette::ButtonText, text);
        p.setColor(QPalette::BrightText, Qt::red);
        p.setColor(QPalette::Link, accent);
        p.setColor(QPalette::Highlight, accent);
        p.setColor(QPalette::HighlightedText, Qt::white);
        p.setColor(QPalette::PlaceholderText, QColor("#808080"));
        p.setColor(QPalette::Disabled, QPalette::WindowText, disabled);
        p.setColor(QPalette::Disabled, QPalette::Text, disabled);
        p.setColor(QPalette::Disabled, QPalette::ButtonText, disabled);
    }
    return p;
}

// The darkness the current stylesheet/palette were built for, so repeat
// re-checks are no-ops unless the resolved theme actually flipped.
bool g_appliedDark = false;
bool g_appliedOnce = false;

void apply(QApplication& app) {
    const bool dark = isDark();
    if (!g_appliedOnce || dark != g_appliedDark) {
        g_appliedDark = dark;
        g_appliedOnce = true;
        app.setPalette(buildPalette(dark));
        app.setStyleSheet(stylesheet(dark));
        return;
    }
    const QPalette expected = buildPalette(dark);
    if (app.palette() != expected) app.setPalette(expected);
}

class PaletteChangeFilter : public QObject {
public:
    explicit PaletteChangeFilter(QApplication& app) : QObject(&app), app_(app) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::ApplicationPaletteChange) apply(app_);
        if (event->type() == QEvent::Show && watched->isWidgetType() &&
            static_cast<QWidget*>(watched)->isWindow()) {
            apply(app_);
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QApplication& app_;
};

} // namespace

void Theme::ApplyMode(QApplication& app, bool dark) {
    app.setPalette(buildPalette(dark));
    app.setStyleSheet(stylesheet(dark));
}

void Theme::Apply(QApplication& app) {
    apply(app);
    for (const int delayMs : {0, 500, 2000, 5000})
        QTimer::singleShot(delayMs, &app, [&app] { apply(app); });
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QObject::connect(app.styleHints(), &QStyleHints::colorSchemeChanged,
        &app, [&app] { apply(app); });
#endif
    app.installEventFilter(new PaletteChangeFilter(app));
}
