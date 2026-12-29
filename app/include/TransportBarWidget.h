#pragma once

#include "harmonious/engine/PlaybackEngine.h"
#include "harmonious/library/TrackMetadata.h"

#include <QLabel>
#include <QPixmap>
#include <QSlider>
#include <QWidget>

#include <cstdint>
#include <vector>

namespace harmonious::ui {

class IconButton;
class WaveformSeekbarWidget;
class ArtThumbWidget;
class SignalBadgeWidget;

class TransportBarWidget : public QWidget {
    Q_OBJECT
public:
    explicit TransportBarWidget(QWidget* parent = nullptr);

    void setTrackInfo(const TrackRecord& track, const QPixmap& cover);
    void setWaveform(const std::vector<uint8_t>& peaks, const std::vector<uint8_t>& rms);
    void clearWaveform();
    void setPlaybackState(PlaybackState st, double posSec, double durSec,
                          bool bitPerfect, const StreamFormat& outFmt);
    void setVolumeDb(double db, bool muted);
    void setShuffle(bool on);
    void setRepeatMode(int mode);
    void setAbLoopState(int stage, double aSec, double bSec); // 0=Off, 1=A set, 2=Active
    void setBookmarkTimes(const std::vector<double>& timesSec);
    void setDrawerOpen(bool open);

signals:
    void playPauseClicked();
    void prevClicked();
    void nextClicked();
    void shuffleToggled(bool on);
    void repeatClicked();
    void abLoopClicked();
    void seekRequested(double seconds);
    void volumeDbChanged(double db);
    void muteToggled(bool muted);
    void signalPathClicked();
    void queueToggleClicked();
    void coverClicked();

private:
    ArtThumbWidget* coverThumb_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QLabel* artistLabel_ = nullptr;
    SignalBadgeWidget* signalBadge_ = nullptr;

    IconButton* shuffleBtn_ = nullptr;
    IconButton* prevBtn_ = nullptr;
    IconButton* playBtn_ = nullptr;
    IconButton* nextBtn_ = nullptr;
    IconButton* repeatBtn_ = nullptr;
    QWidget* abPill_ = nullptr;

    QLabel* posLabel_ = nullptr;
    WaveformSeekbarWidget* waveformBar_ = nullptr;
    QLabel* durLabel_ = nullptr;

    IconButton* muteBtn_ = nullptr;
    QSlider* volSlider_ = nullptr;
    QLabel* volLabel_ = nullptr;
    IconButton* drawerBtn_ = nullptr;

    double durationSec_ = 0.0;
    double lastVolDb_ = 0.0;
    bool lastMuted_ = false;
    bool updatingVol_ = false;
    int lastRepeatMode_ = 0;
    PlaybackState lastState_ = PlaybackState::Stopped;
};

} // namespace harmonious::ui
