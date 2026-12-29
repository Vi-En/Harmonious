#include "LibraryWidget.h"
#include "AnimatedStackWidget.h"
#include "IconButton.h"
#include "IconEngine.h"
#include "Motion.h"
#include "SegmentedSwitchWidget.h"
#include "Theme.h"
#include "TrackTableModel.h"

#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <thread>

namespace harmonious::ui {

namespace {
QSplitter* makeSplit(Qt::Orientation o) {
    auto* s = new QSplitter(o);
    s->setHandleWidth(1);
    s->setChildrenCollapsible(false);
    return s;
}
} // namespace

QTableView* LibraryWidget::makeTrackView(TrackTableModel** outModel) {
    auto* model = new TrackTableModel(this);
    auto* v = new QTableView();
    v->setModel(model);
    v->setSelectionBehavior(QAbstractItemView::SelectRows);
    v->setSelectionMode(QAbstractItemView::ExtendedSelection);
    v->setEditTriggers(QAbstractItemView::NoEditTriggers);
    v->setShowGrid(false);
    v->setSortingEnabled(true);
    v->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    v->verticalHeader()->setVisible(false);
    v->verticalHeader()->setDefaultSectionSize(36);
    v->setContextMenuPolicy(Qt::CustomContextMenu);
    v->setIconSize(QSize(14, 14));
    v->setDragEnabled(true);
    v->setDragDropMode(QAbstractItemView::DragOnly);
    v->installEventFilter(this);

    auto* hdr = v->horizontalHeader();
    hdr->setSortIndicatorShown(true);
    hdr->setSortIndicator(-1, Qt::AscendingOrder);
    hdr->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    hdr->setSectionResizeMode(TrackTableModel::ColFav, QHeaderView::Fixed);
    v->setColumnWidth(TrackTableModel::ColFav, 34);
    hdr->setSectionResizeMode(TrackTableModel::ColTrackNum, QHeaderView::Fixed);
    v->setColumnWidth(TrackTableModel::ColTrackNum, 40);
    hdr->setSectionResizeMode(TrackTableModel::ColTitle, QHeaderView::Stretch);
    hdr->setSectionResizeMode(TrackTableModel::ColArtist, QHeaderView::Stretch);
    hdr->setSectionResizeMode(TrackTableModel::ColAlbum, QHeaderView::Stretch);
    hdr->setSectionResizeMode(TrackTableModel::ColFormat, QHeaderView::ResizeToContents);
    hdr->setSectionResizeMode(TrackTableModel::ColDr, QHeaderView::Fixed);
    v->setColumnWidth(TrackTableModel::ColDr, 56);
    hdr->setSectionResizeMode(TrackTableModel::ColLufs, QHeaderView::Fixed);
    v->setColumnWidth(TrackTableModel::ColLufs, 62);
    hdr->setSectionResizeMode(TrackTableModel::ColTime, QHeaderView::Fixed);
    v->setColumnWidth(TrackTableModel::ColTime, 64);

    SmoothScrollFilter::attach(v);
    *outModel = model;
    return v;
}

LibraryWidget::LibraryWidget(LibraryDatabase* db, QWidget* parent)
    : QWidget(parent), db_(db) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Unified 52px contextual header
    auto* hdr = new QWidget();
    hdr->setFixedHeight(52);
    auto* hLay = new QHBoxLayout(hdr);
    hLay->setContentsMargins(20, 0, 20, 0);
    hLay->setSpacing(10);

    subTabs_ = new SegmentedSwitchWidget({"Tracks", "Albums", "Artists", "Composers", "Genres", "Folders", "Bookmarks"});
    subTabs_->setCompact(true);
    connect(subTabs_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
        setViewMode(static_cast<ViewMode>(idx));
    });
    hLay->addWidget(subTabs_);

    titleLabel_ = new QLabel();
    titleLabel_->setObjectName("viewTitle");
    titleLabel_->hide();
    hLay->addWidget(titleLabel_);

    hLay->addStretch();

    countLabel_ = new QLabel("0 tracks");
    countLabel_->setObjectName("mono");
    hLay->addWidget(countLabel_);

    searchEdit_ = new QLineEdit();
    searchEdit_->setPlaceholderText("Search");
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setMinimumWidth(130);
    searchEdit_->setMaximumWidth(210);
    searchEdit_->setFixedHeight(28);
    searchEdit_->addAction(makeVectorIcon(IconId::Search, themePalette().textMuted, 14), QLineEdit::LeadingPosition);
    connect(searchEdit_, &QLineEdit::textChanged, this, [this]() { refreshTracksView(); });
    hLay->addWidget(searchEdit_);

    refreshBtn_ = new IconButton(IconId::Reset);
    refreshBtn_->setFixedSize(30, 28);
    refreshBtn_->setIconSizePx(14);
    refreshBtn_->setStyleKind(IconButton::Style::Tonal);
    refreshBtn_->setToolTip("Refresh Library (F5 / Ctrl+R)");
    connect(refreshBtn_, &IconButton::clicked, this, &LibraryWidget::refreshLibraryRequested);
    hLay->addWidget(refreshBtn_);

    auto* addFolderBtn = new IconButton(IconId::FolderPlus, "Add Folder", IconButton::Style::Tonal);
    addFolderBtn->setFixedHeight(28);
    addFolderBtn->setIconSizePx(14);
    connect(addFolderBtn, &IconButton::clicked, this, &LibraryWidget::addFolderRequested);
    hLay->addWidget(addFolderBtn);
    root->addWidget(hdr);

    auto* div = new QFrame();
    div->setObjectName("hairline");
    div->setFixedHeight(1);
    root->addWidget(div);

    auto* bodyWrap = new QWidget();
    auto* bodyLay = new QVBoxLayout(bodyWrap);
    bodyLay->setContentsMargins(20, 12, 20, 8);
    bodyLay->setSpacing(0);

    stack_ = new AnimatedStackWidget();

    // 0: All Tracks (+ quick format filter + calm empty state)
    allTracksPage_ = new QWidget();
    auto* atLay = new QVBoxLayout(allTracksPage_);
    atLay->setContentsMargins(0, 0, 0, 0);
    atLay->setSpacing(8);

    auto* filterRow = new QHBoxLayout();
    filterRow->setContentsMargins(0, 0, 0, 0);
    quickFilter_ = new SegmentedSwitchWidget({"All", "Lossless", "Hi-Res", "DSD", "Favorites"});
    quickFilter_->setCompact(true);
    connect(quickFilter_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
        quickFilterMode_ = idx;
        refreshTracksView();
    });
    filterRow->addWidget(quickFilter_);
    filterRow->addStretch();
    atLay->addLayout(filterRow);

    allView_ = makeTrackView(&allModel_);
    connect(allView_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
        if (idx.isValid()) emit playTracksRequested(allModel_->tracks(), idx.row());
    });
    attachTrackContextMenu(allView_, allModel_);

    emptyState_ = new QWidget();
    auto* esLay = new QVBoxLayout(emptyState_);
    esLay->addStretch();
    auto* esTitle = new QLabel("Your library is empty");
    esTitle->setFont(makeUiFont(16, QFont::DemiBold));
    esTitle->setAlignment(Qt::AlignCenter);
    auto* esSub = new QLabel("Drop local FLAC, WAV, ALAC, AIFF, or DSD folders here to index your collection.");
    esSub->setObjectName("muted");
    esSub->setAlignment(Qt::AlignCenter);
    auto* esBtn = new IconButton(IconId::FolderPlus, "Add Music Folder", IconButton::Style::Tonal);
    esBtn->setFixedHeight(34);
    connect(esBtn, &IconButton::clicked, this, &LibraryWidget::addFolderRequested);
    esLay->addWidget(esTitle);
    esLay->addSpacing(6);
    esLay->addWidget(esSub);
    esLay->addSpacing(18);
    esLay->addWidget(esBtn, 0, Qt::AlignHCenter);
    esLay->addStretch();

    atLay->addWidget(allView_, 1);
    atLay->addWidget(emptyState_, 1);
    stack_->addWidget(allTracksPage_);

    // 1: Albums (async thumbnail loading + LRU cache!)
    {
        auto* split = makeSplit(Qt::Vertical);
        albumsList_ = new QListWidget();
        albumsList_->setViewMode(QListView::IconMode);
        albumsList_->setIconSize(QSize(124, 124));
        albumsList_->setGridSize(QSize(156, 174));
        albumsList_->setResizeMode(QListView::Adjust);
        albumsList_->setWordWrap(true);
        albumsList_->setSpacing(8);
        SmoothScrollFilter::attach(albumsList_);
        connect(albumsList_, &QListWidget::currentRowChanged, this, [this](int row) {
            if (!db_ || row < 0 || row >= static_cast<int>(albumSummaries_.size())) return;
            const auto& s = albumSummaries_[row];
            albumModel_->setTracks(db_->tracksByAlbum(s.album, s.albumArtist));
        });
        connect(albumsList_, &QListWidget::itemDoubleClicked, this, [this]() {
            if (!albumModel_->tracks().empty()) emit playTracksRequested(albumModel_->tracks(), 0);
        });
        albumTracksView_ = makeTrackView(&albumModel_);
        connect(albumTracksView_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
            if (idx.isValid()) emit playTracksRequested(albumModel_->tracks(), idx.row());
        });
        attachTrackContextMenu(albumTracksView_, albumModel_);
        split->addWidget(albumsList_);
        split->addWidget(albumTracksView_);
        split->setStretchFactor(0, 3);
        split->setStretchFactor(1, 2);
        stack_->addWidget(split);
    }

    // 2: Artists
    {
        auto* split = makeSplit(Qt::Horizontal);
        artistsList_ = new QListWidget();
        artistsList_->setFixedWidth(240);
        SmoothScrollFilter::attach(artistsList_);
        connect(artistsList_, &QListWidget::currentTextChanged, this, [this](const QString& a) {
            if (!db_ || a.isEmpty()) return;
            artistModel_->setTracks(db_->tracksByArtist(a.toStdString()));
        });
        artistTracksView_ = makeTrackView(&artistModel_);
        connect(artistTracksView_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
            if (idx.isValid()) emit playTracksRequested(artistModel_->tracks(), idx.row());
        });
        attachTrackContextMenu(artistTracksView_, artistModel_);
        split->addWidget(artistsList_);
        split->addWidget(artistTracksView_);
        stack_->addWidget(split);
    }

    // 3: Composers
    {
        auto* split = makeSplit(Qt::Horizontal);
        composersList_ = new QListWidget();
        composersList_->setFixedWidth(240);
        SmoothScrollFilter::attach(composersList_);
        connect(composersList_, &QListWidget::currentTextChanged, this, [this](const QString& c) {
            if (!db_ || c.isEmpty()) return;
            composerModel_->setTracks(db_->tracksByComposer(c.toStdString()));
        });
        composerTracksView_ = makeTrackView(&composerModel_);
        connect(composerTracksView_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
            if (idx.isValid()) emit playTracksRequested(composerModel_->tracks(), idx.row());
        });
        attachTrackContextMenu(composerTracksView_, composerModel_);
        split->addWidget(composersList_);
        split->addWidget(composerTracksView_);
        stack_->addWidget(split);
    }

    // 4: Genres
    {
        auto* split = makeSplit(Qt::Horizontal);
        genresList_ = new QListWidget();
        genresList_->setFixedWidth(240);
        SmoothScrollFilter::attach(genresList_);
        connect(genresList_, &QListWidget::currentTextChanged, this, [this](const QString& g) {
            if (!db_ || g.isEmpty()) return;
            genreModel_->setTracks(db_->tracksByGenre(g.toStdString()));
        });
        genreTracksView_ = makeTrackView(&genreModel_);
        connect(genreTracksView_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
            if (idx.isValid()) emit playTracksRequested(genreModel_->tracks(), idx.row());
        });
        attachTrackContextMenu(genreTracksView_, genreModel_);
        split->addWidget(genresList_);
        split->addWidget(genreTracksView_);
        stack_->addWidget(split);
    }

    // 5: Folders
    {
        auto* split = makeSplit(Qt::Horizontal);
        fsModel_ = new QFileSystemModel(this);
        fsModel_->setFilter(QDir::AllDirs | QDir::NoDotAndDotDot);
        fsModel_->setRootPath(QDir::homePath());

        fsTree_ = new QTreeView();
        fsTree_->setModel(fsModel_);
        fsTree_->setRootIndex(fsModel_->index(QDir::homePath()));
        for (int c = 1; c < 4; ++c) fsTree_->hideColumn(c);
        fsTree_->setHeaderHidden(true);
        fsTree_->setFixedWidth(260);
        SmoothScrollFilter::attach(fsTree_);

        connect(fsTree_, &QTreeView::clicked, this, [this](const QModelIndex& idx) {
            const QString dirPath = fsModel_->filePath(idx);
            std::vector<TrackRecord> rows;
            QDir dir(dirPath);
            for (const auto& info : dir.entryInfoList(QDir::Files, QDir::Name)) {
                const std::string p = info.absoluteFilePath().toStdString();
                if (!MetadataReader::isSupportedAudioExtension(p)) continue;
                TrackRecord r;
                if (db_ && db_->trackByPath(p, r)) rows.push_back(std::move(r));
                else { r.path = p; r.title = info.completeBaseName().toStdString(); rows.push_back(std::move(r)); }
            }
            folderModel_->setTracks(std::move(rows));
        });

        folderTracksView_ = makeTrackView(&folderModel_);
        connect(folderTracksView_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
            if (!idx.isValid()) return;
            for (auto& r : folderModel_->mutableTracks()) {
                if (r.sampleRate == 0) MetadataReader::readFile(r.path, r);
            }
            emit playTracksRequested(folderModel_->tracks(), idx.row());
        });
        attachTrackContextMenu(folderTracksView_, folderModel_);
        split->addWidget(fsTree_);
        split->addWidget(folderTracksView_);
        stack_->addWidget(split);
    }

    // 6: Bookmarks
    {
        auto* page = new QWidget();
        auto* lay = new QVBoxLayout(page);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(10);
        bookmarksTable_ = new QTableWidget(0, 3);
        bookmarksTable_->setHorizontalHeaderLabels({"TRACK", "POSITION", "NOTE"});
        bookmarksTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        bookmarksTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        bookmarksTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        bookmarksTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
        bookmarksTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        bookmarksTable_->setShowGrid(false);
        bookmarksTable_->verticalHeader()->setVisible(false);
        bookmarksTable_->verticalHeader()->setDefaultSectionSize(36);
        SmoothScrollFilter::attach(bookmarksTable_);
        connect(bookmarksTable_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
            if (row >= 0 && row < static_cast<int>(bookmarkRows_.size())) {
                emit bookmarkActivated(bookmarkRows_[row].segmentKey, bookmarkRows_[row].positionSec);
            }
        });
        auto* delBmBtn = new QPushButton("Delete Bookmark");
        connect(delBmBtn, &QPushButton::clicked, this, [this]() {
            if (!db_) return;
            const int r = bookmarksTable_->currentRow();
            if (r >= 0 && r < static_cast<int>(bookmarkRows_.size())) {
                db_->deleteBookmark(bookmarkRows_[r].id);
                refreshBookmarksView();
            }
        });
        lay->addWidget(bookmarksTable_, 1);
        lay->addWidget(delBmBtn, 0, Qt::AlignRight);
        stack_->addWidget(page);
    }

    // 7: Playlists
    {
        auto* page = new QWidget();
        auto* lay = new QVBoxLayout(page);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(10);

        auto* btnBar = new QHBoxLayout();
        btnBar->setSpacing(8);
        auto* newPlBtn = new IconButton(IconId::Plus, "New Playlist", IconButton::Style::Tonal);
        connect(newPlBtn, &IconButton::clicked, this, [this]() {
            if (!db_) return;
            bool ok = false;
            const QString name = QInputDialog::getText(this, "New Playlist", "Name:", QLineEdit::Normal, "", &ok);
            if (!ok || name.trimmed().isEmpty()) return;
            db_->createPlaylist(name.trimmed().toStdString());
            refreshPlaylistsView();
        });
        auto* importBtn = new QPushButton("Import M3U8");
        connect(importBtn, &QPushButton::clicked, this, [this]() {
            if (!db_) return;
            const QString path = QFileDialog::getOpenFileName(this, "Import Playlist", "", "Playlists (*.m3u *.m3u8)");
            if (path.isEmpty()) return;
            db_->importM3u(path.toStdString());
            refreshPlaylistsView();
        });
        auto* exportBtn = new QPushButton("Export M3U8");
        connect(exportBtn, &QPushButton::clicked, this, [this]() {
            if (!db_) return;
            const int row = playlistsList_->currentRow();
            if (row < 0 || row >= static_cast<int>(playlistInfos_.size())) return;
            const QString path = QFileDialog::getSaveFileName(this, "Export Playlist", "playlist.m3u8", "M3U8 (*.m3u8)");
            if (path.isEmpty()) return;
            db_->exportM3u(playlistInfos_[row].id, path.toStdString());
        });
        auto* delBtn = new QPushButton("Delete");
        connect(delBtn, &QPushButton::clicked, this, [this]() {
            if (!db_) return;
            const int row = playlistsList_->currentRow();
            if (row < 0 || row >= static_cast<int>(playlistInfos_.size())) return;
            db_->deletePlaylist(playlistInfos_[row].id);
            refreshPlaylistsView();
        });
        btnBar->addWidget(newPlBtn);
        btnBar->addWidget(importBtn);
        btnBar->addWidget(exportBtn);
        btnBar->addWidget(delBtn);
        btnBar->addStretch();
        lay->addLayout(btnBar);

        auto* split = makeSplit(Qt::Horizontal);
        playlistsList_ = new QListWidget();
        playlistsList_->setFixedWidth(230);
        playlistsList_->setAcceptDrops(true);
        playlistsList_->viewport()->setAcceptDrops(true);
        playlistsList_->setDropIndicatorShown(true);
        playlistsList_->installEventFilter(this);
        playlistsList_->viewport()->installEventFilter(this);
        SmoothScrollFilter::attach(playlistsList_);
        connect(playlistsList_, &QListWidget::currentRowChanged, this, [this](int row) {
            if (!db_ || row < 0 || row >= static_cast<int>(playlistInfos_.size())) return;
            playlistModel_->setTracks(db_->playlistTracks(playlistInfos_[row].id));
        });
        playlistTracksView_ = makeTrackView(&playlistModel_);
        playlistTracksView_->setAcceptDrops(true);
        playlistTracksView_->viewport()->setAcceptDrops(true);
        playlistTracksView_->setDragDropMode(QAbstractItemView::DragDrop);
        playlistTracksView_->setDropIndicatorShown(true);
        playlistTracksView_->viewport()->installEventFilter(this);
        connect(playlistTracksView_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
            if (idx.isValid()) emit playTracksRequested(playlistModel_->tracks(), idx.row());
        });
        attachTrackContextMenu(playlistTracksView_, playlistModel_);
        split->addWidget(playlistsList_);
        split->addWidget(playlistTracksView_);
        lay->addWidget(split, 1);
        stack_->addWidget(page);
    }

    // 8: Favorites
    favoritesView_ = makeTrackView(&favoriteModel_);
    connect(favoritesView_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
        if (idx.isValid()) emit playTracksRequested(favoriteModel_->tracks(), idx.row());
    });
    attachTrackContextMenu(favoritesView_, favoriteModel_);
    stack_->addWidget(favoritesView_);

    bodyLay->addWidget(stack_, 1);
    root->addWidget(bodyWrap, 1);

    refreshAll();
}

LibraryWidget::~LibraryWidget() {
    alive_->store(false);
    ++albumArtGen_;
}

bool LibraryWidget::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Delete) {
            if (auto* tv = qobject_cast<QTableView*>(watched)) {
                if (auto* m = qobject_cast<TrackTableModel*>(tv->model())) {
                    triggerDeleteSelected(tv, m);
                    return true;
                }
            }
        }
    }
    // Accept dropped tracks onto playlist sidebar rows
    if (db_ && playlistsList_ && (watched == playlistsList_ || watched == playlistsList_->viewport())) {
        if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
            auto* de = static_cast<QDropEvent*>(event);
            if (de->mimeData()->hasFormat("application/x-harmonious-track-keys")
                || de->mimeData()->hasFormat("application/x-harmonious-track-key")) {
                de->acceptProposedAction();
                return true;
            }
        } else if (event->type() == QEvent::Drop) {
            auto* de = static_cast<QDropEvent*>(event);
            QListWidgetItem* item = playlistsList_->itemAt(de->position().toPoint());
            const int plRow = item ? playlistsList_->row(item) : playlistsList_->currentRow();
            if (plRow >= 0 && plRow < static_cast<int>(playlistInfos_.size())) {
                QStringList keys;
                if (de->mimeData()->hasFormat("application/x-harmonious-track-keys")) {
                    keys = QString::fromUtf8(de->mimeData()->data("application/x-harmonious-track-keys"))
                               .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                } else if (de->mimeData()->hasFormat("application/x-harmonious-track-key")) {
                    const QString k = QString::fromUtf8(de->mimeData()->data("application/x-harmonious-track-key")).trimmed();
                    if (!k.isEmpty()) keys << k;
                }
                const int64_t plId = playlistInfos_[plRow].id;
                int added = 0;
                for (const QString& k : keys) {
                    TrackRecord rec;
                    if (db_->trackBySegmentKey(k.toStdString(), rec) && rec.id > 0) {
                        if (db_->addToPlaylist(plId, rec.id)) ++added;
                    }
                }
                if (added > 0) {
                    de->acceptProposedAction();
                    const int keepRow = playlistsList_->currentRow();
                    refreshPlaylistsView();
                    if (keepRow >= 0 && keepRow < playlistsList_->count()) {
                        playlistsList_->setCurrentRow(keepRow);
                    }
                    return true;
                }
            }
        }
    }
    // Internal drag-and-drop reorder inside the active playlist track table
    if (db_ && playlistTracksView_ && (watched == playlistTracksView_ || watched == playlistTracksView_->viewport())) {
        if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
            auto* de = static_cast<QDropEvent*>(event);
            if (de->source() == playlistTracksView_
                && (de->mimeData()->hasFormat("application/x-harmonious-track-keys")
                    || de->mimeData()->hasFormat("application/x-harmonious-track-key"))) {
                de->acceptProposedAction();
                return true;
            }
        } else if (event->type() == QEvent::Drop) {
            auto* de = static_cast<QDropEvent*>(event);
            const int plRow = playlistsList_ ? playlistsList_->currentRow() : -1;
            if (de->source() == playlistTracksView_ && plRow >= 0 && plRow < static_cast<int>(playlistInfos_.size())) {
                const QModelIndex dropIdx = playlistTracksView_->indexAt(de->position().toPoint());
                auto items = playlistModel_->tracks();
                int targetRow = dropIdx.isValid() ? dropIdx.row() : static_cast<int>(items.size());
                QList<int> srcRows;
                for (const QModelIndex& s : playlistTracksView_->selectionModel()->selectedRows()) {
                    srcRows.push_back(s.row());
                }
                std::sort(srcRows.begin(), srcRows.end());
                if (!srcRows.empty()) {
                    std::vector<TrackRecord> moving;
                    QSet<int> moveSet;
                    for (int r : srcRows) {
                        if (r >= 0 && r < static_cast<int>(items.size())) {
                            moving.push_back(items[r]);
                            moveSet.insert(r);
                            if (r < targetRow) --targetRow;
                        }
                    }
                    std::vector<TrackRecord> reordered;
                    reordered.reserve(items.size());
                    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
                        if (!moveSet.contains(i)) reordered.push_back(std::move(items[i]));
                    }
                    targetRow = std::clamp(targetRow, 0, static_cast<int>(reordered.size()));
                    reordered.insert(reordered.begin() + targetRow, moving.begin(), moving.end());
                    std::vector<int64_t> ids;
                    ids.reserve(reordered.size());
                    for (const auto& t : reordered) if (t.id > 0) ids.push_back(t.id);
                    db_->replacePlaylistItems(playlistInfos_[plRow].id, ids);
                    playlistModel_->setTracks(std::move(reordered));
                    de->acceptProposedAction();
                    return true;
                }
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void LibraryWidget::triggerDeleteSelected(QTableView* view, TrackTableModel* model) {
    if (!view || !model || !view->selectionModel()) return;
    std::vector<TrackRecord> selected;
    for (const QModelIndex& idx : view->selectionModel()->selectedRows()) {
        if (const auto* t = model->trackAt(idx.row())) {
            selected.push_back(*t);
        }
    }
    if (!selected.empty()) emit deleteTracksRequested(selected);
}

void LibraryWidget::setViewMode(ViewMode mode) {
    const bool isSubLib = (mode <= Bookmarks);
    subTabs_->setVisible(isSubLib);
    titleLabel_->setVisible(!isSubLib);
    if (isSubLib) {
        subTabs_->setCurrentIndex(static_cast<int>(mode), false);
    } else if (mode == Playlists) {
        titleLabel_->setText("Playlists");
    } else {
        titleLabel_->setText("Favorites");
    }

    stack_->setCurrentIndexAnimated(static_cast<int>(mode));
    switch (mode) {
    case AllTracks: refreshTracksView(); break;
    case Albums:    refreshAlbumsView(); break;
    case Artists:   refreshArtistsView(); break;
    case Composers: refreshComposersView(); break;
    case Genres:    refreshGenresView(); break;
    case Bookmarks: refreshBookmarksView(); break;
    case Playlists: refreshPlaylistsView(); break;
    case Favorites: refreshFavoritesView(); break;
    default: break;
    }
}

void LibraryWidget::refreshAll() {
    refreshTracksView();
    if (stack_->currentIndex() == static_cast<int>(Albums)) refreshAlbumsView();
    refreshArtistsView();
    refreshComposersView();
    refreshGenresView();
    refreshFavoritesView();
    refreshPlaylistsView();
    refreshBookmarksView();
}

void LibraryWidget::setRefreshing(bool refreshing) {
    if (refreshBtn_) refreshBtn_->setEnabled(!refreshing);
    if (refreshing && countLabel_) {
        countLabel_->setText(QStringLiteral("Refreshing..."));
    }
}

void LibraryWidget::refreshTheme() {
    for (auto* m : {allModel_, albumModel_, artistModel_, composerModel_,
                    genreModel_, folderModel_, playlistModel_, favoriteModel_}) {
        if (m) m->refreshThemeIcons();
    }
}

void LibraryWidget::invalidateAlbumArtCache(const std::string& path) {
    if (path.empty()) albumArtCache_.clear();
    else albumArtCache_.remove(QString::fromStdString(path));
    if (stack_->currentIndex() == static_cast<int>(Albums)) refreshAlbumsView();
}

void LibraryWidget::focusSearch() {
    setViewMode(AllTracks);
    searchEdit_->setFocus();
    searchEdit_->selectAll();
}

void LibraryWidget::attachTrackContextMenu(QTableView* view, TrackTableModel* model) {
    connect(view, &QTableView::clicked, this, [this, model](const QModelIndex& idx) {
        if (!idx.isValid() || idx.column() != TrackTableModel::ColFav || !db_) return;
        const auto* t = model->trackAt(idx.row());
        if (!t || t->id <= 0) return;
        const bool next = !t->favorite;
        db_->setFavorite(t->id, next);
        model->setFavoriteAt(idx.row(), next);
    });

    connect(view, &QTableView::customContextMenuRequested, this, [this, view, model](const QPoint& pos) {
        const QModelIndex idx = view->indexAt(pos);
        if (!idx.isValid()) return;
        const auto* ptr = model->trackAt(idx.row());
        if (!ptr) return;
        TrackRecord tr = *ptr;

        QMenu menu(this);
        QAction* playAct = menu.addAction("Play Now");
        QAction* nextAct = menu.addAction("Play Next");
        QAction* queueAct = menu.addAction("Add to Queue");
        QMenu* mashMenu = menu.addMenu("Open in Quick Mashup");
        QAction* mashVocAct = mashMenu->addAction("As Vocals (Deck A)");
        QAction* mashInstAct = mashMenu->addAction("As Instrumental (Deck B)");
        menu.addSeparator();
        QAction* favAct = menu.addAction(tr.favorite ? "Remove from Favorites" : "Add to Favorites");
        std::vector<TrackRecord> selectedTracks;
        if (view->selectionModel()) {
            for (const QModelIndex& si : view->selectionModel()->selectedRows()) {
                if (const auto* st = model->trackAt(si.row())) selectedTracks.push_back(*st);
            }
        }
        QAction* editAct = menu.addAction("Edit Tags && Lyrics");
        QAction* batchEditAct = selectedTracks.size() > 1
            ? menu.addAction(QString("Edit Tags (Batch — %1 Tracks)...").arg(selectedTracks.size()))
            : nullptr;
        QAction* scanAct = menu.addAction("Analyze Loudness && DR");
        QMenu* fetchMenu = menu.addMenu("Fetch Online");
        QAction* fLyrAct = fetchMenu->addAction("Lyrics (LRCLIB)");
        QAction* fArtAct = fetchMenu->addAction("Artwork (Cover Art / iTunes)");
        QAction* fMetaAct = fetchMenu->addAction("Metadata (MusicBrainz)");
        menu.addSeparator();
        QMenu* plMenu = menu.addMenu("Add to Playlist");
        std::vector<std::pair<QAction*, int64_t>> plActs;
        if (db_) {
            for (const auto& p : db_->playlists()) {
                plActs.push_back({plMenu->addAction(QString::fromStdString(p.name)), p.id});
            }
        }
        QAction* rmPlAct = (view == playlistTracksView_)
            ? menu.addAction("Remove from Playlist")
            : nullptr;
        menu.addSeparator();
        QAction* delAct = menu.addAction("Delete Track(s)...");

        QAction* chosen = menu.exec(view->viewport()->mapToGlobal(pos));
        if (!chosen) return;
        if (chosen == playAct) emit playTracksRequested(model->tracks(), idx.row());
        else if (chosen == nextAct) emit playNextRequested(tr);
        else if (chosen == queueAct) emit enqueueTracksRequested(selectedTracks.empty() ? std::vector<TrackRecord>{tr} : selectedTracks);
        else if (chosen == mashVocAct) emit openInMashupRequested(tr, true);
        else if (chosen == mashInstAct) emit openInMashupRequested(tr, false);
        else if (chosen == favAct && db_ && tr.id > 0) {
            db_->setFavorite(tr.id, !tr.favorite);
            model->setFavoriteAt(idx.row(), !tr.favorite);
        } else if (chosen == editAct) emit editTagsRequested(tr);
        else if (batchEditAct && chosen == batchEditAct) emit editTagsBatchRequested(selectedTracks);
        else if (chosen == scanAct) emit scanTrackLoudnessRequested(tr);
        else if (chosen == fLyrAct) emit fetchLyricsRequested(tr);
        else if (chosen == fArtAct) emit fetchArtworkRequested(tr);
        else if (chosen == fMetaAct) emit fetchMetadataRequested(tr);
        else if (rmPlAct && chosen == rmPlAct && db_) {
            const int plRow = playlistsList_ ? playlistsList_->currentRow() : -1;
            if (plRow >= 0 && plRow < static_cast<int>(playlistInfos_.size())) {
                QSet<int> rmRows;
                for (const QModelIndex& si : view->selectionModel()->selectedRows()) rmRows.insert(si.row());
                std::vector<TrackRecord> kept;
                std::vector<int64_t> ids;
                const auto& cur = model->tracks();
                for (int i = 0; i < static_cast<int>(cur.size()); ++i) {
                    if (!rmRows.contains(i)) {
                        kept.push_back(cur[i]);
                        if (cur[i].id > 0) ids.push_back(cur[i].id);
                    }
                }
                db_->replacePlaylistItems(playlistInfos_[plRow].id, ids);
                model->setTracks(std::move(kept));
                const int keepPl = playlistsList_->currentRow();
                refreshPlaylistsView();
                if (keepPl >= 0 && keepPl < playlistsList_->count()) playlistsList_->setCurrentRow(keepPl);
            }
        } else if (chosen == delAct) triggerDeleteSelected(view, model);
        else if (db_) {
            for (const auto& [act, plId] : plActs) {
                if (chosen == act) {
                    const auto list = selectedTracks.empty() ? std::vector<TrackRecord>{tr} : selectedTracks;
                    for (const auto& s : list) if (s.id > 0) db_->addToPlaylist(plId, s.id);
                    break;
                }
            }
        }
    });
}

void LibraryWidget::refreshTracksView() {
    if (!db_) return;
    const QString q = searchEdit_->text().trimmed();
    auto rows = db_->searchTracks(q.toStdString());
    if (quickFilterMode_ != 0) {
        std::vector<TrackRecord> filtered;
        filtered.reserve(rows.size());
        for (auto& r : rows) {
            const std::string c = r.codec;
            const bool isDsd = (c.rfind("dsd", 0) == 0);
            const bool isLossless = isDsd || c == "flac" || c == "alac" || c == "wav" || c == "aiff"
                                    || c == "wv" || c == "wavpack" || c == "ape" || c == "pcm";
            bool keep = false;
            if (quickFilterMode_ == 1) keep = isLossless;
            else if (quickFilterMode_ == 2) keep = r.isHiRes();
            else if (quickFilterMode_ == 3) keep = isDsd;
            else if (quickFilterMode_ == 4) keep = r.favorite;
            if (keep) filtered.push_back(std::move(r));
        }
        rows = std::move(filtered);
    }
    const bool showEmpty = rows.empty() && q.isEmpty() && quickFilterMode_ == 0;
    allModel_->setTracks(std::move(rows));
    const int sortCol = allView_->horizontalHeader()->sortIndicatorSection();
    if (sortCol >= 0) {
        allModel_->sort(sortCol, allView_->horizontalHeader()->sortIndicatorOrder());
    }

    allView_->setVisible(!showEmpty);
    if (quickFilter_) quickFilter_->setVisible(!showEmpty);
    emptyState_->setVisible(showEmpty);

    const auto cs = db_->collectionStats();
    if (cs.totalTracks == 0) {
        countLabel_->setText(QString("0 tracks"));
    } else if (quickFilterMode_ != 0 || !q.isEmpty()) {
        countLabel_->setText(QString("%1 / %2 tracks").arg(allModel_->rowCount()).arg(cs.totalTracks));
    } else {
        const double hrs = cs.totalDurationSec / 3600.0;
        countLabel_->setText(QString("%1 tracks · %2 hrs").arg(cs.totalTracks).arg(hrs, 0, 'f', 1));
    }
}

void LibraryWidget::refreshAlbumsView() {
    if (!db_) return;
    albumSummaries_ = db_->albums();
    albumsList_->clear();
    QPixmap placeholder(124, 124);
    placeholder.fill(themePalette().bgSurface);

    for (const auto& s : albumSummaries_) {
        const QString key = QString::fromStdString(s.sampleTrackPath);
        const QPixmap pm = albumArtCache_.value(key, placeholder);
        const QString title = QString::fromStdString(s.album) + "\n" + QString::fromStdString(s.albumArtist);
        auto* item = new QListWidgetItem(QIcon(pm), title);
        item->setData(Qt::UserRole, key);
        albumsList_->addItem(item);
    }
    loadAlbumThumbsAsync();
}

void LibraryWidget::loadAlbumThumbsAsync() {
    const uint64_t gen = ++albumArtGen_;
    struct Job { int row; QString path; };
    std::vector<Job> jobs;
    for (int i = 0; i < static_cast<int>(albumSummaries_.size()); ++i) {
        const QString p = QString::fromStdString(albumSummaries_[i].sampleTrackPath);
        if (!albumArtCache_.contains(p)) {
            jobs.push_back({i, p});
        }
    }
    if (jobs.empty()) return;

    const double dpr = devicePixelRatioF();
    QPointer<LibraryWidget> self(this);
    auto alive = alive_;
    std::thread([self, alive, gen, dpr, jobs = std::move(jobs)]() {
        for (const auto& j : jobs) {
            if (!alive->load()) return;
            const auto art = MetadataReader::extractArtwork(j.path.toStdString());
            if (art.empty() || !alive->load()) continue;
            QImage img;
            if (!img.loadFromData(art.bytes.data(), static_cast<int>(art.bytes.size()))) continue;
            const int px = std::max(124, static_cast<int>(std::ceil(124.0 * dpr)));
            QImage scaled = img.scaled(px, px, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            scaled.setDevicePixelRatio(dpr);
            QMetaObject::invokeMethod(qApp, [self, alive, gen, j, scaled]() {
                if (!alive->load() || !self || gen != self->albumArtGen_.load()) return;
                const QPixmap pm = QPixmap::fromImage(scaled);
                self->albumArtCache_.insert(j.path, pm);
                if (j.row >= 0 && j.row < self->albumsList_->count()) {
                    if (auto* it = self->albumsList_->item(j.row)) {
                        it->setIcon(QIcon(pm));
                    }
                }
            }, Qt::QueuedConnection);
        }
    }).detach();
}

void LibraryWidget::refreshArtistsView() {
    if (!db_) return;
    artistsList_->clear();
    for (const auto& a : db_->artists()) artistsList_->addItem(QString::fromStdString(a));
}

void LibraryWidget::refreshComposersView() {
    if (!db_) return;
    composersList_->clear();
    for (const auto& c : db_->composers()) composersList_->addItem(QString::fromStdString(c));
}

void LibraryWidget::refreshGenresView() {
    if (!db_) return;
    genresList_->clear();
    for (const auto& g : db_->genres()) genresList_->addItem(QString::fromStdString(g));
}

void LibraryWidget::refreshFavoritesView() {
    if (!db_) return;
    favoriteModel_->setTracks(db_->favoriteTracks());
}

void LibraryWidget::refreshPlaylistsView() {
    if (!db_) return;
    playlistInfos_ = db_->playlists();
    playlistsList_->clear();
    for (const auto& p : playlistInfos_) {
        playlistsList_->addItem(QString("%1  (%2)").arg(QString::fromStdString(p.name)).arg(p.trackCount));
    }
}

void LibraryWidget::refreshBookmarksView() {
    if (!db_) return;
    bookmarkRows_ = db_->bookmarks();
    bookmarksTable_->setRowCount(static_cast<int>(bookmarkRows_.size()));
    for (int i = 0; i < static_cast<int>(bookmarkRows_.size()); ++i) {
        const auto& b = bookmarkRows_[i];
        bookmarksTable_->setItem(i, 0, new QTableWidgetItem(QString::fromStdString(b.trackTitle)));
        auto* pos = new QTableWidgetItem(formatTimeSec(b.positionSec));
        pos->setFont(makeMonoFont(11, false));
        bookmarksTable_->setItem(i, 1, pos);
        bookmarksTable_->setItem(i, 2, new QTableWidgetItem(QString::fromStdString(b.note)));
    }
}

} // namespace harmonious::ui
