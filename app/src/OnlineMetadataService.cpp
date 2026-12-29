#include "OnlineMetadataService.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslSocket>
#include <QUrl>
#include <QUrlQuery>

#include <cmath>

namespace harmonious::ui {

namespace {
constexpr const char* kUserAgent = "Harmonious/3.0 (Linux Desktop Reference Audio Suite)";

QNetworkRequest makeRequest(const QUrl& url) {
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, QString::fromLatin1(kUserAgent));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(12000);
    return req;
}

QString cleanTerm(const std::string& s) {
    return QString::fromStdString(s).trimmed();
}
} // namespace

OnlineMetadataService::OnlineMetadataService(QObject* parent)
    : QObject(parent), nam_(new QNetworkAccessManager(this)) {}

void OnlineMetadataService::fetchLyrics(const TrackRecord& track) {
    if (!QSslSocket::supportsSsl()) {
        emit fetchFailed(track, "Lyrics",
            QString("TLS/SSL backend unavailable (active: %1).").arg(QSslSocket::activeBackend()));
        return;
    }
    const QString title = cleanTerm(track.displayTitle());
    const QString artist = cleanTerm(track.artist);
    if (title.isEmpty()) {
        emit fetchFailed(track, "Lyrics", "Track has no title.");
        return;
    }

    emit statusMessage(QString("Fetching lyrics for %1...").arg(title));

    QUrl url("https://lrclib.net/api/get");
    QUrlQuery q;
    q.addQueryItem("track_name", title);
    if (!artist.isEmpty()) q.addQueryItem("artist_name", artist);
    if (!track.album.empty()) q.addQueryItem("album_name", cleanTerm(track.album));
    if (track.durationSec > 1.0) q.addQueryItem("duration", QString::number(static_cast<int>(std::round(track.durationSec))));
    url.setQuery(q);

    QNetworkReply* reply = nam_->get(makeRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, track]() {
        reply->deleteLater();
        if (reply->error() == QNetworkReply::NoError) {
            const auto doc = QJsonDocument::fromJson(reply->readAll());
            if (doc.isObject()) {
                const auto o = doc.object();
                const QString synced = o["syncedLyrics"].toString().trimmed();
                const QString plain = o["plainLyrics"].toString().trimmed();
                if (!synced.isEmpty()) {
                    emit lyricsFetched(track, synced, true, "LRCLIB");
                    return;
                }
                if (!plain.isEmpty()) {
                    emit lyricsFetched(track, plain, false, "LRCLIB");
                    return;
                }
            }
        }
        fetchLyricsFallbackSearch(track);
    });
}

void OnlineMetadataService::fetchLyricsFallbackSearch(const TrackRecord& track) {
    const QString term = (cleanTerm(track.artist) + " " + cleanTerm(track.displayTitle())).trimmed();
    QUrl url("https://lrclib.net/api/search");
    QUrlQuery q;
    q.addQueryItem("q", term);
    url.setQuery(q);

    QNetworkReply* reply = nam_->get(makeRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, track]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            emit fetchFailed(track, "Lyrics", reply->errorString());
            return;
        }
        const auto doc = QJsonDocument::fromJson(reply->readAll());
        if (!doc.isArray() || doc.array().isEmpty()) {
            emit fetchFailed(track, "Lyrics", "No lyrics found on LRCLIB.");
            return;
        }
        // Prefer first synced match, else first plain match
        QString bestPlain;
        for (const auto& v : doc.array()) {
            const auto o = v.toObject();
            const QString synced = o["syncedLyrics"].toString().trimmed();
            if (!synced.isEmpty()) {
                emit lyricsFetched(track, synced, true, "LRCLIB");
                return;
            }
            if (bestPlain.isEmpty()) {
                bestPlain = o["plainLyrics"].toString().trimmed();
            }
        }
        if (!bestPlain.isEmpty()) {
            emit lyricsFetched(track, bestPlain, false, "LRCLIB");
            return;
        }
        emit fetchFailed(track, "Lyrics", "No lyrics text returned.");
    });
}

void OnlineMetadataService::fetchArtwork(const TrackRecord& track) {
    if (!QSslSocket::supportsSsl()) {
        emit fetchFailed(track, "Artwork",
            QString("TLS/SSL backend unavailable (active: %1).").arg(QSslSocket::activeBackend()));
        return;
    }
    const QString artist = cleanTerm(track.artist.empty() ? track.albumArtist : track.artist);
    const QString album = cleanTerm(track.album.empty() ? track.displayTitle() : track.album);
    emit statusMessage(QString("Searching artwork for %1...").arg(album));

    QString lucene;
    if (!album.isEmpty()) lucene += QString("release:\"%1\"").arg(album);
    if (!artist.isEmpty()) {
        if (!lucene.isEmpty()) lucene += " AND ";
        lucene += QString("artist:\"%1\"").arg(artist);
    }

    QUrl url("https://musicbrainz.org/ws/2/release/");
    QUrlQuery q;
    q.addQueryItem("query", lucene);
    q.addQueryItem("fmt", "json");
    q.addQueryItem("limit", "3");
    url.setQuery(q);

    QNetworkReply* reply = nam_->get(makeRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, track]() {
        reply->deleteLater();
        if (reply->error() == QNetworkReply::NoError) {
            const auto doc = QJsonDocument::fromJson(reply->readAll());
            const auto releases = doc.object()["releases"].toArray();
            if (!releases.isEmpty()) {
                const QString mbid = releases.first().toObject()["id"].toString();
                if (!mbid.isEmpty()) {
                    const QString caaUrl = QString("https://coverartarchive.org/release/%1/front-500").arg(mbid);
                    downloadArtworkUrl(track, caaUrl, "Cover Art Archive", true);
                    return;
                }
            }
        }
        fetchArtworkFromItunes(track);
    });
}

void OnlineMetadataService::fetchArtworkFromItunes(const TrackRecord& track) {
    const QString term = (cleanTerm(track.artist) + " " + cleanTerm(track.album.empty() ? track.displayTitle() : track.album)).trimmed();
    QUrl url("https://itunes.apple.com/search");
    QUrlQuery q;
    q.addQueryItem("entity", "album");
    q.addQueryItem("limit", "3");
    q.addQueryItem("term", term);
    url.setQuery(q);

    QNetworkReply* reply = nam_->get(makeRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, track]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            emit fetchFailed(track, "Artwork", reply->errorString());
            return;
        }
        const auto doc = QJsonDocument::fromJson(reply->readAll());
        const auto results = doc.object()["results"].toArray();
        if (results.isEmpty()) {
            emit fetchFailed(track, "Artwork", "No matching cover art found.");
            return;
        }
        QString artUrl = results.first().toObject()["artworkUrl100"].toString();
        if (artUrl.isEmpty()) {
            emit fetchFailed(track, "Artwork", "Artwork URL unavailable.");
            return;
        }
        artUrl.replace("100x100bb", "600x600bb");
        downloadArtworkUrl(track, artUrl, "iTunes Cover", false);
    });
}

void OnlineMetadataService::downloadArtworkUrl(const TrackRecord& track, const QString& urlStr,
                                               const QString& source, bool fallbackItunesOnFail) {
    QNetworkReply* reply = nam_->get(makeRequest(QUrl(urlStr)));
    connect(reply, &QNetworkReply::finished, this, [this, reply, track, source, fallbackItunesOnFail]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            if (fallbackItunesOnFail) {
                fetchArtworkFromItunes(track);
            } else {
                emit fetchFailed(track, "Artwork", reply->errorString());
            }
            return;
        }
        const QByteArray bytes = reply->readAll();
        if (bytes.size() < 256) {
            if (fallbackItunesOnFail) fetchArtworkFromItunes(track);
            else emit fetchFailed(track, "Artwork", "Downloaded image is empty or invalid.");
            return;
        }
        QString mime = reply->header(QNetworkRequest::ContentTypeHeader).toString().section(';', 0, 0).trimmed();
        if (mime.isEmpty()) mime = bytes.startsWith("\x89PNG") ? "image/png" : "image/jpeg";
        emit artworkFetched(track, bytes, mime, source);
    });
}

void OnlineMetadataService::fetchMetadataCandidates(const TrackRecord& track) {
    if (!QSslSocket::supportsSsl()) {
        emit fetchFailed(track, "Metadata",
            QString("TLS/SSL backend unavailable (active: %1).").arg(QSslSocket::activeBackend()));
        return;
    }
    const QString title = cleanTerm(track.displayTitle());
    const QString artist = cleanTerm(track.artist);
    emit statusMessage(QString("Searching MusicBrainz for %1...").arg(title));

    QString lucene = QString("recording:\"%1\"").arg(title);
    if (!artist.isEmpty()) lucene += QString(" AND artist:\"%1\"").arg(artist);

    QUrl url("https://musicbrainz.org/ws/2/recording/");
    QUrlQuery q;
    q.addQueryItem("query", lucene);
    q.addQueryItem("fmt", "json");
    q.addQueryItem("limit", "6");
    url.setQuery(q);

    QNetworkReply* reply = nam_->get(makeRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, track]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            emit fetchFailed(track, "Metadata", reply->errorString());
            return;
        }
        const auto doc = QJsonDocument::fromJson(reply->readAll());
        const auto recs = doc.object()["recordings"].toArray();
        std::vector<MetadataCandidate> out;
        for (const auto& rv : recs) {
            const auto ro = rv.toObject();
            MetadataCandidate c;
            c.title = ro["title"].toString();
            c.score = ro["score"].toInt();

            QStringList artists;
            for (const auto& av : ro["artist-credit"].toArray()) {
                const auto ao = av.toObject();
                const QString n = ao["name"].toString();
                if (!n.isEmpty()) artists << n;
            }
            c.artist = artists.join(", ");
            c.albumArtist = artists.isEmpty() ? QString() : artists.first();

            const auto rels = ro["releases"].toArray();
            if (!rels.isEmpty()) {
                const auto rel = rels.first().toObject();
                c.album = rel["title"].toString();
                const QString date = rel["date"].toString();
                if (date.size() >= 4) c.year = date.left(4).toInt();
                const auto media = rel["media"].toArray();
                if (!media.isEmpty()) {
                    const auto tracks = media.first().toObject()["track"].toArray();
                    if (!tracks.isEmpty()) {
                        c.trackNumber = tracks.first().toObject()["number"].toString().toInt();
                    }
                }
            }

            const auto tags = ro["tags"].toArray();
            if (!tags.isEmpty()) {
                c.genre = tags.first().toObject()["name"].toString();
                if (!c.genre.isEmpty()) c.genre[0] = c.genre[0].toUpper();
            }
            out.push_back(std::move(c));
        }

        if (out.empty()) {
            emit fetchFailed(track, "Metadata", "No matching MusicBrainz recordings found.");
            return;
        }
        emit metadataCandidatesFetched(track, out);
    });
}

} // namespace harmonious::ui
