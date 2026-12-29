#pragma once

#include "harmonious/library/TrackMetadata.h"

#include <QAbstractTableModel>
#include <QIcon>
#include <vector>

namespace harmonious::ui {

// Fast virtualized track model supporting instant sorting across thousands of local tracks.
class TrackTableModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column {
        ColFav = 0,
        ColTrackNum,
        ColTitle,
        ColArtist,
        ColAlbum,
        ColFormat,
        ColDr,
        ColLufs,
        ColTime,
        ColCount
    };

    explicit TrackTableModel(QObject* parent = nullptr);

    void setTracks(std::vector<TrackRecord> tracks);
    const std::vector<TrackRecord>& tracks() const { return tracks_; }
    std::vector<TrackRecord>& mutableTracks() { return tracks_; }
    const TrackRecord* trackAt(int row) const;
    void setFavoriteAt(int row, bool fav);
    void refreshThemeIcons();

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QModelIndexList& indexes) const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

private:
    std::vector<TrackRecord> tracks_;
    QIcon heartOn_;
    QIcon heartOff_;
};

} // namespace harmonious::ui
