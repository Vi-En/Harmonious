#include "TactileToggleWidget.h"
#include "Theme.h"

#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

TactileToggleWidget::TactileToggleWidget(const QString& label, QWidget* parent)
    : QWidget(parent), label_(label) {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setFocusPolicy(Qt::StrongFocus);
    setFixedHeight(24);
    QFontMetrics fm(makeUiFont(12, QFont::Medium));
    setMinimumWidth(36 + (label_.isEmpty() ? 0 : fm.horizontalAdvance(label_) + 10));
}

void TactileToggleWidget::setChecked(bool on, bool emitSignal) {
    if (checked_ == on) return;
    checked_ = on;
    thumb_.setTarget(on ? 1.0 : 0.0);
    animate();
    if (emitSignal) emit toggled(checked_);
}

void TactileToggleWidget::setAccentColor(const QColor& c) {
    accent_ = c;
    useCustomAccent_ = true;
    update();
}

void TactileToggleWidget::animate() {
    if (MotionClock::instantMode()) {
        thumb_.snap(thumb_.target());
        hover_.snap(hover_.target());
        update();
        return;
    }
    if (animSub_ != 0) return;
    animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        const bool a = thumb_.step(dt);
        const bool b = hover_.step(dt);
        update();
        const bool keep = a || b;
        if (!keep) animSub_ = 0;
        return keep;
    });
}

void TactileToggleWidget::enterEvent(QEnterEvent* event) {
    hover_.setTarget(1.0);
    animate();
    QWidget::enterEvent(event);
}

void TactileToggleWidget::leaveEvent(QEvent* event) {
    hover_.setTarget(0.0);
    animate();
    QWidget::leaveEvent(event);
}

void TactileToggleWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto& pal = themePalette();
    const double t = std::clamp(thumb_.value(), 0.0, 1.0);
    const double h = hover_.value();
    const QColor onCol = useCustomAccent_ ? accent_ : pal.accent;
    const QColor offCol = (currentTheme() == ThemeMode::BraunCeramic)
        ? QColor(20, 22, 26, 36)
        : QColor(255, 255, 255, 24);

    const QRectF track(0.5, 3.0, 34.0, 18.0);
    if (hasFocus()) {
        QColor ring = onCol;
        ring.setAlphaF(0.45);
        p.setPen(QPen(ring, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(track.adjusted(-2.0, -2.0, 2.0, 2.0), 11.0, 11.0);
    }
    const QColor trackFill = lerpColor(offCol, onCol, t);
    const QColor borderCol = lerpColor(lerpColor(pal.hairline, pal.hairlineStrong, h), onCol, t);

    p.setPen(QPen(borderCol, 1.0));
    p.setBrush(trackFill);
    p.drawRoundedRect(track, 9.0, 9.0);

    // Subtle mid-travel horizontal stretch proportional to thumb velocity
    const double stretch = std::clamp(std::abs(thumb_.velocity()) * 0.45, 0.0, 2.8);
    const double thumbH = 12.0;
    const double thumbW = thumbH + stretch;
    const double travel = (track.width() - 6.0) - thumbH;
    const double cx = track.left() + 3.0 + thumbH * 0.5 + travel * t;
    const QRectF thumbRect(cx - thumbW * 0.5, track.center().y() - thumbH * 0.5, thumbW, thumbH);

    const QColor thumbCol = lerpColor(
        (currentTheme() == ThemeMode::BraunCeramic) ? QColor("#FFFFFF") : QColor("#B9C0CC"),
        QColor("#FFFFFF"),
        std::max(t, h * 0.6));
    p.setPen(Qt::NoPen);
    p.setBrush(thumbCol);
    p.drawRoundedRect(thumbRect, thumbH * 0.5, thumbH * 0.5);

    if (!label_.isEmpty()) {
        p.setFont(makeUiFont(12, QFont::Medium));
        p.setPen(lerpColor(lerpColor(pal.textSecondary, pal.textPrimary, h), pal.textPrimary, t));
        p.drawText(QRectF(44, 0, width() - 44, height()), Qt::AlignVCenter | Qt::AlignLeft, label_);
    }
}

void TactileToggleWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        setChecked(!checked_, true);
    }
}

void TactileToggleWidget::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        setChecked(!checked_, true);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

} // namespace harmonious::ui
