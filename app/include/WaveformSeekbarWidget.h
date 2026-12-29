#pragma once

#include "Motion.h"
#include "Theme.h"

#include <QPixmap>
#include <QWidget>

#include <cstdint>
#include <vector>

namespace harmonious::ui {

// HiDPI pixmap-cached waveform scrubber with smooth playhead & floating hover timestamp pill.
class WaveformSeekbarWidget : public QWidget {
    Q_OBJECT
public:
    explicit WaveformSeekbarWidget(QWidget* parent = nullptr);

    void setWaveform(const std::vector<uint8_t>& peaks, const std::vector<uint8_t>& rms);
    void clearWaveform();
    void setPosition(double posSec, double durSec);
    void setBitPerfectStyle(bool on);
    void setAbLoop(bool active, double aSec, double bSec);
    void setBookmarkTimes(const std::vector<double>& timesSec);

signals:
    void seekRequested(double seconds);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    double xToFraction(double x) const;
    void rebuildCache();
    void animateHover();

    std::vector<uint8_t> peaks_;
    std::vector<uint8_t> rms_;
    double posSec_ = 0.0;
    double durSec_ = 0.0;
    double hoverFrac_ = -1.0;
    bool dragging_ = false;
    bool bitPerfect_ = false;
    bool abActive_ = false;
    double abA_ = 0.0;
    double abB_ = 0.0;
    std::vector<double> bookmarkTimes_;

    QPixmap unplayedCache_;
    QPixmap playedCache_;
    QSize cachedSize_;
    double cachedDpr_ = 0.0;
    ThemeMode cachedTheme_ = ThemeMode::ObsidianStudio;
    bool cachedBp_ = false;
    bool cacheDirty_ = true;

    SpringValue hoverOpacity_{0.0, SpringParams::Snappy()};
    uint64_t animSub_ = 0;
};

} // namespace harmonious::ui
