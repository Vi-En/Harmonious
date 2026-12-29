#pragma once

#include "Motion.h"
#include "Theme.h"
#include "harmonious/core/MeterSnapshot.h"
#include "harmonious/dsp/DspConfig.h"
#include "harmonious/dsp/ParametricEq.h"

#include <QPixmap>
#include <QWidget>

namespace harmonious::ui {

// Precision EQ response canvas with cached grid, rounded clip, monochrome FFT, & live cursor HUD.
class EqCurveWidget : public QWidget {
    Q_OBJECT
public:
    explicit EqCurveWidget(QWidget* parent = nullptr);

    void setEqConfig(const ParametricEqConfig& cfg, uint32_t sampleRate = 48000);
    void setSelectedBand(int index);
    void setSpectrum(const std::array<float, kSpectrumBins>& binsDb);

    int selectedBand() const { return selectedBand_; }

signals:
    void eqChanged(const harmonious::ParametricEqConfig& cfg);
    void bandSelected(int index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    QRectF plotRect() const;
    double freqToX(double freq) const;
    double xToFreq(double x) const;
    double dbToY(double db) const;
    double yToDb(double y) const;
    int hitTestHandle(const QPointF& pos) const;
    void rebuildGridCache();
    void rebuildCurveCache();
    void startAnim();

    ParametricEqConfig config_;
    ParametricEq eq_;
    uint32_t sampleRate_ = 48000;
    int selectedBand_ = -1;
    int hoverBand_ = -1;
    int dragBand_ = -1;
    QPointF mousePos_;

    std::array<float, kSpectrumBins> targetSpec_{};
    std::array<float, kSpectrumBins> smoothSpec_{};

    QPixmap gridCache_;
    QPixmap curveCache_;
    QSize cachedSize_;
    double cachedDpr_ = 0.0;
    ThemeMode cachedTheme_ = ThemeMode::ObsidianStudio;
    bool cacheDirty_ = true;
    bool curveCacheDirty_ = true;

    SpringValue hoverGlow_{0.0, SpringParams::Snappy()};
    uint64_t animSub_ = 0;
};

} // namespace harmonious::ui
