#pragma once

#include "harmonious/library/TrackMetadata.h"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <vector>

class QNetworkAccessManager;

namespace harmonious::ui {

struct MetadataCandidate {
    QString title;
    QString artist;
    QString albumArtist;
    QString album;
    QString genre;
    int year = 0;
    int trackNumber = 0;
    int score = 0;
    QString source = QStringLiteral("MusicBrainz");
};

// Fully asynchronous online metadata, synced lyrics (LRCLIB), and artwork (CAA / iTunes) fetcher.
class OnlineMetadataService : public QObject {
    Q_OBJECT
public:
    explicit OnlineMetadataService(QObject* parent = nullptr);

    void fetchLyrics(const TrackRecord& track);
    void fetchArtwork(const TrackRecord& track);
    void fetchMetadataCandidates(const TrackRecord& track);

signals:
    void statusMessage(const QString& msg);
    void lyricsFetched(const harmonious::TrackRecord& track, const QString& text, bool synced, const QString& source);
    void artworkFetched(const harmonious::TrackRecord& track, const QByteArray& imageBytes, const QString& mimeType, const QString& source);
    void metadataCandidatesFetched(const harmonious::TrackRecord& track, const std::vector<harmonious::ui::MetadataCandidate>& candidates);
    void fetchFailed(const harmonious::TrackRecord& track, const QString& kind, const QString& reason);

private:
    void fetchLyricsFallbackSearch(const TrackRecord& track);
    void downloadArtworkUrl(const TrackRecord& track, const QString& url, const QString& source, bool fallbackItunesOnFail);
    void fetchArtworkFromItunes(const TrackRecord& track);

    QNetworkAccessManager* nam_ = nullptr;
};

} // namespace harmonious::ui
