#pragma once

#include "Motion.h"
#include "harmonious/core/MeterSnapshot.h"

#include <QImage>
#include <QWidget>
#include <array>

namespace harmonious::ui {

// Monochrome phosphor 5-mode studio instrument display: SPEC | SCOPE | PHASE | LUFS | GRAM + L/R VU + GR.
class SpectrumMeterWidget : public QWidget {
    Q_OBJECT
public:
    enum Mode { Spectrum = 0, Scope = 1, Phase = 2, Lufs = 3, Spectrogram = 4 };

    explicit SpectrumMeterWidget(QWidget* parent = nullptr);
    void setSnapshot(const MeterSnapshot& snap);
    void decayToSilence();
    void setDisplayMode(Mode mode);
    Mode displayMode() const { return mode_; }
    bool pinkTiltEnabled() const { return pinkTilt_; }

signals:
    void clipResetRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    QRectF modePillRect(int idx) const;
    QRectF tiltToggleRect() const;
    void pushSpectrogramRow();
    void startBallistics();

    MeterSnapshot target_;
    std::array<float, kSpectrumBins> smoothSpec_{};
    std::array<float, kSpectrumBins> peakSpec_{};
    std::array<float, kSpectrumBins> peakVel_{};
    std::array<float, 2> smoothPeak_{{-120.0f, -120.0f}};
    std::array<float, 2> smoothRms_{{-120.0f, -120.0f}};
    std::array<float, 2> smoothHold_{{-120.0f, -120.0f}};
    float smoothCorr_ = 0.0f;
    bool pinkTilt_ = false;
    QImage gramImg_;

    Mode mode_ = Spectrum;
    SpringValue pillX_{0.0, SpringParams::Snappy()};
    uint64_t animSub_ = 0;
    bool initialized_ = false;
};

} // namespace harmonious::ui
