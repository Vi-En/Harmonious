#pragma once

#include "harmonious/core/MeterSnapshot.h"
#include "harmonious/library/LyricsParser.h"
#include "harmonious/library/TrackMetadata.h"

#include <QComboBox>
#include <QLabel>
#include <QListWidget>
#include <QPixmap>
#include <QPushButton>
#include <QWidget>

#include <vector>

namespace harmonious::ui {

class AnimatedStackWidget;
class IconButton;
class LyricsWidget;
class SegmentedSwitchWidget;
class SpectrumMeterWidget;

class QueuePanelWidget : public QWidget {
    Q_OBJECT
public:
    explicit QueuePanelWidget(QWidget* parent = nullptr);

    void setNowPlaying(const TrackRecord& track, const QPixmap& cover);
    void setQueue(const std::vector<TrackRecord>& tracks, int currentIndex);
    void setMeterSnapshot(const MeterSnapshot& snap);
    void decayMetersToSilence();
    void setScopeDisplayMode(int mode);
    void setLyrics(const LyricsDocument& doc, const QString& trackTitle = "");
    void updateLyricPosition(double posSec);
    void setAutoMixState(bool enabled, int style, double durSec);
    void setAutoMixStatus(const QString& text, bool active = false);
    void refreshTheme();

signals:
    void queueItemActivated(int index);
    void moveItemUp(int index);
    void moveItemDown(int index);
    void removeItem(int index);
    void clearQueueRequested();
    void saveAsPlaylistRequested();
    void clipResetRequested();
    void seekRequested(double seconds);
    void favoriteClicked();
    void bookmarkClicked();
    void editTagsClicked();
    void expandLyricsRequested();
    void tracksDroppedToQueue(const QStringList& keys);
    void autoMixConfigChanged(bool enabled, int style, double durSec);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QLabel* titleLabel_ = nullptr;
    QLabel* techLabel_ = nullptr;
    IconButton* favBtn_ = nullptr;
    SegmentedSwitchWidget* tabSwitch_ = nullptr;
    AnimatedStackWidget* tabStack_ = nullptr;
    SpectrumMeterWidget* meterWidget_ = nullptr;
    SpectrumMeterWidget* scopeBigWidget_ = nullptr;
    QListWidget* queueList_ = nullptr;
    QPushButton* autoMixBtn_ = nullptr;
    QComboBox* autoMixStyleCombo_ = nullptr;
    QComboBox* autoMixDurCombo_ = nullptr;
    QLabel* autoMixStatusLabel_ = nullptr;
    bool updatingAutoMix_ = false;
    LyricsWidget* lyricsWidget_ = nullptr;
    QLabel* phaseMetaLabel_ = nullptr;
};

} // namespace harmonious::ui
