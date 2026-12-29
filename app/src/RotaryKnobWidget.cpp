#include "RotaryKnobWidget.h"
#include "Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QRadialGradient>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

namespace {
constexpr double kStartAngleDeg = 225.0;
constexpr double kSweepAngleDeg = -270.0;
constexpr double kPi = 3.14159265358979323846;
}

RotaryKnobWidget::RotaryKnobWidget(const QString& label,
                                   double minVal,
                                   double maxVal,
                                   double defaultVal,
                                   const QString& unit,
                                   int decimals,
                                   QWidget* parent)
    : QWidget(parent),
      label_(label),
      min_(minVal),
      max_(std::max(minVal + 1e-6, maxVal)),
      default_(std::clamp(defaultVal, minVal, maxVal)),
      value_(std::clamp(defaultVal, minVal, maxVal)),
      displayValue_(value_),
      unit_(unit),
      decimals_(decimals) {
    setFixedSize(82, 98);
    setCursor(Qt::SizeVerCursor);
    setAttribute(Qt::WA_Hover, true);
    setToolTip(QString("%1 — drag vertically (Shift fine), scroll, double-click reset, click value to type").arg(label));
    sweep_.snap(value_);
}

QRectF RotaryKnobWidget::readoutRect() const {
    return QRectF(0, 77, width(), 18);
}

void RotaryKnobWidget::setValue(double v, bool emitSignal) {
    const double clamped = std::clamp(v, min_, max_);
    if (std::abs(clamped - value_) < 1e-9) return;
    value_ = clamped;
    displayValue_ = clamped;
    sweep_.snap(clamped);
    update();
    if (emitSignal) emit valueChanged(value_);
}

void RotaryKnobWidget::setAccentColor(const QColor& c) {
    accent_ = c;
    useCustomAccent_ = true;
    update();
}

void RotaryKnobWidget::setUnit(const QString& unit) {
    unit_ = unit;
    update();
}

void RotaryKnobWidget::animate() {
    if (MotionClock::instantMode()) {
        hover_.snap(hover_.target());
        sweep_.snap(sweep_.target());
        displayValue_ = sweep_.value();
        update();
        return;
    }
    if (animSub_ != 0) return;
    animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        const bool a = hover_.step(dt);
        const bool b = sweep_.step(dt);
        displayValue_ = sweep_.value();
        update();
        const bool keep = a || b;
        if (!keep) animSub_ = 0;
        return keep;
    });
}

void RotaryKnobWidget::enterEvent(QEnterEvent* event) {
    hover_.setTarget(1.0);
    animate();
    QWidget::enterEvent(event);
}

void RotaryKnobWidget::leaveEvent(QEvent* event) {
    hover_.setTarget(0.0);
    animate();
    QWidget::leaveEvent(event);
}

void RotaryKnobWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto& pal = themePalette();
    const bool light = (currentTheme() == ThemeMode::BraunCeramic);
    const double h = hover_.value();

    const double span = max_ - min_;
    const double norm = std::clamp((displayValue_ - min_) / span, 0.0, 1.0);
    const double defNorm = std::clamp((default_ - min_) / span, 0.0, 1.0);
    const bool isMoved = std::abs(norm - defNorm) > 0.008;
    const QColor activeAccent = useCustomAccent_ ? accent_ : pal.accent;
    const QColor arcCol = isMoved ? activeAccent : pal.textMuted;

    // Top micro-label
    QFont lf = makeUiFont(9, QFont::DemiBold);
    lf.setLetterSpacing(QFont::AbsoluteSpacing, 0.75);
    p.setFont(lf);
    p.setPen(lerpColor(pal.textMuted, pal.textSecondary, std::max(h, isMoved ? 0.8 : 0.0)));
    p.drawText(QRectF(0, 2, width(), 14), Qt::AlignCenter, label_.toUpper());

    const QPointF center(width() * 0.5, 48.0);

    // Calibrated Braun outer tick marks (11 notches around 270 deg)
    const double tickIn = 27.5;
    for (int i = 0; i <= 10; ++i) {
        const double u = static_cast<double>(i) / 10.0;
        const double deg = kStartAngleDeg + kSweepAngleDeg * u;
        const double rad = deg * kPi / 180.0;
        const bool major = (i == 0 || i == 5 || i == 10);
        const double tickOut = major ? 31.2 : 29.8;
        p.setPen(QPen(major ? pal.textMuted : pal.hairlineStrong, major ? 1.15 : 0.85, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(center.x() + std::cos(rad) * tickIn, center.y() - std::sin(rad) * tickIn),
                   QPointF(center.x() + std::cos(rad) * tickOut, center.y() - std::sin(rad) * tickOut));
    }

    // Track arc
    const double arcR = 23.5;
    const QRectF arcRect(center.x() - arcR, center.y() - arcR, arcR * 2.0, arcR * 2.0);
    p.setPen(QPen(light ? QColor(20, 22, 26, 26) : QColor(255, 255, 255, 22), 2.4, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(arcRect, static_cast<int>(kStartAngleDeg * 16), static_cast<int>(kSweepAngleDeg * 16));

    // Active sweep (bipolar from 0 if knob spans negative & positive)
    const bool isBipolar = (min_ < 0.0 && max_ > 0.0);
    const double startN = isBipolar ? std::clamp((0.0 - min_) / span, 0.0, 1.0) : 0.0;
    const double deltaN = norm - startN;
    if (std::abs(deltaN) > 0.004) {
        p.setPen(QPen(arcCol, 2.4, Qt::SolidLine, Qt::RoundCap));
        const double aStart = (kStartAngleDeg + kSweepAngleDeg * startN) * 16.0;
        const double aSpan = kSweepAngleDeg * deltaN * 16.0;
        p.drawArc(arcRect, static_cast<int>(std::round(aStart)), static_cast<int>(std::round(aSpan)));
    }

    // Subtle hover halo ring
    if (h > 0.01) {
        QColor halo = activeAccent;
        halo.setAlphaF(0.16 * h);
        p.setPen(QPen(halo, 3.0));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(center, 20.5, 20.5);
    }

    // Machined anodized / ceramic cap body
    const double capR = 18.0;
    QRadialGradient capGrad(center.x() - 4.0, center.y() - 5.0, capR * 1.5);
    if (light) {
        capGrad.setColorAt(0.0, QColor("#FFFFFF"));
        capGrad.setColorAt(1.0, QColor("#DCDCD4"));
    } else {
        capGrad.setColorAt(0.0, QColor("#292E38"));
        capGrad.setColorAt(1.0, QColor("#15181F"));
    }
    p.setBrush(capGrad);
    p.setPen(QPen(lerpColor(pal.hairlineStrong, activeAccent, h * 0.45), 1.0));
    p.drawEllipse(center, capR, capR);

    // Subtle indicator pointer line
    const double deg = kStartAngleDeg + kSweepAngleDeg * norm;
    const double rad = deg * kPi / 180.0;
    const QPointF pIn(center.x() + std::cos(rad) * 7.0, center.y() - std::sin(rad) * 7.0);
    const QPointF pOut(center.x() + std::cos(rad) * (capR - 2.8), center.y() - std::sin(rad) * (capR - 2.8));
    p.setPen(QPen(isMoved ? activeAccent : pal.textPrimary, 2.0, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(pIn, pOut);

    // Tabular monospace readout
    if (!inlineEdit_ || !inlineEdit_->isVisible()) {
        p.setFont(makeMonoFont(11, true));
        p.setPen(lerpColor(pal.textSecondary, pal.textPrimary, isMoved ? 1.0 : std::max(0.55, h)));
        QString valStr = QString::number(displayValue_, 'f', decimals_);
        if (isBipolar && displayValue_ > 0.0005) valStr = "+" + valStr;
        if (!unit_.isEmpty()) valStr += " " + unit_;
        p.drawText(readoutRect(), Qt::AlignCenter, valStr);
    }
}

void RotaryKnobWidget::openInlineEditor() {
    if (!inlineEdit_) {
        inlineEdit_ = new QLineEdit(this);
        inlineEdit_->setFrame(false);
        inlineEdit_->setAlignment(Qt::AlignCenter);
        connect(inlineEdit_, &QLineEdit::editingFinished, this, &RotaryKnobWidget::commitInlineEditor);
    }
    inlineEdit_->setFont(makeMonoFont(11, true));
    inlineEdit_->setText(QString::number(value_, 'f', decimals_));
    inlineEdit_->setGeometry(readoutRect().toRect().adjusted(6, -1, -6, 1));
    inlineEdit_->show();
    inlineEdit_->setFocus();
    inlineEdit_->selectAll();
}

void RotaryKnobWidget::commitInlineEditor() {
    if (!inlineEdit_ || !inlineEdit_->isVisible()) return;
    bool ok = false;
    const double parsed = inlineEdit_->text().trimmed().toDouble(&ok);
    inlineEdit_->hide();
    if (ok) {
        value_ = std::clamp(parsed, min_, max_);
        sweep_.setTarget(value_);
        animate();
        emit valueChanged(value_);
    }
    update();
}

void RotaryKnobWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        if (readoutRect().contains(event->position())) {
            openInlineEditor();
            return;
        }
        dragging_ = true;
        dragStartY_ = event->position().y();
        dragStartVal_ = value_;
    }
}

void RotaryKnobWidget::mouseMoveEvent(QMouseEvent* event) {
    if (!dragging_) return;
    const double dy = dragStartY_ - event->position().y();
    const double sens = (event->modifiers() & Qt::ShiftModifier) ? 0.001 : 0.0062;
    const double span = max_ - min_;
    double next = std::clamp(dragStartVal_ + dy * sens * span, min_, max_);
    // Tactile magnetic detent at default/zero
    if (std::abs(next - default_) < span * 0.012 && !(event->modifiers() & Qt::ShiftModifier)) {
        next = default_;
    }
    if (std::abs(next - value_) > 1e-9) {
        value_ = next;
        displayValue_ = next;
        sweep_.snap(next);
        update();
        emit valueChanged(value_);
    }
}

void RotaryKnobWidget::mouseReleaseEvent(QMouseEvent*) {
    dragging_ = false;
}

void RotaryKnobWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        value_ = default_;
        sweep_.setTarget(default_);
        animate();
        emit valueChanged(value_);
    }
}

void RotaryKnobWidget::wheelEvent(QWheelEvent* event) {
    const double step = ((event->modifiers() & Qt::ShiftModifier) ? 0.005 : 0.03) * (max_ - min_);
    const double dir = event->angleDelta().y() > 0 ? 1.0 : -1.0;
    const double next = std::clamp(value_ + dir * step, min_, max_);
    value_ = next;
    sweep_.setTarget(next);
    animate();
    emit valueChanged(value_);
    event->accept();
}

} // namespace harmonious::ui
