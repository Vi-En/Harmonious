#include "SpectrumMeterWidget.h"
#include "Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

SpectrumMeterWidget::SpectrumMeterWidget(QWidget* parent)
    : QWidget(parent) {
    setMinimumHeight(144);
    setCursor(Qt::PointingHandCursor);
    setToolTip("Studio Instrument Display — SPEC / SCOPE / PHASE; click meter to clear clip hold");
    smoothSpec_.fill(-96.0f);
    peakSpec_.fill(-96.0f);
    peakVel_.fill(0.0f);
}

void SpectrumMeterWidget::setSnapshot(const MeterSnapshot& snap) {
    target_ = snap;
    if (MotionClock::instantMode()) {
        for (size_t i = 0; i < kSpectrumBins; ++i) {
            smoothSpec_[i] = snap.spectrumDb[i];
            peakSpec_[i] = snap.spectrumDb[i] + 1.5f;
            peakVel_[i] = 0.0f;
        }
        for (int ch = 0; ch < 2; ++ch) {
            smoothPeak_[ch] = snap.peakDb[ch];
            smoothRms_[ch] = snap.rmsDb[ch];
            smoothHold_[ch] = snap.peakHoldDb[ch];
        }
        update();
        return;
    }
    startBallistics();
}

void SpectrumMeterWidget::setDisplayMode(Mode mode) {
    mode_ = mode;
    const QRectF targetR = modePillRect(static_cast<int>(mode_));
    if (!initialized_ || MotionClock::instantMode()) {
        pillX_.snap(targetR.left());
        initialized_ = true;
        update();
    } else {
        pillX_.setTarget(targetR.left());
        startBallistics();
    }
}

QRectF SpectrumMeterWidget::modePillRect(int idx) const {
    const double w = 40.0;
    const double h = 16.0;
    const double gap = 2.0;
    const double totalW = w * 3 + gap * 2;
    const double x0 = width() - 10.0 - totalW;
    return QRectF(x0 + idx * (w + gap), 7.0, w, h);
}

void SpectrumMeterWidget::startBallistics() {
    if (animSub_ != 0) return;
    animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        const float atk = static_cast<float>(1.0 - std::exp(-dt / 0.012));
        const float rel = static_cast<float>(1.0 - std::exp(-dt / 0.180));
        bool moving = pillX_.step(dt);

        for (size_t i = 0; i < kSpectrumBins; ++i) {
            const float tv = target_.spectrumDb[i];
            const float k = (tv > smoothSpec_[i]) ? atk : rel;
            smoothSpec_[i] += (tv - smoothSpec_[i]) * k;
            if (std::abs(tv - smoothSpec_[i]) > 0.25f) moving = true;

            if (smoothSpec_[i] >= peakSpec_[i]) {
                peakSpec_[i] = smoothSpec_[i];
                peakVel_[i] = 0.0f;
            } else {
                peakVel_[i] += static_cast<float>(55.0 * dt);
                peakSpec_[i] = std::max(-96.0f, peakSpec_[i] - peakVel_[i] * static_cast<float>(dt));
                if (peakSpec_[i] > smoothSpec_[i] + 0.5f) moving = true;
            }
        }

        for (int ch = 0; ch < 2; ++ch) {
            const float pk = target_.peakDb[ch];
            smoothPeak_[ch] += (pk - smoothPeak_[ch]) * (pk > smoothPeak_[ch] ? atk : rel);
            const float rm = target_.rmsDb[ch];
            smoothRms_[ch] += (rm - smoothRms_[ch]) * (rm > smoothRms_[ch] ? atk : rel);
            const float hd = target_.peakHoldDb[ch];
            smoothHold_[ch] += (hd - smoothHold_[ch]) * (hd > smoothHold_[ch] ? 0.6f : static_cast<float>(1.0 - std::exp(-dt / 0.25)));
            if (std::abs(pk - smoothPeak_[ch]) > 0.15f) moving = true;
        }

        update();
        if (!moving) animSub_ = 0;
        return moving;
    });
}

void SpectrumMeterWidget::mousePressEvent(QMouseEvent* event) {
    for (int i = 0; i < 3; ++i) {
        if (modePillRect(i).contains(event->position())) {
            setDisplayMode(static_cast<Mode>(i));
            return;
        }
    }
    emit clipResetRequested();
}

void SpectrumMeterWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto& pal = themePalette();
    const QRectF bezel = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath clip;
    clip.addRoundedRect(bezel, 8.0, 8.0);

    // Matte recessed instrument glass cleanly clipped (zero corner leak)
    p.save();
    p.setClipPath(clip);
    p.fillRect(rect(), pal.oledBg);

    // Top bar: instrument label + sliding neutral micro-switcher
    p.setFont(makeMonoFont(9, true));
    p.setPen(QColor(255, 255, 255, 115));
    const char* hdrTxt = (mode_ == Spectrum) ? "FFT · 96B" : (mode_ == Scope ? "SCOPE L/R" : "PHASE X-Y");
    p.drawText(QRectF(11, 7, 84, 16), Qt::AlignVCenter | Qt::AlignLeft, hdrTxt);

    if (!initialized_) {
        pillX_.snap(modePillRect(static_cast<int>(mode_)).left());
        initialized_ = true;
    }

    // Switcher trough
    const QRectF r0 = modePillRect(0);
    const QRectF r2 = modePillRect(2);
    const QRectF trough(r0.left() - 2, r0.top() - 1, (r2.right() - r0.left()) + 4, r0.height() + 2);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 255, 255, 12));
    p.drawRoundedRect(trough, 4.5, 4.5);

    // Sliding neutral active pill
    const QRectF activePill(pillX_.value(), r0.top(), r0.width(), r0.height());
    p.setBrush(QColor(255, 255, 255, 36));
    p.drawRoundedRect(activePill, 3.5, 3.5);

    p.setFont(makeMonoFont(8, true));
    const char* pills[3] = {"SPEC", "SCOPE", "PHASE"};
    for (int i = 0; i < 3; ++i) {
        const bool act = (static_cast<int>(mode_) == i);
        p.setPen(act ? QColor(255, 255, 255, 235) : QColor(255, 255, 255, 105));
        p.drawText(modePillRect(i), Qt::AlignCenter, pills[i]);
    }

    const double pad = 10.0;
    const double headerH = 29.0;
    const double vuH = 38.0;
    const QRectF plot(pad, headerH, width() - pad * 2.0, std::max(44.0, height() - headerH - vuH - 6.0));

    // Ultra-subtle phosphor graticule
    p.setPen(QPen(QColor(255, 255, 255, 13), 1.0));
    for (int g = 1; g < 4; ++g) {
        const double y = plot.top() + plot.height() * g / 4.0;
        p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
    }

    if (mode_ == Spectrum) {
        const double step = plot.width() / static_cast<double>(kSpectrumBins);
        const double barW = std::max(1.0, step - 1.0);
        for (size_t i = 0; i < kSpectrumBins; ++i) {
            const double norm = std::clamp((static_cast<double>(smoothSpec_[i]) + 86.0) / 86.0, 0.0, 1.0);
            const double h = norm * plot.height();
            const double x = plot.left() + static_cast<double>(i) * step;
            const double y = plot.bottom() - h;

            QColor c = QColor(220, 226, 235, 182);
            if (norm > 0.90) c = QColor("#D9383A");
            else if (norm > 0.78) c = QColor("#E8501A");

            if (h > 0.5) p.fillRect(QRectF(x, y, barW, h), c);

            // Gravity-falling phosphor peak dot
            const double pNorm = std::clamp((static_cast<double>(peakSpec_[i]) + 86.0) / 86.0, 0.0, 1.0);
            if (pNorm > 0.03) {
                const double py = plot.bottom() - pNorm * plot.height();
                p.fillRect(QRectF(x, py - 1.0, barW, 1.2), QColor(255, 255, 255, 120));
            }
        }
    } else if (mode_ == Scope) {
        const double midY = plot.center().y();
        const double amp = plot.height() * 0.44;
        p.setPen(QPen(QColor(255, 255, 255, 22), 1.0));
        p.drawLine(QPointF(plot.left(), midY), QPointF(plot.right(), midY));

        auto drawTrace = [&](const std::array<float, kScopeSamples>& buf, const QColor& col) {
            QPainterPath path;
            for (size_t i = 0; i < kScopeSamples; ++i) {
                const double x = plot.left() + (static_cast<double>(i) / (kScopeSamples - 1)) * plot.width();
                const double y = midY - std::clamp(static_cast<double>(buf[i]), -1.0, 1.0) * amp;
                if (i == 0) path.moveTo(x, y);
                else path.lineTo(x, y);
            }
            p.setPen(QPen(col, 1.35));
            p.drawPath(path);
        };
        drawTrace(target_.scopeL, QColor(235, 238, 245, 215));
        drawTrace(target_.scopeR, QColor("#E8501A"));
    } else {
        const double side = std::min(plot.width() - 32.0, plot.height() - 14.0);
        const QPointF ctr(plot.center().x(), plot.top() + side * 0.5 + 1.0);
        p.setPen(QPen(QColor(255, 255, 255, 24), 1.0));
        p.drawEllipse(ctr, side * 0.48, side * 0.48);
        p.drawLine(QPointF(ctr.x() - side * 0.48, ctr.y()), QPointF(ctr.x() + side * 0.48, ctr.y()));
        p.drawLine(QPointF(ctr.x(), ctr.y() - side * 0.48), QPointF(ctr.x(), ctr.y() + side * 0.48));

        p.setPen(QPen(QColor(230, 235, 242, 185), 1.4));
        for (size_t i = 0; i < kScopeSamples; i += 2) {
            const double l = std::clamp(static_cast<double>(target_.scopeL[i]), -1.0, 1.0);
            const double r = std::clamp(static_cast<double>(target_.scopeR[i]), -1.0, 1.0);
            const double x = ctr.x() + (r - l) * 0.707 * side * 0.44;
            const double y = ctr.y() - (l + r) * 0.707 * side * 0.44;
            p.drawPoint(QPointF(x, y));
        }

        const QRectF cBar(plot.left() + 14, plot.bottom() - 6, plot.width() - 28, 3);
        p.fillRect(cBar, QColor(255, 255, 255, 20));
        const double midX = cBar.center().x();
        const double corr = std::clamp(static_cast<double>(target_.stereoCorrelation), -1.0, 1.0);
        const QColor cCol = (corr < 0.0) ? QColor("#D9383A") : QColor(230, 235, 242, 200);
        p.fillRect(QRectF(std::min(midX, midX + corr * cBar.width() * 0.5), cBar.top(),
                          std::abs(corr) * cBar.width() * 0.5, cBar.height()), cCol);
    }

    // Bottom L / R slim precision peak + RMS + hold + clip LED
    const double vuTop = plot.bottom() + 8.0;
    const double labelW = 13.0;
    const double clipW = 12.0;
    const double barW = std::max(30.0, width() - pad * 2.0 - labelW - clipW - 8.0);
    const char* chNames[2] = {"L", "R"};
    const auto dbToNorm = [](float db) {
        return std::clamp((static_cast<double>(db) + 60.0) / 60.0, 0.0, 1.0);
    };

    p.setFont(makeMonoFont(9, true));
    for (int ch = 0; ch < 2; ++ch) {
        const double y = vuTop + ch * 10.0;
        p.setPen(QColor(255, 255, 255, 115));
        p.drawText(QRectF(pad, y, labelW, 8), Qt::AlignLeft | Qt::AlignVCenter, chNames[ch]);
        const QRectF tr(pad + labelW, y + 2.0, barW, 4.0);
        p.fillRect(tr, QColor(255, 255, 255, 18));

        const double pkN = dbToNorm(smoothPeak_[ch]);
        if (pkN > 0.005) {
            QColor pkCol = (pkN > 0.96) ? QColor("#D9383A")
                         : (pkN > 0.85) ? QColor("#E8501A")
                                        : QColor(225, 230, 238, 195);
            p.fillRect(QRectF(tr.left(), tr.top(), tr.width() * pkN, tr.height()), pkCol);
        }
        const double rmN = dbToNorm(smoothRms_[ch]);
        if (rmN > 0.005) {
            p.fillRect(QRectF(tr.left(), tr.top() + 1.0, tr.width() * rmN, 2.0), QColor(255, 255, 255, 165));
        }

        const double holdN = dbToNorm(smoothHold_[ch]);
        if (holdN > 0.02) {
            const double hx = tr.left() + tr.width() * holdN;
            p.setPen(QPen(QColor("#FFFFFF"), 1.2));
            p.drawLine(QPointF(hx, tr.top() - 1.0), QPointF(hx, tr.bottom() + 1.0));
        }

        p.setPen(Qt::NoPen);
        p.setBrush(target_.clipped[ch] ? QColor("#D9383A") : QColor(255, 255, 255, 24));
        p.drawEllipse(QPointF(tr.right() + 9.0, tr.center().y()), 2.8, 2.8);
    }

    p.setFont(makeMonoFont(9, false));
    p.setPen(QColor(255, 255, 255, 95));
    p.drawText(QRectF(pad, vuTop + 21.0, width() - pad * 2.0, 12.0), Qt::AlignLeft | Qt::AlignVCenter,
               QString("GR  C %1   L %2   AGC %3 dB")
                   .arg(target_.compGrDb, 0, 'f', 1)
                   .arg(target_.limiterGrDb, 0, 'f', 1)
                   .arg(target_.agcGainDb, 0, 'f', 1));

    p.restore();

    // Subtle outer hairline bezel
    p.setPen(QPen(pal.hairline, 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawPath(clip);
}

} // namespace harmonious::ui
