#pragma once

#include "Motion.h"
#include "harmonious/engine/PlaybackEngine.h"
#include "harmonious/library/LyricsParser.h"
#include "harmonious/library/TrackMetadata.h"

#include <QLabel>
#include <QListWidget>
#include <QPixmap>
#include <QStackedWidget>
#include <QWidget>
#include <vector>

namespace harmonious::ui {

class IconButton;
class LargeArtworkWidget;
class LyricsWidget;
class SegmentedSwitchWidget;
class TrackHeroDisplayWidget;

// Dedicated Main Player listening stage (Braun × Apple Studio editorial clarity + 60 FPS spring motion).
class NowPlayingWidget : public QWidget {
    Q_OBJECT
public:
    explicit NowPlayingWidget(QWidget* parent = nullptr);

    void setTrack(const TrackRecord& track, const QPixmap& cover);
    void setArtwork(const QPixmap& cover);
    void setPlaybackMeta(bool bitPerfect, const StreamFormat& outFmt, bool hwVolume);
    void setPlayingState(PlaybackState state);
    void setLyrics(const LyricsDocument& doc, const QString& trackTitle);
    void updateLyricPosition(double posSec);
    void setTrackAnalysis(double bpm, int musicalKey);
    void setUpNext(const std::vector<TrackRecord>& queue, int currentIndex);
    void setRightPanelMode(int mode); // 0=Lyrics, 1=Details
    void setFavorite(bool fav);
    void setFetchStatus(const QString& status);
    void refreshTheme();

signals:
    void favoriteClicked();
    void bookmarkClicked();
    void editTagsClicked();
    void fetchLyricsRequested();
    void fetchArtworkRequested();
    void fetchMetadataRequested();
    void openInMashupRequested(const harmonious::TrackRecord& track, bool asVocals);
    void signalPathRequested();
    void expandLyricsRequested();
    void jumpToQueueIndexRequested(int queueIndex);
    void seekRequested(double seconds);

private:
    void refreshDetailsPanel();

    LargeArtworkWidget* artWidget_ = nullptr;
    TrackHeroDisplayWidget* heroWidget_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    IconButton* favBtn_ = nullptr;
    SegmentedSwitchWidget* rightSwitch_ = nullptr;
    QStackedWidget* rightStack_ = nullptr;
    LyricsWidget* lyricsWidget_ = nullptr;
    QWidget* emptyLyricsBar_ = nullptr;

    // Details & Up Next panel (rightStack_ page 1)
    QLabel* specFormatLabel_ = nullptr;
    QLabel* specLoudnessLabel_ = nullptr;
    QLabel* specAnalysisLabel_ = nullptr;
    QLabel* specPathLabel_ = nullptr;
    QListWidget* upNextList_ = nullptr;

    TrackRecord currentTrack_;
    PlaybackState playState_ = PlaybackState::Stopped;
    bool bitPerfect_ = false;
    StreamFormat outFmt_{};
    bool hwVolume_ = false;
    double trackBpm_ = 0.0;
    int trackKey_ = -1;
};

} // namespace harmonious::ui
