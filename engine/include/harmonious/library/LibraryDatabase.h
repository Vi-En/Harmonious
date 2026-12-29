#pragma once

#include "harmonious/library/TrackMetadata.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct sqlite3;

namespace harmonious {

struct PlaylistInfo {
    int64_t id = 0;
    std::string name;
    int trackCount = 0;
};

struct DspPresetRecord {
    int64_t id = 0;
    std::string name;
    std::string json;
};

struct TrackAnalysisRecord {
    std::string segmentKey;
    double bpm = 0.0;
    int musicalKey = -1;
    double confidence = 0.0;
    double firstBeatSec = 0.0;
};

struct RemixPresetRecord {
    int64_t id = 0;
    std::string name;
    std::string json;
};

struct BookmarkRecord {
    int64_t id = 0;
    std::string segmentKey;
    std::string trackTitle;
    double positionSec = 0.0;
    std::string note;
    int64_t createdAt = 0;
};

struct CollectionStats {
    int totalTracks = 0;
    int totalAlbums = 0;
    int totalArtists = 0;
    int hiResTracks = 0;
    int cueTracks = 0;
    double totalDurationSec = 0.0;
    int64_t totalDiskBytes = 0;
};

struct LibraryRefreshStats {
    int totalTracks = 0;
    int added = 0;
    int updated = 0;
    int removed = 0;
};

class LibraryDatabase {
public:
    LibraryDatabase() = default;
    ~LibraryDatabase();

    LibraryDatabase(const LibraryDatabase&) = delete;
    LibraryDatabase& operator=(const LibraryDatabase&) = delete;

    bool open(const std::string& dbPath, std::string* error = nullptr);
    void close();
    bool isOpen() const { return db_ != nullptr; }

    // Watched folders
    bool addWatchedFolder(const std::string& folderPath);
    bool removeWatchedFolder(const std::string& folderPath);
    std::vector<std::string> watchedFolders() const;

    // Scanning (supports standalone .cue sheets & embedded CUESHEET tags without duplicating album images)
    int scanFolder(const std::string& folderPath,
                   const std::function<void(int scanned, const std::string& path)>& progress = nullptr);
    int scanAllFolders(const std::function<void(int scanned, const std::string& path)>& progress = nullptr);
    LibraryRefreshStats refreshLibrary(const std::function<void(int scanned, const std::string& path)>& progress = nullptr);
    bool upsertTrack(const TrackRecord& track);
    bool updateTrackMetadata(const TrackRecord& track);
    bool updateLoudness(const std::string& path, double integratedLufs, double truePeakDbtp, double rgGainDb, double rgPeak);
    bool updateLoudnessAndDr(const std::string& segmentKey, double integratedLufs, double truePeakDbtp,
                             double rgGainDb, double rgPeak, double dynamicRangeDb);
    bool updateAlbumLoudness(const std::string& album, const std::string& albumArtist,
                             double rgAlbumGainDb, double rgAlbumPeak);
    bool setFavorite(int64_t trackId, bool favorite);
    bool incrementPlayCount(const std::string& segmentKeyOrPath);
    bool deleteTrack(const std::string& segmentKey);
    bool deleteTracksByPath(const std::string& path);

    // Waveform cache (BLOB)
    bool saveWaveform(const std::string& segmentKey,
                      const std::vector<uint8_t>& peaks,
                      const std::vector<uint8_t>& rms);
    bool loadWaveform(const std::string& segmentKey,
                      std::vector<uint8_t>& peaks,
                      std::vector<uint8_t>& rms) const;

    // Queries
    std::vector<TrackRecord> allTracks() const;
    std::vector<TrackRecord> searchTracks(const std::string& query) const;
    std::vector<TrackRecord> hiResTracks() const;
    std::vector<AlbumSummary> albums() const;
    std::vector<TrackRecord> tracksByAlbum(const std::string& album, const std::string& albumArtist = "") const;
    std::vector<std::string> artists() const;
    std::vector<TrackRecord> tracksByArtist(const std::string& artist) const;
    std::vector<std::string> composers() const;
    std::vector<TrackRecord> tracksByComposer(const std::string& composer) const;
    std::vector<std::string> genres() const;
    std::vector<TrackRecord> tracksByGenre(const std::string& genre) const;
    std::vector<TrackRecord> favoriteTracks() const;
    std::vector<TrackRecord> recentlyPlayedTracks(int limit = 50) const;
    std::vector<TrackRecord> tracksInFolder(const std::string& folderPrefix) const;
    bool trackByPath(const std::string& path, TrackRecord& out) const;
    bool trackBySegmentKey(const std::string& segmentKey, TrackRecord& out) const;
    int trackCount() const;
    CollectionStats collectionStats() const;

    // Playlists (strictly local files only in importM3u)
    int64_t createPlaylist(const std::string& name);
    bool deletePlaylist(int64_t playlistId);
    std::vector<PlaylistInfo> playlists() const;
    bool addToPlaylist(int64_t playlistId, int64_t trackId);
    bool removeFromPlaylist(int64_t playlistId, int position);
    bool replacePlaylistItems(int64_t playlistId, const std::vector<int64_t>& trackIds);
    std::vector<TrackRecord> playlistTracks(int64_t playlistId) const;
    int64_t importM3u(const std::string& m3uPath, const std::string& playlistName = "");
    bool exportM3u(int64_t playlistId, const std::string& m3uPath) const;

    // DSP Presets
    bool saveDspPreset(const std::string& name, const std::string& json);
    bool deleteDspPreset(const std::string& name);
    std::vector<DspPresetRecord> loadDspPresets() const;

    // Track BPM/Key Analysis Cache
    bool saveTrackAnalysis(const TrackAnalysisRecord& rec);
    bool loadTrackAnalysis(const std::string& segmentKey, TrackAnalysisRecord& out) const;

    // Non-destructive Remix Studio Presets
    bool saveRemixPreset(const std::string& name, const std::string& json);
    bool deleteRemixPreset(const std::string& name);
    std::vector<RemixPresetRecord> loadRemixPresets() const;

    // Bookmarks (offline timestamp markers for long tracks/classical/mixes)
    int64_t addBookmark(const std::string& segmentKey, const std::string& trackTitle,
                        double positionSec, const std::string& note = "");
    std::vector<BookmarkRecord> bookmarks() const;
    bool deleteBookmark(int64_t id);

    // Unlimited SQLite queue persistence (replaces 200-item JSON cap)
    bool saveQueueState(const std::vector<std::string>& segmentKeys, int currentIndex, double positionSec);
    bool loadQueueState(std::vector<std::string>& segmentKeys, int& currentIndex, double& positionSec) const;

private:
    bool initSchema(std::string* error);
    bool migrateIfNeeded();
    bool hasColumn(const char* table, const char* col) const;
    bool exec(const char* sql) const;

    sqlite3* db_ = nullptr;
};

} // namespace harmonious
