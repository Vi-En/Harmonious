#include "SpectrumMeterWidget.h"
#include "Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace harmonious::ui {

namespace {
constexpr float kFloorDb = -120.0f;
constexpr int kGramRows = 80;

QRgb spectrogramColor(double norm) {
    const double t = std::clamp(norm, 0.0, 1.0);
    // Matte Braun Obsidian -> Slate -> Vermilion -> Warm White thermal ramp (zero neon rainbow)
    if (t < 0.35) {
        const double u = t / 0.35;
        return qRgb(static_cast<int>(9 + u * 38),
                    static_cast<int>(10 + u * 44),
                    static_cast<int>(13 + u * 54));
    }
    if (t < 0.72) {
        const double u = (t - 0.35) / 0.37;
        return qRgb(static_cast<int>(47 + u * 185),
                    static_cast<int>(54 + u * 26),
                    static_cast<int>(67 - u * 41));
    }
    const double u = (t - 0.72) / 0.28;
    return qRgb(static_cast<int>(232 + u * 23),
                static_cast<int>(80 + u * 168),
                static_cast<int>(26 + u * 212));
}
} // namespace

SpectrumMeterWidget::SpectrumMeterWidget(QWidget* parent)
    : QWidget(parent) {
    setMinimumHeight(148);
    setCursor(Qt::PointingHandCursor);
    setToolTip("Studio Instrument Display — SPEC / SCOPE / PHASE / LUFS / GRAM; click meter to clear clip hold");
    smoothSpec_.fill(kFloorDb);
    peakSpec_.fill(kFloorDb);
    peakVel_.fill(0.0f);
    gramImg_ = QImage(static_cast<int>(kSpectrumBins), kGramRows, QImage::Format_RGB32);
    gramImg_.fill(qRgb(9, 10, 13));
}

void SpectrumMeterWidget::setSnapshot(const MeterSnapshot& snap) {
    target_ = snap;
    if (MotionClock::instantMode()) {
        for (size_t i = 0; i < kSpectrumBins; ++i) {
            smoothSpec_[i] = snap.spectrumDb[i];
            peakSpec_[i] = std::max(kFloorDb, snap.spectrumDb[i] + 1.5f);
            peakVel_[i] = 0.0f;
        }
        for (int ch = 0; ch < 2; ++ch) {
            smoothPeak_[ch] = snap.peakDb[ch];
            smoothRms_[ch] = snap.rmsDb[ch];
            smoothHold_[ch] = snap.peakHoldDb[ch];
        }
        smoothCorr_ = snap.stereoCorrelation;
        pushSpectrogramRow();
        update();
        return;
    }
    pushSpectrogramRow();
    startBallistics();
}

void SpectrumMeterWidget::decayToSilence() {
    MeterSnapshot quiet;
    quiet.lufsIntegrated = target_.lufsIntegrated;
    quiet.lufsRange = target_.lufsRange;
    quiet.sampleRate = target_.sampleRate;
    target_ = quiet;
    if (MotionClock::instantMode()) {
        if (animSub_ != 0) {
            MotionClock::instance().unsubscribe(animSub_);
            animSub_ = 0;
        }
        smoothSpec_.fill(kFloorDb);
        peakSpec_.fill(kFloorDb);
        peakVel_.fill(0.0f);
        smoothPeak_.fill(kFloorDb);
        smoothRms_.fill(kFloorDb);
        smoothHold_.fill(kFloorDb);
        smoothCorr_ = 0.0f;
        update();
        return;
    }
    startBallistics();
}

void SpectrumMeterWidget::pushSpectrogramRow() {
    if (gramImg_.isNull() || gramImg_.height() < 2) return;
    const int bpl = gramImg_.bytesPerLine();
    // O(1) scanline scroll down by 1 row
    for (int y = gramImg_.height() - 1; y > 0; --y) {
        std::memcpy(gramImg_.scanLine(y), gramImg_.constScanLine(y - 1), static_cast<size_t>(bpl));
    }
    auto* top = reinterpret_cast<QRgb*>(gramImg_.scanLine(0));
    for (size_t i = 0; i < kSpectrumBins; ++i) {
        const double tilt = pinkTilt_ ? (static_cast<double>(i) / static_cast<double>(kSpectrumBins - 1)) * 18.0 - 9.0 : 0.0;
        const double norm = (static_cast<double>(target_.spectrumDb[i]) + tilt + 92.0) / 92.0;
        top[i] = spectrogramColor(norm);
    }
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
    const double avail = std::max(180.0, width() - 18.0);
    const double w = std::clamp((avail - 40.0) / 5.0, 32.0, 42.0);
    const double h = 16.0;
    const double gap = 2.0;
    const double totalW = w * 5 + gap * 4;
    const double x0 = width() - 9.0 - totalW;
    return QRectF(x0 + idx * (w + gap), 7.0, w, h);
}

QRectF SpectrumMeterWidget::tiltToggleRect() const {
    return QRectF(9.0, 7.0, 32.0, 16.0);
}

void SpectrumMeterWidget::startBallistics() {
    if (animSub_ != 0) return;
    animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        const float atk = static_cast<float>(1.0 - std::exp(-dt / 0.012));
        const float rel = static_cast<float>(1.0 - std::exp(-dt / 0.160));
        const float corrAlpha = static_cast<float>(1.0 - std::exp(-dt / 0.300)); // 300 ms correlation ballistics
        bool moving = pillX_.step(dt);

        for (size_t i = 0; i < kSpectrumBins; ++i) {
            const float tv = std::clamp(target_.spectrumDb[i], kFloorDb, 12.0f);
            const float k = (tv > smoothSpec_[i]) ? atk : rel;
            smoothSpec_[i] += (tv - smoothSpec_[i]) * k;
            if (tv <= kFloorDb + 0.1f && smoothSpec_[i] <= kFloorDb + 0.5f) {
                smoothSpec_[i] = kFloorDb;
            } else if (std::abs(tv - smoothSpec_[i]) > 0.25f) {
                moving = true;
            }

            if (smoothSpec_[i] >= peakSpec_[i]) {
                peakSpec_[i] = smoothSpec_[i];
                peakVel_[i] = 0.0f;
            } else {
                peakVel_[i] += static_cast<float>(62.0 * dt);
                peakSpec_[i] = std::max(kFloorDb, peakSpec_[i] - peakVel_[i] * static_cast<float>(dt));
                if (peakSpec_[i] <= kFloorDb + 0.1f) {
                    peakSpec_[i] = kFloorDb;
                    peakVel_[i] = 0.0f;
                } else if (peakSpec_[i] > smoothSpec_[i] + 0.5f) {
                    moving = true;
                }
            }
        }

        for (int ch = 0; ch < 2; ++ch) {
            const float pk = std::clamp(target_.peakDb[ch], kFloorDb, 12.0f);
            smoothPeak_[ch] += (pk - smoothPeak_[ch]) * (pk > smoothPeak_[ch] ? atk : rel);
            if (pk <= kFloorDb + 0.1f && smoothPeak_[ch] <= kFloorDb + 0.5f) smoothPeak_[ch] = kFloorDb;
            else if (std::abs(pk - smoothPeak_[ch]) > 0.20f) moving = true;

            const float rm = std::clamp(target_.rmsDb[ch], kFloorDb, 12.0f);
            smoothRms_[ch] += (rm - smoothRms_[ch]) * (rm > smoothRms_[ch] ? atk : rel);
            if (rm <= kFloorDb + 0.1f && smoothRms_[ch] <= kFloorDb + 0.5f) smoothRms_[ch] = kFloorDb;

            const float hd = std::clamp(target_.peakHoldDb[ch], kFloorDb, 12.0f);
            smoothHold_[ch] += (hd - smoothHold_[ch]) * (hd > smoothHold_[ch] ? 0.6f : static_cast<float>(1.0 - std::exp(-dt / 0.25)));
            if (hd <= kFloorDb + 0.1f && smoothHold_[ch] <= kFloorDb + 0.5f) smoothHold_[ch] = kFloorDb;
        }

        smoothCorr_ += (target_.stereoCorrelation - smoothCorr_) * corrAlpha;
        if (std::abs(target_.stereoCorrelation - smoothCorr_) > 0.008f) moving = true;

        update();
        if (!moving) animSub_ = 0;
        return moving;
    });
}

void SpectrumMeterWidget::mousePressEvent(QMouseEvent* event) {
    if (mode_ == Spectrum && tiltToggleRect().contains(event->position())) {
        pinkTilt_ = !pinkTilt_;
        update();
        return;
    }
    for (int i = 0; i < 5; ++i) {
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

    p.save();
    p.setClipPath(clip);
    p.fillRect(rect(), pal.oledBg);

    if (!initialized_) {
        pillX_.snap(modePillRect(static_cast<int>(mode_)).left());
        initialized_ = true;
    }

    // Left micro badge / +3dB RTA tilt toggle in SPEC mode
    if (mode_ == Spectrum) {
        const QRectF tr = tiltToggleRect();
        p.setPen(Qt::NoPen);
        p.setBrush(pinkTilt_ ? QColor(232, 80, 26, 48) : QColor(255, 255, 255, 14));
        p.drawRoundedRect(tr, 3.5, 3.5);
        p.setFont(makeMonoFont(8, true));
        p.setPen(pinkTilt_ ? QColor("#F2622E") : QColor(255, 255, 255, 125));
        p.drawText(tr, Qt::AlignCenter, pinkTilt_ ? "+3dB" : "FLAT");
    } else {
        p.setFont(makeMonoFont(8, true));
        p.setPen(QColor(255, 255, 255, 115));
        const char* hdr = (mode_ == Scope) ? "TRIG" : (mode_ == Phase) ? "X-Y" : (mode_ == Lufs) ? "R128" : "SPEC";
        p.drawText(QRectF(10, 7, 42, 16), Qt::AlignVCenter | Qt::AlignLeft, hdr);
    }

    // Switcher trough (5 compact pills)
    const QRectF r0 = modePillRect(0);
    const QRectF r4 = modePillRect(4);
    const QRectF trough(r0.left() - 2, r0.top() - 1, (r4.right() - r0.left()) + 4, r0.height() + 2);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 255, 255, 12));
    p.drawRoundedRect(trough, 4.5, 4.5);

    const QRectF activePill(pillX_.value(), r0.top(), r0.width(), r0.height());
    p.setBrush(QColor(255, 255, 255, 36));
    p.drawRoundedRect(activePill, 3.5, 3.5);

    p.setFont(makeMonoFont(7, true));
    const char* pills[5] = {"SPEC", "SCOPE", "PHASE", "LUFS", "GRAM"};
    for (int i = 0; i < 5; ++i) {
        const bool act = (static_cast<int>(mode_) == i);
        p.setPen(act ? QColor(255, 255, 255, 238) : QColor(255, 255, 255, 108));
        p.drawText(modePillRect(i), Qt::AlignCenter, pills[i]);
    }

    const double pad = 10.0;
    const double headerH = 29.0;
    const double vuH = 38.0;
    const QRectF plot(pad, headerH, width() - pad * 2.0, std::max(44.0, height() - headerH - vuH - 6.0));

    // Graticule
    p.setPen(QPen(QColor(255, 255, 255, 13), 1.0));
    for (int g = 1; g < 4; ++g) {
        const double y = plot.top() + plot.height() * g / 4.0;
        p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
    }

    if (mode_ == Spectrum) {
        const double step = plot.width() / static_cast<double>(kSpectrumBins);
        const double barW = std::max(1.0, step - 1.0);
        for (size_t i = 0; i < kSpectrumBins; ++i) {
            const double tilt = pinkTilt_ ? (static_cast<double>(i) / static_cast<double>(kSpectrumBins - 1)) * 18.0 - 9.0 : 0.0;
            const double norm = std::clamp((static_cast<double>(smoothSpec_[i]) + tilt + 86.0) / 86.0, 0.0, 1.0);
            const double h = norm * plot.height();
            const double x = plot.left() + static_cast<double>(i) * step;
            const double y = plot.bottom() - h;

            QColor c = QColor(220, 226, 235, 182);
            if (norm > 0.90) c = QColor("#D9383A");
            else if (norm > 0.78) c = QColor("#E8501A");
            if (h > 0.5) p.fillRect(QRectF(x, y, barW, h), c);

            const double pNorm = std::clamp((static_cast<double>(peakSpec_[i]) + tilt + 86.0) / 86.0, 0.0, 1.0);
            if (pNorm > 0.025) {
                const double py = plot.bottom() - pNorm * plot.height();
                p.fillRect(QRectF(x, py - 1.0, barW, 1.2), QColor(255, 255, 255, 125));
            }
        }
    } else if (mode_ == Scope) {
        const double midY = plot.center().y();
        const double amp = plot.height() * 0.44;
        p.setPen(QPen(QColor(255, 255, 255, 22), 1.0));
        p.drawLine(QPointF(plot.left(), midY), QPointF(plot.right(), midY));

        // Rising zero-crossing trigger stabilization on L channel
        size_t trig = 0;
        for (size_t i = 1; i < kScopeSamples / 2; ++i) {
            if (target_.scopeL[i - 1] <= 0.0f && target_.scopeL[i] > 0.0f) {
                trig = i;
                break;
            }
        }
        const size_t drawN = kScopeSamples - trig;

        auto drawTrace = [&](const std::array<float, kScopeSamples>& buf, const QColor& col) {
            QPainterPath path;
            for (size_t i = 0; i < drawN; ++i) {
                const double x = plot.left() + (static_cast<double>(i) / std::max<size_t>(1, drawN - 1)) * plot.width();
                const double y = midY - std::clamp(static_cast<double>(buf[trig + i]), -1.0, 1.0) * amp;
                if (i == 0) path.moveTo(x, y);
                else path.lineTo(x, y);
            }
            p.setPen(QPen(col, 1.35));
            p.drawPath(path);
        };
        drawTrace(target_.scopeL, QColor(235, 238, 245, 215));
        drawTrace(target_.scopeR, QColor("#E8501A"));
    } else if (mode_ == Phase) {
        const double side = std::min(plot.width() - 32.0, plot.height() - 14.0);
        const QPointF ctr(plot.center().x(), plot.top() + side * 0.5 + 1.0);
        p.setPen(QPen(QColor(255, 255, 255, 24), 1.0));
        p.drawEllipse(ctr, side * 0.48, side * 0.48);
        p.drawLine(QPointF(ctr.x() - side * 0.48, ctr.y()), QPointF(ctr.x() + side * 0.48, ctr.y()));
        p.drawLine(QPointF(ctr.x(), ctr.y() - side * 0.48), QPointF(ctr.x(), ctr.y() + side * 0.48));

        QPainterPath lissajous;
        for (size_t i = 0; i < kScopeSamples; ++i) {
            const double l = std::clamp(static_cast<double>(target_.scopeL[i]), -1.0, 1.0);
            const double r = std::clamp(static_cast<double>(target_.scopeR[i]), -1.0, 1.0);
            const double x = ctr.x() + (r - l) * 0.707 * side * 0.44;
            const double y = ctr.y() - (l + r) * 0.707 * side * 0.44;
            if (i == 0) lissajous.moveTo(x, y);
            else lissajous.lineTo(x, y);
        }
        p.setPen(QPen(QColor(230, 235, 242, 110), 1.0));
        p.drawPath(lissajous);

        const QRectF cBar(plot.left() + 14, plot.bottom() - 6, plot.width() - 28, 3);
        p.fillRect(cBar, QColor(255, 255, 255, 20));
        const double midX = cBar.center().x();
        const double corr = std::clamp(static_cast<double>(smoothCorr_), -1.0, 1.0);
        const QColor cCol = (corr < 0.0) ? QColor("#D9383A") : QColor(230, 235, 242, 215);
        p.fillRect(QRectF(std::min(midX, midX + corr * cBar.width() * 0.5), cBar.top(),
                          std::abs(corr) * cBar.width() * 0.5, cBar.height()), cCol);
    } else if (mode_ == Lufs) {
        const auto fmtLu = [](float v) {
            return (v <= -69.5f) ? QStringLiteral("-∞") : QString::number(v, 'f', 1);
        };
        const double colW = plot.width() / 3.0;
        const struct { const char* lbl; QString val; } items[3] = {
            {"MOM", fmtLu(target_.lufsMomentary)},
            {"SHT", fmtLu(target_.lufsShortTerm)},
            {"INT", fmtLu(target_.lufsIntegrated)}
        };
        for (int i = 0; i < 3; ++i) {
            const QRectF cell(plot.left() + i * colW, plot.top() + 2.0, colW, 38.0);
            p.setFont(makeMonoFont(8, true));
            p.setPen(QColor(255, 255, 255, 115));
            p.drawText(cell.adjusted(0, 0, 0, -22), Qt::AlignCenter, items[i].lbl);
            p.setFont(makeMonoFont(13, true));
            p.setPen(i == 2 ? QColor("#E8501A") : QColor(238, 240, 244));
            p.drawText(cell.adjusted(0, 14, 0, 0), Qt::AlignCenter, items[i].val);
        }
        // Momentary loudness bar (-48 .. 0 LUFS)
        const QRectF lBar(plot.left() + 4, plot.bottom() - 24, plot.width() - 8, 5);
        p.fillRect(lBar, QColor(255, 255, 255, 18));
        const double norm = std::clamp((static_cast<double>(target_.lufsMomentary) + 48.0) / 48.0, 0.0, 1.0);
        p.fillRect(QRectF(lBar.left(), lBar.top(), lBar.width() * norm, lBar.height()),
                   target_.lufsMomentary > -9.0f ? QColor("#E8501A") : QColor(220, 226, 235, 200));

        p.setFont(makeMonoFont(9, false));
        p.setPen(QColor(255, 255, 255, 145));
        const QString tpStr = (target_.truePeakDbtp <= -119.0f) ? QStringLiteral("-∞")
            : QString("%1 dBTP").arg(target_.truePeakDbtp, 0, 'f', 1);
        p.drawText(QRectF(plot.left() + 4, plot.bottom() - 16, plot.width() - 8, 14),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   QString("LRA %1 LU   ·   TP %2").arg(target_.lufsRange, 0, 'f', 1).arg(tpStr));
    } else {
        // GRAM scrolling waterfall spectrogram
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(plot, gramImg_);
        p.setFont(makeMonoFont(7, false));
        p.setPen(QColor(255, 255, 255, 140));
        p.drawText(plot.adjusted(4, 2, -4, -2), Qt::AlignBottom | Qt::AlignLeft, "20 Hz");
        p.drawText(plot.adjusted(4, 2, -4, -2), Qt::AlignBottom | Qt::AlignRight, "20 kHz");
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

    p.setPen(QPen(pal.hairline, 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawPath(clip);
}

} // namespace harmonious::ui
