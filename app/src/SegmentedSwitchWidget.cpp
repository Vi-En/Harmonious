#include "SegmentedSwitchWidget.h"
#include "Theme.h"

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>

namespace harmonious::ui {

SegmentedSwitchWidget::SegmentedSwitchWidget(const QStringList& options, QWidget* parent)
    : QWidget(parent), options_(options) {
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setFixedHeight(30);
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    recomputeRects();
    snapPillToCurrent();
}

void SegmentedSwitchWidget::setCompact(bool compact) {
    compact_ = compact;
    setFixedHeight(compact_ ? 26 : 30);
    updateGeometry();
    recomputeRects();
    snapPillToCurrent();
    update();
}

void SegmentedSwitchWidget::setOptions(const QStringList& options) {
    options_ = options;
    currentIndex_ = std::clamp(currentIndex_, 0, std::max(0, static_cast<int>(options_.size()) - 1));
    updateGeometry();
    recomputeRects();
    snapPillToCurrent();
    update();
}

void SegmentedSwitchWidget::setCurrentIndex(int idx, bool emitSignal) {
    if (options_.isEmpty()) return;
    const int clamped = std::clamp(idx, 0, static_cast<int>(options_.size()) - 1);
    const bool changed = (clamped != currentIndex_);
    currentIndex_ = clamped;
    recomputeRects();
    if (!initialized_ || MotionClock::instantMode()) {
        snapPillToCurrent();
        update();
    } else {
        animateToCurrent();
    }
    if (changed && emitSignal) emit currentIndexChanged(currentIndex_);
}

QSize SegmentedSwitchWidget::sizeHint() const {
    const int px = compact_ ? 10 : 12;
    QFontMetrics fm(makeUiFont(compact_ ? 11 : 12, QFont::Medium));
    double total = 6.0;
    for (const QString& o : options_) {
        total += std::max(compact_ ? 26 : 42, fm.horizontalAdvance(o) + px * 2);
    }
    return QSize(static_cast<int>(total), compact_ ? 26 : 30);
}

QSize SegmentedSwitchWidget::minimumSizeHint() const {
    return sizeHint();
}

void SegmentedSwitchWidget::recomputeRects() {
    segRects_.clear();
    if (options_.isEmpty()) return;

    const double pad = 3.0;
    const double innerW = std::max(10.0, width() - pad * 2.0);
    const double innerH = std::max(10.0, height() - pad * 2.0);

    const int px = compact_ ? 10 : 12;
    QFontMetrics fm(makeUiFont(compact_ ? 11 : 12, QFont::Medium));
    std::vector<double> desired;
    desired.reserve(options_.size());
    double sum = 0.0;
    for (const QString& o : options_) {
        const double w = std::max(compact_ ? 26.0 : 42.0, static_cast<double>(fm.horizontalAdvance(o) + px * 2));
        desired.push_back(w);
        sum += w;
    }

    const double scale = (sum > 0.0) ? (innerW / sum) : 1.0;
    double x = pad;
    for (double dw : desired) {
        const double w = dw * scale;
        segRects_.emplace_back(x, pad, w, innerH);
        x += w;
    }
}

void SegmentedSwitchWidget::snapPillToCurrent() {
    if (currentIndex_ >= 0 && currentIndex_ < static_cast<int>(segRects_.size())) {
        const QRectF& sr = segRects_[currentIndex_];
        pillX_.snap(sr.left());
        pillW_.snap(sr.width());
        initialized_ = true;
    }
}

void SegmentedSwitchWidget::animateToCurrent() {
    if (currentIndex_ < 0 || currentIndex_ >= static_cast<int>(segRects_.size())) return;
    const QRectF& sr = segRects_[currentIndex_];
    pillX_.setTarget(sr.left());
    pillW_.setTarget(sr.width());
    if (MotionClock::instantMode()) {
        snapPillToCurrent();
        update();
        return;
    }
    if (animSub_ != 0) return;
    animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        const bool a = pillX_.step(dt);
        const bool b = pillW_.step(dt);
        update();
        const bool keep = a || b;
        if (!keep) animSub_ = 0;
        return keep;
    });
}

int SegmentedSwitchWidget::hitTest(const QPointF& pos) const {
    for (int i = 0; i < static_cast<int>(segRects_.size()); ++i) {
        if (segRects_[i].contains(pos)) return i;
    }
    return -1;
}

void SegmentedSwitchWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    recomputeRects();
    snapPillToCurrent();
}

void SegmentedSwitchWidget::mouseMoveEvent(QMouseEvent* event) {
    const int idx = hitTest(event->position());
    if (idx != hoverIndex_) {
        hoverIndex_ = idx;
        update();
    }
}

void SegmentedSwitchWidget::leaveEvent(QEvent*) {
    if (hoverIndex_ != -1) {
        hoverIndex_ = -1;
        update();
    }
}

void SegmentedSwitchWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const int idx = hitTest(event->position());
    if (idx >= 0) {
        setCurrentIndex(idx, true);
    }
}

void SegmentedSwitchWidget::paintEvent(QPaintEvent*) {
    if (segRects_.size() != static_cast<size_t>(options_.size())) {
        recomputeRects();
        snapPillToCurrent();
    }

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto& pal = themePalette();
    const bool light = (currentTheme() == ThemeMode::BraunCeramic);

    // Recessed neutral track
    const QRectF track = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(QPen(pal.hairline, 1.0));
    p.setBrush(light ? QColor(20, 22, 26, 15) : QColor(255, 255, 255, 11));
    p.drawRoundedRect(track, compact_ ? 7.0 : 8.0, compact_ ? 7.0 : 8.0);

    // Gliding neutral elevated capsule (never neon orange!)
    if (initialized_ && !segRects_.empty()) {
        const QRectF pill(pillX_.value(), 3.0, std::max(8.0, pillW_.value()), height() - 6.0);
        if (light) {
            // Subtle ceramic shadow under lifted pill
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 18));
            p.drawRoundedRect(pill.translated(0.0, 1.0), compact_ ? 5.0 : 6.0, compact_ ? 5.0 : 6.0);
        }
        p.setPen(QPen(light ? QColor(20, 22, 26, 20) : QColor(255, 255, 255, 22), 1.0));
        p.setBrush(light ? pal.bgElevated : QColor("#232731"));
        p.drawRoundedRect(pill, compact_ ? 5.0 : 6.0, compact_ ? 5.0 : 6.0);
    }

    // Labels
    for (int i = 0; i < options_.size(); ++i) {
        const bool active = (i == currentIndex_);
        const bool hover = (i == hoverIndex_);
        QFont f = makeUiFont(compact_ ? 11 : 12, active ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        p.setPen(active ? pal.textPrimary : (hover ? pal.textPrimary : pal.textSecondary));
        p.drawText(segRects_[i], Qt::AlignCenter, options_[i]);
    }
}

} // namespace harmonious::ui
