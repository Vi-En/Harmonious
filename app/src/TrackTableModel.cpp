#include "TrackTableModel.h"
#include "IconEngine.h"
#include "Theme.h"

#include <QMimeData>
#include <QSet>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <cmath>

namespace harmonious::ui {

namespace {
int64_t formatSortRank(const TrackRecord& t) {
    const int64_t dsdBonus = (t.codec.rfind("dsd", 0) == 0) ? 100000000LL : 0;
    return dsdBonus + static_cast<int64_t>(t.sampleRate) * 100 + static_cast<int64_t>(t.bitDepth);
}

int ciCompare(const std::string& a, const std::string& b) {
    return QString::fromStdString(a).compare(QString::fromStdString(b), Qt::CaseInsensitive);
}
} // namespace

TrackTableModel::TrackTableModel(QObject* parent)
    : QAbstractTableModel(parent) {
    refreshThemeIcons();
}

void TrackTableModel::refreshThemeIcons() {
    const auto& pal = themePalette();
    heartOn_ = makeVectorIcon(IconId::HeartFilled, pal.accent, 14);
    heartOff_ = makeVectorIcon(IconId::Heart, pal.textMuted, 14);
    if (!tracks_.empty()) {
        emit dataChanged(index(0, 0), index(static_cast<int>(tracks_.size()) - 1, ColCount - 1));
    }
}

void TrackTableModel::setTracks(std::vector<TrackRecord> tracks) {
    beginResetModel();
    tracks_ = std::move(tracks);
    endResetModel();
}

const TrackRecord* TrackTableModel::trackAt(int row) const {
    if (row < 0 || row >= static_cast<int>(tracks_.size())) return nullptr;
    return &tracks_[row];
}

void TrackTableModel::setFavoriteAt(int row, bool fav) {
    if (row < 0 || row >= static_cast<int>(tracks_.size())) return;
    tracks_[row].favorite = fav;
    emit dataChanged(index(row, ColFav), index(row, ColFav), {Qt::DecorationRole});
}

int TrackTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return static_cast<int>(tracks_.size());
}

int TrackTableModel::columnCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return ColCount;
}

QVariant TrackTableModel::data(const QModelIndex& idx, int role) const {
    if (!idx.isValid() || idx.row() < 0 || idx.row() >= static_cast<int>(tracks_.size())) {
        return {};
    }
    const auto& t = tracks_[idx.row()];
    const auto& pal = themePalette();

    if (role == Qt::DecorationRole && idx.column() == ColFav) {
        return t.favorite ? heartOn_ : heartOff_;
    }

    if (role == Qt::TextAlignmentRole) {
        switch (idx.column()) {
        case ColFav:
        case ColTrackNum:
        case ColDr:
            return static_cast<int>(Qt::AlignCenter);
        case ColLufs:
        case ColTime:
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        default:
            return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
        }
    }

    if (role == Qt::FontRole) {
        switch (idx.column()) {
        case ColTitle:
            return makeUiFont(13, QFont::Medium);
        case ColTrackNum:
        case ColFormat:
        case ColDr:
        case ColLufs:
        case ColTime:
            return makeMonoFont(11, false);
        default:
            return makeUiFont(12, QFont::Normal);
        }
    }

    if (role == Qt::ForegroundRole) {
        switch (idx.column()) {
        case ColTitle:
            return pal.textPrimary;
        case ColArtist:
        case ColAlbum:
        case ColTime:
            return pal.textSecondary;
        case ColFormat:
            return t.isHiRes() ? pal.textPrimary : pal.textMuted;
        case ColDr:
            if (t.dynamicRangeDb >= 11.0) return pal.accentBitPerfect;
            if (t.dynamicRangeDb > 0.1 && t.dynamicRangeDb < 7.0) return pal.accent;
            return pal.textMuted;
        default:
            return pal.textMuted;
        }
    }

    if (role == Qt::DisplayRole) {
        switch (idx.column()) {
        case ColFav:      return {};
        case ColTrackNum: return t.trackNumber > 0 ? QString::number(t.trackNumber) : QString();
        case ColTitle:    return QString::fromStdString(t.displayTitle());
        case ColArtist:   return QString::fromStdString(t.displayArtist());
        case ColAlbum:    return QString::fromStdString(t.displayAlbum());
        case ColFormat:   return QString::fromStdString(t.formatBadge());
        case ColDr:       return (t.dynamicRangeDb > 0.1)
                                     ? QString("DR%1").arg(static_cast<int>(std::round(t.dynamicRangeDb)))
                                     : QString("—");
        case ColLufs:     // Show "—" when track only has ReplayGain tag without an actual EBU R128 scan (0.0)
                          return (t.hasRgTrack && std::abs(t.integratedLufs) > 0.01)
                                     ? QString::number(t.integratedLufs, 'f', 1)
                                     : QString("—");
        case ColTime:     return formatTimeSec(t.durationSec);
        default:          return {};
        }
    }

    return {};
}

QVariant TrackTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal) return {};
    if (role == Qt::DisplayRole) {
        switch (section) {
        case ColFav:      return QString();
        case ColTrackNum: return QStringLiteral("#");
        case ColTitle:    return QStringLiteral("TITLE");
        case ColArtist:   return QStringLiteral("ARTIST");
        case ColAlbum:    return QStringLiteral("ALBUM");
        case ColFormat:   return QStringLiteral("FORMAT");
        case ColDr:       return QStringLiteral("DR");
        case ColLufs:     return QStringLiteral("LUFS");
        case ColTime:     return QStringLiteral("TIME");
        default:          return {};
        }
    }
    if (role == Qt::TextAlignmentRole) {
        switch (section) {
        case ColFav:
        case ColTrackNum:
        case ColDr:
            return static_cast<int>(Qt::AlignCenter);
        case ColLufs:
        case ColTime:
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        default:
            return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
        }
    }
    return {};
}

Qt::ItemFlags TrackTableModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags f = QAbstractTableModel::flags(index);
    if (index.isValid()) f |= Qt::ItemIsDragEnabled;
    return f;
}

QStringList TrackTableModel::mimeTypes() const {
    return {QStringLiteral("application/x-harmonious-track-key"),
            QStringLiteral("application/x-harmonious-track-keys")};
}

QMimeData* TrackTableModel::mimeData(const QModelIndexList& indexes) const {
    if (indexes.isEmpty()) return nullptr;
    QStringList keys;
    QSet<int> seenRows;
    for (const QModelIndex& idx : indexes) {
        if (!idx.isValid() || seenRows.contains(idx.row())) continue;
        seenRows.insert(idx.row());
        if (const TrackRecord* t = trackAt(idx.row())) {
            keys.push_back(QString::fromStdString(t->effectiveKey()));
        }
    }
    if (keys.isEmpty()) return nullptr;
    auto* md = new QMimeData();
    md->setData(QStringLiteral("application/x-harmonious-track-key"), keys.first().toUtf8());
    md->setData(QStringLiteral("application/x-harmonious-track-keys"), keys.join(QLatin1Char('\n')).toUtf8());
    return md;
}

void TrackTableModel::sort(int column, Qt::SortOrder order) {
    if (tracks_.size() < 2) return;
    emit layoutAboutToBeChanged();
    const bool asc = (order == Qt::AscendingOrder);

    auto tieBreak = [](const TrackRecord& a, const TrackRecord& b) {
        if (const int c = ciCompare(a.displayAlbum(), b.displayAlbum())) return c < 0;
        if (a.discNumber != b.discNumber) return a.discNumber < b.discNumber;
        if (a.trackNumber != b.trackNumber) return a.trackNumber < b.trackNumber;
        return ciCompare(a.displayTitle(), b.displayTitle()) < 0;
    };

    std::stable_sort(tracks_.begin(), tracks_.end(), [&](const TrackRecord& a, const TrackRecord& b) {
        int cmp = 0;
        switch (column) {
        case ColFav:
            cmp = (a.favorite == b.favorite) ? 0 : (a.favorite ? -1 : 1);
            break;
        case ColTrackNum:
            cmp = (a.trackNumber < b.trackNumber) ? -1 : (a.trackNumber > b.trackNumber ? 1 : 0);
            break;
        case ColTitle:
            cmp = ciCompare(a.displayTitle(), b.displayTitle());
            break;
        case ColArtist:
            cmp = ciCompare(a.displayArtist(), b.displayArtist());
            break;
        case ColAlbum:
            cmp = ciCompare(a.displayAlbum(), b.displayAlbum());
            break;
        case ColFormat: {
            const int64_t ra = formatSortRank(a);
            const int64_t rb = formatSortRank(b);
            cmp = (ra < rb) ? -1 : (ra > rb ? 1 : 0);
            break;
        }
        case ColDr:
            cmp = (a.dynamicRangeDb < b.dynamicRangeDb) ? -1 : (a.dynamicRangeDb > b.dynamicRangeDb ? 1 : 0);
            break;
        case ColLufs: {
            const double la = (a.hasRgTrack && std::abs(a.integratedLufs) > 0.01) ? a.integratedLufs : -999.0;
            const double lb = (b.hasRgTrack && std::abs(b.integratedLufs) > 0.01) ? b.integratedLufs : -999.0;
            cmp = (la < lb) ? -1 : (la > lb ? 1 : 0);
            break;
        }
        case ColTime:
            cmp = (a.durationSec < b.durationSec) ? -1 : (a.durationSec > b.durationSec ? 1 : 0);
            break;
        default:
            break;
        }
        if (cmp == 0) return tieBreak(a, b);
        return asc ? (cmp < 0) : (cmp > 0);
    });

    emit layoutChanged();
}

} // namespace harmonious::ui
