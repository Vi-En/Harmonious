#include "WaveformSeekbarWidget.h"

#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

WaveformSeekbarWidget::WaveformSeekbarWidget(QWidget* parent)
    : QWidget(parent) {
    setFixedHeight(30);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
}

void WaveformSeekbarWidget::setWaveform(const std::vector<uint8_t>& peaks,
                                        const std::vector<uint8_t>& rms) {
    peaks_ = peaks;
    rms_ = rms;
    cacheDirty_ = true;
    update();
}

void WaveformSeekbarWidget::clearWaveform() {
    peaks_.clear();
    rms_.clear();
    cacheDirty_ = true;
    update();
}

void WaveformSeekbarWidget::setPosition(double posSec, double durSec) {
    if (dragging_) return;
    const double np = std::max(0.0, posSec);
    const double nd = std::max(0.0, durSec);
    if (std::abs(np - posSec_) < 1e-4 && std::abs(nd - durSec_) < 1e-4) return;
    posSec_ = np;
    durSec_ = nd;
    update();
}

void WaveformSeekbarWidget::setBitPerfectStyle(bool on) {
    if (bitPerfect_ != on) {
        bitPerfect_ = on;
        cacheDirty_ = true;
        update();
    }
}

void WaveformSeekbarWidget::setAbLoop(bool active, double aSec, double bSec) {
    if (abActive_ == active && std::abs(abA_ - aSec) < 1e-4 && std::abs(abB_ - bSec) < 1e-4) return;
    abActive_ = active;
    abA_ = aSec;
    abB_ = bSec;
    update();
}

void WaveformSeekbarWidget::setBookmarkTimes(const std::vector<double>& timesSec) {
    bookmarkTimes_ = timesSec;
    update();
}

void WaveformSeekbarWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    cacheDirty_ = true;
}

double WaveformSeekbarWidget::xToFraction(double x) const {
    if (width() <= 1) return 0.0;
    return std::clamp(x / static_cast<double>(width() - 1), 0.0, 1.0);
}

void WaveformSeekbarWidget::animateHover() {
    if (MotionClock::instantMode()) {
        hoverOpacity_.snap(hoverOpacity_.target());
        update();
        return;
    }
    if (animSub_ != 0) return;
    animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        const bool alive = hoverOpacity_.step(dt);
        update();
        if (!alive) animSub_ = 0;
        return alive;
    });
}

void WaveformSeekbarWidget::rebuildCache() {
    const double dpr = devicePixelRatioF();
    const QSize logical = size();
    if (logical.width() <= 2 || logical.height() <= 2) return;

    const QSize phys(std::max(1, static_cast<int>(std::ceil(logical.width() * dpr))),
                     std::max(1, static_cast<int>(std::ceil(logical.height() * dpr))));
    unplayedCache_ = QPixmap(phys);
    playedCache_ = QPixmap(phys);
    unplayedCache_.setDevicePixelRatio(dpr);
    playedCache_.setDevicePixelRatio(dpr);
    unplayedCache_.fill(Qt::transparent);
    playedCache_.fill(Qt::transparent);

    const auto& pal = themePalette();
    const bool light = (currentTheme() == ThemeMode::BraunCeramic);
    const QColor activePk = bitPerfect_ ? pal.accentBitPerfect : pal.accent;
    QColor activeRm = activePk;
    activeRm = activePk.lighter(light ? 120 : 128);
    const QColor unplayedPk = light ? QColor(20, 22, 26, 36) : QColor(255, 255, 255, 34);
    const QColor unplayedRm = light ? QColor(20, 22, 26, 60) : QColor(255, 255, 255, 58);

    const double midY = logical.height() * 0.5;
    const double maxHalfH = (logical.height() * 0.5) - 4.0;

    auto renderLayer = [&](QPixmap& pm, const QColor& pkCol, const QColor& rmCol) {
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);

        const size_t n = peaks_.size();
        if (n > 0) {
            const double step = 3.5;
            const double barW = 2.0;
            const int barCount = std::max(1, static_cast<int>(logical.width() / step));
            for (int i = 0; i < barCount; ++i) {
                const size_t idx = std::min(n - 1, static_cast<size_t>((static_cast<double>(i) / barCount) * n));
                const double pk = static_cast<double>(peaks_[idx]) / 255.0;
                const double rm = (idx < rms_.size()) ? (static_cast<double>(rms_[idx]) / 255.0) : pk * 0.6;
                const double bx = i * step + 0.75;
                const double pkH = std::max(1.8, pk * maxHalfH);
                const double rmH = std::max(1.2, rm * maxHalfH);
                p.setBrush(pkCol);
                p.drawRoundedRect(QRectF(bx, midY - pkH, barW, pkH * 2.0), 1.0, 1.0);
                p.setBrush(rmCol);
                p.drawRoundedRect(QRectF(bx, midY - rmH, barW, rmH * 2.0), 1.0, 1.0);
            }
        } else {
            p.setBrush(pkCol);
            p.drawRoundedRect(QRectF(0.0, midY - 1.5, logical.width(), 3.0), 1.5, 1.5);
        }
    };

    renderLayer(unplayedCache_, unplayedPk, unplayedRm);
    renderLayer(playedCache_, activePk, activeRm);

    cachedSize_ = logical;
    cachedDpr_ = dpr;
    cachedTheme_ = currentTheme();
    cachedBp_ = bitPerfect_;
    cacheDirty_ = false;
}

void WaveformSeekbarWidget::paintEvent(QPaintEvent*) {
    if (cacheDirty_ || cachedSize_ != size() || std::abs(cachedDpr_ - devicePixelRatioF()) > 0.01
        || cachedTheme_ != currentTheme() || cachedBp_ != bitPerfect_) {
        rebuildCache();
    }

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto& pal = themePalette();
    const double w = width();
    const double h = height();
    const double frac = (durSec_ > 0.0) ? std::clamp(posSec_ / durSec_, 0.0, 1.0) : 0.0;
    const double playX = frac * w;

    // A-B Repeat Loop subtle bracket
    if (abActive_ && durSec_ > 0.0 && abB_ > abA_) {
        const double xA = std::clamp(abA_ / durSec_, 0.0, 1.0) * w;
        const double xB = std::clamp(abB_ / durSec_, 0.0, 1.0) * w;
        QColor tint = pal.accent;
        tint.setAlpha(24);
        p.fillRect(QRectF(xA, 2.0, std::max(2.0, xB - xA), h - 4.0), tint);
        p.setPen(QPen(pal.accent, 1.4));
        p.drawLine(QPointF(xA, 3.0), QPointF(xA, h - 3.0));
        p.drawLine(QPointF(xB, 3.0), QPointF(xB, h - 3.0));
    }

    // Blit cached layers (O(1) per frame!)
    if (!unplayedCache_.isNull()) {
        p.drawPixmap(0, 0, unplayedCache_);
    }
    if (!playedCache_.isNull() && playX > 0.5) {
        p.save();
        p.setClipRect(QRectF(0.0, 0.0, playX, h));
        p.drawPixmap(0, 0, playedCache_);
        p.restore();
    }

    // Bookmark tick dots along top hairline
    if (!bookmarkTimes_.empty() && durSec_ > 0.0) {
        p.setPen(Qt::NoPen);
        p.setBrush(pal.textPrimary);
        for (double t : bookmarkTimes_) {
            const double bx = std::clamp(t / durSec_, 0.0, 1.0) * w;
            p.drawEllipse(QPointF(bx, 3.0), 2.0, 2.0);
        }
    }

    // Playhead needle
    if (durSec_ > 0.0) {
        p.setPen(QPen(pal.textPrimary, 1.5, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(playX, 2.0), QPointF(playX, h - 2.0));
    }

    // Hover crosshair & sleek painted timestamp pill
    const double ho = hoverOpacity_.value();
    if (ho > 0.02 && hoverFrac_ >= 0.0 && durSec_ > 0.0) {
        const double hx = hoverFrac_ * w;
        QColor ch = pal.textSecondary;
        ch.setAlphaF(0.65 * ho);
        p.setPen(QPen(ch, 1.0));
        p.drawLine(QPointF(hx, 3.0), QPointF(hx, h - 3.0));

        const QString txt = formatTimeSec(hoverFrac_ * durSec_);
        QFont f = makeMonoFont(10, true);
        p.setFont(f);
        const QFontMetrics fm(f);
        const double pw = fm.horizontalAdvance(txt) + 12.0;
        const double ph = 16.0;
        const double px = std::clamp(hx - pw * 0.5, 2.0, std::max(2.0, w - pw - 2.0));
        const QRectF pill(px, 1.0, pw, ph);

        p.save();
        p.setOpacity(ho);
        p.setPen(QPen(pal.hairlineStrong, 1.0));
        p.setBrush(pal.bgElevated);
        p.drawRoundedRect(pill, 4.0, 4.0);
        p.setPen(pal.textPrimary);
        p.drawText(pill, Qt::AlignCenter, txt);
        p.restore();
    }
}

void WaveformSeekbarWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && durSec_ > 0.0) {
        dragging_ = true;
        const double f = xToFraction(event->position().x());
        posSec_ = f * durSec_;
        hoverFrac_ = f;
        hoverOpacity_.setTarget(1.0);
        animateHover();
        update();
    }
}

void WaveformSeekbarWidget::mouseMoveEvent(QMouseEvent* event) {
    const double f = xToFraction(event->position().x());
    hoverFrac_ = f;
    hoverOpacity_.setTarget(1.0);
    if (dragging_ && durSec_ > 0.0) {
        posSec_ = f * durSec_;
    }
    animateHover();
    update();
}

void WaveformSeekbarWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (dragging_ && event->button() == Qt::LeftButton) {
        dragging_ = false;
        const double f = xToFraction(event->position().x());
        posSec_ = f * durSec_;
        if (durSec_ > 0.0) emit seekRequested(posSec_);
        update();
    }
}

void WaveformSeekbarWidget::leaveEvent(QEvent*) {
    if (!dragging_) {
        hoverOpacity_.setTarget(0.0);
        animateHover();
    }
}

} // namespace harmonious::ui
