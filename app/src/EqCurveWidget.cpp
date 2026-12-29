#include "EqCurveWidget.h"

#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

namespace {
constexpr double kMinFreq = 20.0;
constexpr double kMaxFreq = 20000.0;
constexpr double kMinDb = -18.0;
constexpr double kMaxDb = 18.0;

QString formatHzShort(double f) {
    if (f >= 1000.0) return QString::number(f / 1000.0, 'f', f >= 10000.0 ? 1 : 2) + " kHz";
    return QString::number(f, 'f', f >= 100.0 ? 0 : 1) + " Hz";
}
} // namespace

EqCurveWidget::EqCurveWidget(QWidget* parent)
    : QWidget(parent) {
    setMinimumHeight(250);
    setMouseTracking(true);
    targetSpec_.fill(-120.0f);
    smoothSpec_.fill(-120.0f);
    eq_.configure(config_, sampleRate_, 2);
}

void EqCurveWidget::setEqConfig(const ParametricEqConfig& cfg, uint32_t sampleRate) {
    config_ = cfg;
    sampleRate_ = sampleRate > 0 ? sampleRate : 48000;
    if (selectedBand_ >= static_cast<int>(config_.bands.size())) {
        selectedBand_ = static_cast<int>(config_.bands.size()) - 1;
    }
    eq_.configure(config_, sampleRate_, 2);
    curveCacheDirty_ = true;
    update();
}

void EqCurveWidget::setSelectedBand(int index) {
    if (selectedBand_ != index) {
        selectedBand_ = index;
        curveCacheDirty_ = true;
        update();
    }
}

void EqCurveWidget::setSpectrum(const std::array<float, kSpectrumBins>& binsDb) {
    targetSpec_ = binsDb;
    if (MotionClock::instantMode()) {
        if (animSub_ != 0) {
            MotionClock::instance().unsubscribe(animSub_);
            animSub_ = 0;
        }
        smoothSpec_ = binsDb;
        update();
        return;
    }
    startAnim();
}

void EqCurveWidget::startAnim() {
    if (animSub_ != 0) return;
    animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        bool alive = hoverGlow_.step(dt);
        const float atk = static_cast<float>(1.0 - std::exp(-dt / 0.015));
        const float rel = static_cast<float>(1.0 - std::exp(-dt / 0.200));
        for (size_t i = 0; i < kSpectrumBins; ++i) {
            const float tv = targetSpec_[i];
            smoothSpec_[i] += (tv - smoothSpec_[i]) * (tv > smoothSpec_[i] ? atk : rel);
            if (std::abs(tv - smoothSpec_[i]) > 0.35f) alive = true;
            else smoothSpec_[i] = tv;
        }
        update();
        if (!alive) animSub_ = 0;
        return alive;
    });
}

void EqCurveWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    cacheDirty_ = true;
    curveCacheDirty_ = true;
}

QRectF EqCurveWidget::plotRect() const {
    return QRectF(42.0, 14.0, std::max(50.0, width() - 56.0), std::max(50.0, height() - 38.0));
}

double EqCurveWidget::freqToX(double freq) const {
    const QRectF r = plotRect();
    const double t = (std::log10(std::clamp(freq, kMinFreq, kMaxFreq)) - std::log10(kMinFreq))
                   / (std::log10(kMaxFreq) - std::log10(kMinFreq));
    return r.left() + t * r.width();
}

double EqCurveWidget::xToFreq(double x) const {
    const QRectF r = plotRect();
    const double t = std::clamp((x - r.left()) / std::max(1.0, r.width()), 0.0, 1.0);
    return std::pow(10.0, std::log10(kMinFreq) + t * (std::log10(kMaxFreq) - std::log10(kMinFreq)));
}

double EqCurveWidget::dbToY(double db) const {
    const QRectF r = plotRect();
    const double t = (std::clamp(db, kMinDb, kMaxDb) - kMaxDb) / (kMinDb - kMaxDb);
    return r.top() + t * r.height();
}

double EqCurveWidget::yToDb(double y) const {
    const QRectF r = plotRect();
    const double t = std::clamp((y - r.top()) / std::max(1.0, r.height()), 0.0, 1.0);
    return kMaxDb + t * (kMinDb - kMaxDb);
}

int EqCurveWidget::hitTestHandle(const QPointF& pos) const {
    int best = -1;
    double bestDist = 16.0;
    for (int i = 0; i < static_cast<int>(config_.bands.size()); ++i) {
        const auto& b = config_.bands[i];
        const QPointF hp(freqToX(b.freqHz), dbToY(b.gainDb));
        const double d = QLineF(pos, hp).length();
        if (d < bestDist) {
            bestDist = d;
            best = i;
        }
    }
    return best;
}

void EqCurveWidget::rebuildGridCache() {
    const double dpr = devicePixelRatioF();
    const QSize logical = size();
    if (logical.width() <= 4 || logical.height() <= 4) return;

    const QSize phys(std::max(1, static_cast<int>(std::ceil(logical.width() * dpr))),
                     std::max(1, static_cast<int>(std::ceil(logical.height() * dpr))));
    gridCache_ = QPixmap(phys);
    gridCache_.setDevicePixelRatio(dpr);
    gridCache_.fill(Qt::transparent);

    QPainter p(&gridCache_);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto& pal = themePalette();
    const QRectF outer = QRectF(0.5, 0.5, logical.width() - 1.0, logical.height() - 1.0);
    QPainterPath clip;
    clip.addRoundedRect(outer, 9.0, 9.0);
    p.setClipPath(clip);
    p.fillRect(QRectF(0, 0, logical.width(), logical.height()), pal.oledBg);

    const QRectF r = plotRect();
    p.setFont(makeMonoFont(9, false));

    const double freqs[] = {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
    for (double f : freqs) {
        const double x = freqToX(f);
        p.setPen(QPen(QColor(255, 255, 255, 16), 1.0));
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        p.setPen(QColor(255, 255, 255, 88));
        const QString txt = (f >= 1000) ? QString::number(f / 1000.0, 'g', 2) + "k" : QString::number(static_cast<int>(f));
        p.drawText(QRectF(x - 18, r.bottom() + 5, 36, 14), Qt::AlignCenter, txt);
    }

    for (int db = -18; db <= 18; db += 6) {
        const double y = dbToY(db);
        p.setPen(QPen(db == 0 ? QColor(255, 255, 255, 48) : QColor(255, 255, 255, 15), db == 0 ? 1.2 : 1.0));
        p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        p.setPen(QColor(255, 255, 255, 88));
        const QString txt = (db > 0 ? "+" : "") + QString::number(db);
        p.drawText(QRectF(2, y - 7, 32, 14), Qt::AlignRight | Qt::AlignVCenter, txt);
    }

    cachedSize_ = logical;
    cachedDpr_ = dpr;
    cachedTheme_ = currentTheme();
    cacheDirty_ = false;
    curveCacheDirty_ = true;
}

void EqCurveWidget::rebuildCurveCache() {
    const double dpr = devicePixelRatioF();
    const QSize logical = size();
    if (logical.width() <= 4 || logical.height() <= 4) return;

    const QSize phys(std::max(1, static_cast<int>(std::ceil(logical.width() * dpr))),
                     std::max(1, static_cast<int>(std::ceil(logical.height() * dpr))));
    curveCache_ = QPixmap(phys);
    curveCache_.setDevicePixelRatio(dpr);
    curveCache_.fill(Qt::transparent);

    QPainter p(&curveCache_);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto& pal = themePalette();
    const QRectF r = plotRect();
    const double y0 = dbToY(0.0);

    // Subtle Preamp headroom reference line (separate from filter transfer curve so nodes stay pinned!)
    if (std::abs(config_.preampDb) > 0.05) {
        const double py = dbToY(config_.preampDb);
        p.setPen(QPen(QColor(255, 255, 255, 72), 1.0, Qt::DotLine));
        p.drawLine(QPointF(r.left(), py), QPointF(r.right(), py));
        p.setFont(makeMonoFont(8, false));
        p.setPen(QColor(255, 255, 255, 110));
        const QString preTxt = QString("PREAMP %1%2 dB")
            .arg(config_.preampDb > 0 ? "+" : "")
            .arg(config_.preampDb, 0, 'f', 1);
        p.drawText(QRectF(r.left() + 6, py > r.top() + 14 ? py - 13 : py + 2, 140, 12),
                   Qt::AlignLeft | Qt::AlignVCenter, preTxt);
    }

    // Selected band dashed curve (filter transfer anchored at 0 dB)
    if (selectedBand_ >= 0 && selectedBand_ < static_cast<int>(config_.bands.size())) {
        QPainterPath bandPath;
        const int steps = std::max(160, static_cast<int>(r.width() * 0.5));
        for (int i = 0; i <= steps; ++i) {
            const double x = r.left() + (static_cast<double>(i) / steps) * r.width();
            const double f = xToFreq(x);
            const double db = eq_.bandMagnitudeDb(static_cast<size_t>(selectedBand_), f, sampleRate_);
            const double y = dbToY(db);
            if (i == 0) bandPath.moveTo(x, y);
            else bandPath.lineTo(x, y);
        }
        QColor selFill = pal.accent;
        selFill.setAlpha(22);
        QPainterPath bandFill = bandPath;
        bandFill.lineTo(r.right(), y0);
        bandFill.lineTo(r.left(), y0);
        bandFill.closeSubpath();
        p.fillPath(bandFill, selFill);
        QColor selStroke = pal.accent;
        selStroke.setAlpha(155);
        p.setPen(QPen(selStroke, 1.3, Qt::DashLine));
        p.drawPath(bandPath);
    }

    // Composite 64-bit EQ transfer curves (anchored at 0 dB — preamp never detaches nodes!)
    const int steps = std::max(200, static_cast<int>(r.width() * 0.6));
    if (eq_.hasDistinctChannelBands()) {
        // Distinct L / R channel curves
        QPainterPath pathL, pathR;
        for (int i = 0; i <= steps; ++i) {
            const double x = r.left() + (static_cast<double>(i) / steps) * r.width();
            const double f = xToFreq(x);
            const double yL = dbToY(eq_.compositeMagnitudeDbForChannel(f, sampleRate_, 0));
            const double yR = dbToY(eq_.compositeMagnitudeDbForChannel(f, sampleRate_, 1));
            if (i == 0) {
                pathL.moveTo(x, yL);
                pathR.moveTo(x, yR);
            } else {
                pathL.lineTo(x, yL);
                pathR.lineTo(x, yR);
            }
        }
        const QColor colL = config_.enabled ? pal.accent : QColor(255, 255, 255, 110);
        const QColor colR = config_.enabled ? QColor("#6BA3D6") : QColor(255, 255, 255, 80);
        p.setPen(QPen(colL, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(pathL);
        p.setPen(QPen(colR, 1.8, Qt::DashLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(pathR);
    } else {
        QPainterPath curvePath, fillPath;
        for (int i = 0; i <= steps; ++i) {
            const double x = r.left() + (static_cast<double>(i) / steps) * r.width();
            const double f = xToFreq(x);
            const double db = eq_.compositeMagnitudeDbForChannel(f, sampleRate_, 0);
            const double y = dbToY(db);
            if (i == 0) {
                curvePath.moveTo(x, y);
                fillPath.moveTo(x, y0);
                fillPath.lineTo(x, y);
            } else {
                curvePath.lineTo(x, y);
                fillPath.lineTo(x, y);
            }
        }
        fillPath.lineTo(r.right(), y0);
        fillPath.closeSubpath();

        const QColor curveCol = config_.enabled ? pal.accent : QColor(255, 255, 255, 110);
        QColor fillCol = curveCol;
        fillCol.setAlpha(config_.enabled ? 36 : 14);
        p.fillPath(fillPath, fillCol);
        p.setPen(QPen(curveCol, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(curvePath);
    }

    curveCacheDirty_ = false;
}

void EqCurveWidget::paintEvent(QPaintEvent*) {
    if (cacheDirty_ || cachedSize_ != size() || std::abs(cachedDpr_ - devicePixelRatioF()) > 0.01
        || cachedTheme_ != currentTheme()) {
        rebuildGridCache();
    }
    if (curveCacheDirty_) {
        rebuildCurveCache();
    }

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto& pal = themePalette();
    const QRectF outer = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath clip;
    clip.addRoundedRect(outer, 9.0, 9.0);

    p.save();
    p.setClipPath(clip);

    // 1. Static cached rounded background + log grid
    if (!gridCache_.isNull()) {
        p.drawPixmap(0, 0, gridCache_);
    }

    const QRectF r = plotRect();

    // 2. Monochrome subtle FFT backdrop (smooth ballistics, zero rainbow cyan!)
    QPainterPath specPath;
    QPainterPath specTrace;
    specPath.moveTo(r.left(), r.bottom());
    for (size_t i = 0; i < kSpectrumBins; ++i) {
        const double x = r.left() + (static_cast<double>(i) / (kSpectrumBins - 1)) * r.width();
        const double norm = std::clamp((static_cast<double>(smoothSpec_[i]) + 92.0) / 92.0, 0.0, 1.0);
        const double y = r.bottom() - norm * r.height() * 0.88;
        specPath.lineTo(x, y);
        if (i == 0) specTrace.moveTo(x, y);
        else specTrace.lineTo(x, y);
    }
    specPath.lineTo(r.right(), r.bottom());
    specPath.closeSubpath();

    QLinearGradient specGrad(0, r.top(), 0, r.bottom());
    specGrad.setColorAt(0.0, QColor(255, 255, 255, 28));
    specGrad.setColorAt(1.0, QColor(255, 255, 255, 3));
    p.fillPath(specPath, specGrad);
    p.setPen(QPen(QColor(255, 255, 255, 42), 1.0));
    p.drawPath(specTrace);

    // 3 & 4. Cached static selected-band + composite EQ transfer curve (zero biquad math per spectrum tick)
    if (!curveCache_.isNull()) {
        p.drawPixmap(0, 0, curveCache_);
    }

    // 5. Band nodes with spring hover halo & numbered selected pill
    p.setFont(makeMonoFont(9, true));
    for (int i = 0; i < static_cast<int>(config_.bands.size()); ++i) {
        const auto& b = config_.bands[i];
        const QPointF hp(freqToX(b.freqHz), dbToY(b.gainDb));
        const bool selected = (i == selectedBand_);
        const bool hovered = (i == hoverBand_ || i == dragBand_);
        const double glow = hovered ? hoverGlow_.value() : 0.0;

        if (selected || glow > 0.05) {
            QColor halo = b.enabled ? pal.accent : QColor(255, 255, 255, 90);
            halo.setAlphaF(selected ? (0.24 + 0.14 * glow) : (0.20 * glow));
            p.setPen(Qt::NoPen);
            p.setBrush(halo);
            const double hr = (selected ? 13.0 : 10.5) + glow * 2.5;
            p.drawEllipse(hp, hr, hr);
        }

        const double rad = selected ? 8.5 : (5.5 + glow * 1.4);
        const QColor nodeFill = !b.enabled ? QColor("#3B4250")
                              : selected   ? pal.accent
                                           : QColor("#D6DCE6");
        p.setPen(QPen(selected ? QColor("#FFFFFF") : pal.oledBg, selected ? 1.5 : 1.4));
        p.setBrush(nodeFill);
        p.drawEllipse(hp, rad, rad);

        if (selected) {
            p.setPen(QColor("#FFFFFF"));
            p.drawText(QRectF(hp.x() - 9, hp.y() - 9, 18, 18), Qt::AlignCenter, QString::number(i + 1));
        }
    }

    // Subtle bypassed label
    if (!config_.enabled) {
        p.setFont(makeMonoFont(9, true));
        p.setPen(QColor(255, 255, 255, 115));
        p.drawText(r.adjusted(8, 6, -8, -6), Qt::AlignTop | Qt::AlignRight, "BYPASSED");
    }

    // Live floating readout HUD pill while dragging a band
    if (dragBand_ >= 0 && dragBand_ < static_cast<int>(config_.bands.size())) {
        const auto& b = config_.bands[dragBand_];
        const QString hud = QString("%1  %2%3 dB  Q %4")
            .arg(formatHzShort(b.freqHz))
            .arg(b.gainDb > 0.005 ? "+" : "")
            .arg(b.gainDb, 0, 'f', 2)
            .arg(b.q, 0, 'f', 2);
        QFont hf = makeMonoFont(10, true);
        p.setFont(hf);
        const QFontMetrics fm(hf);
        const double pw = fm.horizontalAdvance(hud) + 16.0;
        const double ph = 22.0;
        const QPointF hp(freqToX(b.freqHz), dbToY(b.gainDb));
        const double px = std::clamp(hp.x() - pw * 0.5, r.left() + 6.0, r.right() - pw - 6.0);
        const double py = (hp.y() - ph - 16.0 >= r.top()) ? (hp.y() - ph - 16.0) : (hp.y() + 18.0);
        const QRectF pill(px, py, pw, ph);
        p.setPen(QPen(QColor(255, 255, 255, 42), 1.0));
        p.setBrush(QColor(18, 20, 26, 228));
        p.drawRoundedRect(pill, 5.0, 5.0);
        p.setPen(QColor("#EEF0F4"));
        p.drawText(pill, Qt::AlignCenter, hud);
    }

    p.restore();

    // Crisp outer rounded hairline border (integrates seamlessly with Ceramic Light!)
    p.setPen(QPen(pal.hairline, 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawPath(clip);
}

void EqCurveWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const int hit = hitTestHandle(event->position());
    if (hit >= 0) {
        selectedBand_ = hit;
        dragBand_ = hit;
        hoverBand_ = hit;
        emit bandSelected(hit);
        update();
    }
}

void EqCurveWidget::mouseMoveEvent(QMouseEvent* event) {
    mousePos_ = event->position();
    if (dragBand_ >= 0 && dragBand_ < static_cast<int>(config_.bands.size())) {
        auto& b = config_.bands[dragBand_];
        b.freqHz = std::round(xToFreq(event->position().x()) * 10.0) / 10.0;
        b.gainDb = std::round(yToDb(event->position().y()) * 20.0) / 20.0;
        eq_.configure(config_, sampleRate_, 2);
        curveCacheDirty_ = true;
        emit eqChanged(config_);
        update();
    } else {
        const int hit = hitTestHandle(event->position());
        if (hit != hoverBand_) {
            hoverBand_ = hit;
            hoverGlow_.setTarget(hit >= 0 ? 1.0 : 0.0);
            setCursor(hit >= 0 ? Qt::OpenHandCursor : Qt::CrossCursor);
            startAnim();
            update();
        }
    }
}

void EqCurveWidget::mouseReleaseEvent(QMouseEvent*) {
    if (dragBand_ >= 0) {
        dragBand_ = -1;
        update();
    }
}

void EqCurveWidget::leaveEvent(QEvent*) {
    if (hoverBand_ != -1 && dragBand_ < 0) {
        hoverBand_ = -1;
        hoverGlow_.setTarget(0.0);
        startAnim();
    }
}

void EqCurveWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    if (config_.bands.size() >= kMaxEqBands) return;
    EqBandConfig b;
    b.enabled = true;
    b.type = FilterType::Peaking;
    b.freqHz = std::round(xToFreq(event->position().x()));
    b.gainDb = std::round(yToDb(event->position().y()) * 10.0) / 10.0;
    b.q = 1.41;
    config_.bands.push_back(b);
    config_.enabled = true;
    selectedBand_ = static_cast<int>(config_.bands.size()) - 1;
    eq_.configure(config_, sampleRate_, 2);
    curveCacheDirty_ = true;
    emit bandSelected(selectedBand_);
    emit eqChanged(config_);
    update();
}

void EqCurveWidget::wheelEvent(QWheelEvent* event) {
    const int hit = hitTestHandle(event->position());
    const int idx = hit >= 0 ? hit : selectedBand_;
    if (idx < 0 || idx >= static_cast<int>(config_.bands.size())) return;
    const double delta = event->angleDelta().y() > 0 ? 1.12 : (1.0 / 1.12);
    config_.bands[idx].q = std::clamp(config_.bands[idx].q * delta, 0.05, 25.0);
    eq_.configure(config_, sampleRate_, 2);
    curveCacheDirty_ = true;
    emit eqChanged(config_);
    update();
    event->accept();
}

void EqCurveWidget::contextMenuEvent(QContextMenuEvent* event) {
    const int hit = hitTestHandle(event->pos());
    if (hit < 0) return;
    selectedBand_ = hit;
    emit bandSelected(hit);

    QMenu menu(this);
    auto* toggleAct = menu.addAction(config_.bands[hit].enabled ? "Disable Band" : "Enable Band");
    QMenu* typeMenu = menu.addMenu("Filter Type");
    QAction* typeActs[8];
    for (int t = 0; t < 8; ++t) {
        typeActs[t] = typeMenu->addAction(filterTypeName(static_cast<FilterType>(t)));
        typeActs[t]->setCheckable(true);
        typeActs[t]->setChecked(static_cast<int>(config_.bands[hit].type) == t);
    }
    menu.addSeparator();
    auto* delAct = menu.addAction("Delete Band");

    QAction* chosen = menu.exec(event->globalPos());
    if (!chosen) return;
    if (chosen == toggleAct) {
        config_.bands[hit].enabled = !config_.bands[hit].enabled;
    } else if (chosen == delAct) {
        config_.bands.erase(config_.bands.begin() + hit);
        selectedBand_ = std::min(selectedBand_, static_cast<int>(config_.bands.size()) - 1);
    } else {
        for (int t = 0; t < 8; ++t) {
            if (chosen == typeActs[t]) {
                config_.bands[hit].type = static_cast<FilterType>(t);
                break;
            }
        }
    }
    eq_.configure(config_, sampleRate_, 2);
    curveCacheDirty_ = true;
    emit eqChanged(config_);
    update();
}

} // namespace harmonious::ui
