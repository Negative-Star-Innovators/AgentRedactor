#pragma once

// QRadioButton with a custom-painted ring and dot so dark-mode radios stay
// clearly legible regardless of the platform style or QSS indicator quirks.
// Base class stays QRadioButton, so check state, toggled signals and AT-SPI
// radio-button role/Press behavior are unchanged.

#include <QFontMetrics>
#include <QPainter>
#include <QPaintEvent>
#include <QPalette>
#include <QRadioButton>

class AgentRadioButton : public QRadioButton {
public:
    explicit AgentRadioButton(const QString& text, QWidget* parent = nullptr)
        : QRadioButton(text, parent) {
        setCursor(Qt::PointingHandCursor);
    }

    QSize sizeHint() const override {
        const QFontMetrics fm(font());
        return QSize(kTextX + fm.horizontalAdvance(text()) + 4,
                     qMax(kOuter + 4, fm.height() + 4));
    }

    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent* event) override {
        Q_UNUSED(event);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        const bool on = isChecked();
        const bool enabled = isEnabled();

        QColor ringColor = on ? (dark ? QColor("#4CC2FF") : QColor("#0078D4"))
                              : (dark ? QColor("#B8B8B8") : QColor("#555555"));
        if (!enabled) ringColor = dark ? QColor("#666666") : QColor("#B0B0B0");

        const qreal cy = height() / 2.0;
        const qreal cx = 1.5 + kOuter / 2.0;
        p.setPen(QPen(ringColor, 1.6));
        p.setBrush(dark ? QColor("#181818") : QColor("#FFFFFF"));
        p.drawEllipse(QPointF(cx, cy), kOuter / 2.0 - 0.8, kOuter / 2.0 - 0.8);

        if (on) {
            p.setPen(Qt::NoPen);
            p.setBrush(enabled ? (dark ? QColor("#4CC2FF") : QColor("#0078D4"))
                               : QColor("#666666"));
            p.drawEllipse(QPointF(cx, cy), 4.2, 4.2);
        }

        QColor textColor = palette().color(QPalette::WindowText);
        if (!enabled) textColor = dark ? QColor("#808080") : QColor("#999999");
        p.setPen(textColor);
        p.drawText(QRect(kTextX, 0, width() - kTextX, height()),
                   Qt::AlignVCenter | Qt::AlignLeft, text());
    }

private:
    static constexpr int kOuter = 16;
    static constexpr int kTextX = 24;
};
