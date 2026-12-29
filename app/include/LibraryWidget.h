#pragma once

#include "harmonious/library/LibraryDatabase.h"

#include <QFileSystemModel>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPixmap>
#include <QTableView>
#include <QTableWidget>
#include <QTreeView>
#include <QWidget>

#include <atomic>
#include <memory>
#include <vector>

namespace harmonious::ui {

class AnimatedStackWidget;
class IconButton;
class SegmentedSwitchWidget;
class TrackTableModel;

class LibraryWidget : public QWidget {
    Q_OBJECT
public:
    enum ViewMode {
        AllTracks = 0,
        Albums,
        Artists,
        Composers,
        Genres,
        Folders,
        Bookmarks,
        Playlists,
        Favorites
    };

    explicit LibraryWidget(LibraryDatabase* db, QWidget* parent = nullptr);
    ~LibraryWidget() override;

    void setViewMode(ViewMode mode);
    void refreshAll();
    void setRefreshing(bool refreshing);
    void focusSearch();
    void refreshTheme();
    void invalidateAlbumArtCache(const std::string& path = {});

signals:
    void playTracksRequested(const std::vector<harmonious::TrackRecord>& tracks, int startIndex);
    void playNextRequested(const harmonious::TrackRecord& track);
    void enqueueTracksRequested(const std::vector<harmonious::TrackRecord>& tracks);
    void openInMashupRequested(const harmonious::TrackRecord& track, bool asVocals);
    void editTagsRequested(const harmonious::TrackRecord& track);
    void editTagsBatchRequested(const std::vector<harmonious::TrackRecord>& tracks);
    void scanTrackLoudnessRequested(const harmonious::TrackRecord& track);
    void deleteTracksRequested(const std::vector<harmonious::TrackRecord>& tracks);
    void fetchLyricsRequested(const harmonious::TrackRecord& track);
    void fetchArtworkRequested(const harmonious::TrackRecord& track);
    void fetchMetadataRequested(const harmonious::TrackRecord& track);
    void bookmarkActivated(const std::string& segmentKey, double posSec);
    void addFolderRequested();
    void refreshLibraryRequested();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QTableView* makeTrackView(TrackTableModel** outModel);
    void attachTrackContextMenu(QTableView* view, TrackTableModel* model);
    void triggerDeleteSelected(QTableView* view, TrackTableModel* model);
    void refreshTracksView();
    void refreshAlbumsView();
    void loadAlbumThumbsAsync();
    void refreshArtistsView();
    void refreshComposersView();
    void refreshGenresView();
    void refreshFavoritesView();
    void refreshPlaylistsView();
    void refreshBookmarksView();

    LibraryDatabase* db_ = nullptr;
    SegmentedSwitchWidget* subTabs_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QLineEdit* searchEdit_ = nullptr;
    QLabel* countLabel_ = nullptr;
    IconButton* refreshBtn_ = nullptr;
    AnimatedStackWidget* stack_ = nullptr;

    QWidget* allTracksPage_ = nullptr;
    SegmentedSwitchWidget* quickFilter_ = nullptr;
    int quickFilterMode_ = 0; // 0=All, 1=Lossless, 2=Hi-Res, 3=DSD, 4=Favorites
    QWidget* emptyState_ = nullptr;
    QTableView* allView_ = nullptr;
    TrackTableModel* allModel_ = nullptr;

    QListWidget* albumsList_ = nullptr;
    QTableView* albumTracksView_ = nullptr;
    TrackTableModel* albumModel_ = nullptr;
    std::vector<AlbumSummary> albumSummaries_;
    QHash<QString, QPixmap> albumArtCache_;
    std::atomic<uint64_t> albumArtGen_{0};
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);

    QListWidget* artistsList_ = nullptr;
    QTableView* artistTracksView_ = nullptr;
    TrackTableModel* artistModel_ = nullptr;

    QListWidget* composersList_ = nullptr;
    QTableView* composerTracksView_ = nullptr;
    TrackTableModel* composerModel_ = nullptr;

    QListWidget* genresList_ = nullptr;
    QTableView* genreTracksView_ = nullptr;
    TrackTableModel* genreModel_ = nullptr;

    QFileSystemModel* fsModel_ = nullptr;
    QTreeView* fsTree_ = nullptr;
    QTableView* folderTracksView_ = nullptr;
    TrackTableModel* folderModel_ = nullptr;

    QTableWidget* bookmarksTable_ = nullptr;
    std::vector<BookmarkRecord> bookmarkRows_;

    QListWidget* playlistsList_ = nullptr;
    QTableView* playlistTracksView_ = nullptr;
    TrackTableModel* playlistModel_ = nullptr;
    std::vector<PlaylistInfo> playlistInfos_;

    QTableView* favoritesView_ = nullptr;
    TrackTableModel* favoriteModel_ = nullptr;
};

} // namespace harmonious::ui
