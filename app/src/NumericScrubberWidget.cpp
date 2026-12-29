#include "NumericScrubberWidget.h"
#include "Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

NumericScrubberWidget::NumericScrubberWidget(const QString& label,
                                             double minVal,
                                             double maxVal,
                                             double defaultVal,
                                             const QString& unit,
                                             int decimals,
                                             bool logarithmic,
                                             QWidget* parent)
    : QWidget(parent),
      label_(label),
      min_(minVal),
      max_(std::max(minVal + 1e-6, maxVal)),
      default_(std::clamp(defaultVal, minVal, maxVal)),
      value_(std::clamp(defaultVal, minVal, maxVal)),
      displayValue_(value_),
      unit_(unit),
      decimals_(decimals),
      log_(logarithmic && minVal > 0.0) {
    setFixedHeight(40);
    setMinimumWidth(86);
    setCursor(Qt::SizeHorCursor);
    setAttribute(Qt::WA_Hover, true);
    setToolTip(QString("%1 — drag to adjust (Shift fine), click to type, double-click to reset").arg(label));
    sweep_.snap(value_);
}

double NumericScrubberWidget::valueToNorm(double v) const {
    const double c = std::clamp(v, min_, max_);
    if (log_) {
        return (std::log10(c) - std::log10(min_)) / (std::log10(max_) - std::log10(min_));
    }
    return (c - min_) / (max_ - min_);
}

double NumericScrubberWidget::normToValue(double n) const {
    const double t = std::clamp(n, 0.0, 1.0);
    if (log_) {
        return std::pow(10.0, std::log10(min_) + t * (std::log10(max_) - std::log10(min_)));
    }
    return min_ + t * (max_ - min_);
}

QString NumericScrubberWidget::formatValue(double v) const {
    if (autoKhz_ && v >= 1000.0) {
        return QString::number(v / 1000.0, 'f', v >= 10000.0 ? 1 : 2) + " kHz";
    }
    if (autoKhz_) {
        return QString::number(v, 'f', v >= 100.0 ? 0 : 1) + " Hz";
    }
    const QString prefix = (min_ < 0.0 && max_ > 0.0 && v > 0.0005) ? QString("+") : QString();
    QString s = prefix + QString::number(v, 'f', decimals_);
    if (!unit_.isEmpty()) s += " " + unit_;
    return s;
}

void NumericScrubberWidget::setValue(double v, bool emitSignal) {
    const double clamped = std::clamp(v, min_, max_);
    if (std::abs(clamped - value_) < 1e-9) return;
    value_ = clamped;
    displayValue_ = clamped;
    sweep_.snap(clamped);
    update();
    if (emitSignal) emit valueChanged(value_);
}

void NumericScrubberWidget::animate() {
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

void NumericScrubberWidget::enterEvent(QEnterEvent* event) {
    hover_.setTarget(1.0);
    animate();
    QWidget::enterEvent(event);
}

void NumericScrubberWidget::leaveEvent(QEvent* event) {
    hover_.setTarget(0.0);
    animate();
    QWidget::leaveEvent(event);
}

void NumericScrubberWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        dragging_ = true;
        moved_ = false;
        dragStart_ = event->position();
        dragStartNorm_ = valueToNorm(value_);
    }
}

void NumericScrubberWidget::mouseMoveEvent(QMouseEvent* event) {
    if (!dragging_) return;
    const double dx = event->position().x() - dragStart_.x();
    const double dy = dragStart_.y() - event->position().y();
    const double delta = (std::abs(dx) >= std::abs(dy)) ? dx : dy;
    if (std::abs(dx) > 3.0 || std::abs(dy) > 3.0) moved_ = true;
    if (!moved_) return;

    const double sens = (event->modifiers() & Qt::ShiftModifier) ? 0.0008 : 0.0052;
    double next = normToValue(dragStartNorm_ + delta * sens);
    // Gentle magnetic detent at default
    const double defNorm = valueToNorm(default_);
    if (std::abs(valueToNorm(next) - defNorm) < 0.012 && !(event->modifiers() & Qt::ShiftModifier)) {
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

void NumericScrubberWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (dragging_ && event->button() == Qt::LeftButton) {
        dragging_ = false;
        if (!moved_) {
            openInlineEditor();
        }
    }
}

void NumericScrubberWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        value_ = default_;
        sweep_.setTarget(default_);
        animate();
        emit valueChanged(value_);
    }
}

void NumericScrubberWidget::wheelEvent(QWheelEvent* event) {
    const double dir = event->angleDelta().y() > 0 ? 1.0 : -1.0;
    const double step = (event->modifiers() & Qt::ShiftModifier) ? 0.004 : 0.025;
    const double next = normToValue(valueToNorm(value_) + dir * step);
    value_ = next;
    sweep_.setTarget(next);
    animate();
    emit valueChanged(value_);
    event->accept();
}

void NumericScrubberWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (inlineEdit_) inlineEdit_->setGeometry(rect().adjusted(4, 14, -4, -3));
}

void NumericScrubberWidget::openInlineEditor() {
    if (!inlineEdit_) {
        inlineEdit_ = new QLineEdit(this);
        inlineEdit_->setFrame(false);
        inlineEdit_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        connect(inlineEdit_, &QLineEdit::editingFinished, this, &NumericScrubberWidget::commitInlineEditor);
    }
    inlineEdit_->setFont(makeMonoFont(12, true));
    inlineEdit_->setText(QString::number(value_, 'f', autoKhz_ ? 1 : decimals_));
    inlineEdit_->setGeometry(rect().adjusted(8, 15, -8, -4));
    inlineEdit_->show();
    inlineEdit_->setFocus();
    inlineEdit_->selectAll();
}

void NumericScrubberWidget::commitInlineEditor() {
    if (!inlineEdit_ || !inlineEdit_->isVisible()) return;
    QString raw = inlineEdit_->text().trimmed().toLower();
    double mult = 1.0;
    if (raw.endsWith("khz")) {
        mult = 1000.0;
        raw.chop(3);
    } else if (raw.endsWith("k")) {
        mult = 1000.0;
        raw.chop(1);
    } else if (raw.endsWith("hz")) {
        raw.chop(2);
    } else if (raw.endsWith("db")) {
        raw.chop(2);
    }
    bool ok = false;
    const double parsed = raw.trimmed().toDouble(&ok) * mult;
    inlineEdit_->hide();
    if (ok) {
        value_ = std::clamp(parsed, min_, max_);
        sweep_.setTarget(value_);
        animate();
        emit valueChanged(value_);
    }
    update();
}

void NumericScrubberWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto& pal = themePalette();
    const double h = hover_.value();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);

    QColor bg = pal.bgElevated;
    bg.setAlphaF(dragging_ ? 0.95 : (0.0 + 0.72 * h));
    if (bg.alpha() > 0) {
        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(r, 6, 6);
    }

    // Label
    QFont lf = font();
    lf.setPixelSize(9);
    lf.setWeight(QFont::DemiBold);
    lf.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
    p.setFont(lf);
    p.setPen(lerpColor(pal.textMuted, pal.textSecondary, h));
    p.drawText(QRectF(8, 4, width() - 16, 12), Qt::AlignLeft | Qt::AlignVCenter, label_.toUpper());

    // Value (tabular mono)
    if (!inlineEdit_ || !inlineEdit_->isVisible()) {
        p.setFont(makeMonoFont(12, true));
        p.setPen(pal.textPrimary);
        p.drawText(QRectF(8, 16, width() - 16, 18), Qt::AlignLeft | Qt::AlignVCenter, formatValue(displayValue_));
    }

    // Subtle bottom proportion hairline
    const double lineY = height() - 2.0;
    const double trackW = std::max(10.0, width() - 16.0);
    p.fillRect(QRectF(8.0, lineY, trackW, 1.5), pal.hairline);

    const double norm = valueToNorm(displayValue_);
    const bool isBipolar = (min_ < 0.0 && max_ > 0.0);
    if (isBipolar) {
        const double zeroX = 8.0 + valueToNorm(0.0) * trackW;
        const double curX = 8.0 + norm * trackW;
        const double x0 = std::min(zeroX, curX);
        const double w0 = std::max(0.0, std::abs(curX - zeroX));
        if (w0 > 0.5) {
            p.fillRect(QRectF(x0, lineY, w0, 1.5), pal.accent);
        }
    } else {
        p.fillRect(QRectF(8.0, lineY, trackW * norm, 1.5),
                   lerpColor(pal.textMuted, pal.textPrimary, h));
    }
}

} // namespace harmonious::ui
