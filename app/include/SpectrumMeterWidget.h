#pragma once

#include "Motion.h"
#include "harmonious/core/MeterSnapshot.h"

#include <QWidget>
#include <array>

namespace harmonious::ui {

// Monochrome phosphor studio instrument display: SPEC | SCOPE | PHASE + L/R VU + GR.
class SpectrumMeterWidget : public QWidget {
    Q_OBJECT
public:
    enum Mode { Spectrum = 0, Scope = 1, Phase = 2 };

    explicit SpectrumMeterWidget(QWidget* parent = nullptr);
    void setSnapshot(const MeterSnapshot& snap);
    void setDisplayMode(Mode mode);
    Mode displayMode() const { return mode_; }

signals:
    void clipResetRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    QRectF modePillRect(int idx) const;
    void startBallistics();

    MeterSnapshot target_;
    std::array<float, kSpectrumBins> smoothSpec_{};
    std::array<float, kSpectrumBins> peakSpec_{};
    std::array<float, kSpectrumBins> peakVel_{};
    std::array<float, 2> smoothPeak_{{-90.0f, -90.0f}};
    std::array<float, 2> smoothRms_{{-90.0f, -90.0f}};
    std::array<float, 2> smoothHold_{{-90.0f, -90.0f}};

    Mode mode_ = Spectrum;
    SpringValue pillX_{0.0, SpringParams::Snappy()};
    uint64_t animSub_ = 0;
    bool initialized_ = false;
};

} // namespace harmonious::ui
