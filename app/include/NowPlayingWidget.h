#pragma once

#include "Motion.h"
#include "harmonious/engine/PlaybackEngine.h"
#include "harmonious/library/LyricsParser.h"
#include "harmonious/library/TrackMetadata.h"

#include <QLabel>
#include <QPixmap>
#include <QWidget>

namespace harmonious::ui {

class IconButton;
class LargeArtworkWidget;
class LyricsWidget;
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
    void seekRequested(double seconds);

private:
    void setLyricsExpanded(bool expanded);

    LargeArtworkWidget* artWidget_ = nullptr;
    TrackHeroDisplayWidget* heroWidget_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    IconButton* favBtn_ = nullptr;
    IconButton* lyricsToggleBtn_ = nullptr;
    QWidget* lyricsContainer_ = nullptr;
    LyricsWidget* lyricsWidget_ = nullptr;
    QWidget* lyricsDivider_ = nullptr;

    SpringValue lyricsReveal_{1.0, SpringParams::Fluid()};
    uint64_t lyricsAnimSub_ = 0;

    TrackRecord currentTrack_;
    PlaybackState playState_ = PlaybackState::Stopped;
    bool bitPerfect_ = false;
    StreamFormat outFmt_{};
    bool hwVolume_ = false;
    bool lyricsOpen_ = true;
};

} // namespace harmonious::ui
