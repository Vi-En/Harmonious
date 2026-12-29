#include "harmonious/library/LibraryDatabase.h"
#include "harmonious/library/CueSheetParser.h"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace harmonious {

namespace {

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string colText(sqlite3_stmt* st, int col) {
    const unsigned char* p = sqlite3_column_text(st, col);
    return p ? reinterpret_cast<const char*>(p) : std::string();
}

TrackRecord readTrackRow(sqlite3_stmt* st) {
    TrackRecord r;
    r.id = sqlite3_column_int64(st, 0);
    r.segmentKey = colText(st, 1);
    r.path = colText(st, 2);
    r.title = colText(st, 3);
    r.artist = colText(st, 4);
    r.albumArtist = colText(st, 5);
    r.album = colText(st, 6);
    r.composer = colText(st, 7);
    r.genre = colText(st, 8);
    r.trackNumber = sqlite3_column_int(st, 9);
    r.discNumber = sqlite3_column_int(st, 10);
    r.year = sqlite3_column_int(st, 11);
    r.startSec = sqlite3_column_double(st, 12);
    r.endSec = sqlite3_column_double(st, 13);
    r.durationSec = sqlite3_column_double(st, 14);
    r.isCueTrack = sqlite3_column_int(st, 15) != 0;
    r.cueSourcePath = colText(st, 16);
    r.sampleRate = static_cast<uint32_t>(sqlite3_column_int(st, 17));
    r.bitDepth = static_cast<uint32_t>(sqlite3_column_int(st, 18));
    r.channels = static_cast<uint32_t>(sqlite3_column_int(st, 19));
    r.bitrateKbps = sqlite3_column_int(st, 20);
    r.codec = colText(st, 21);
    r.fileSize = sqlite3_column_int64(st, 22);
    r.mtime = sqlite3_column_int64(st, 23);
    r.hasRgTrack = sqlite3_column_int(st, 24) != 0;
    r.rgTrackGainDb = sqlite3_column_double(st, 25);
    r.rgTrackPeak = sqlite3_column_double(st, 26);
    r.hasRgAlbum = sqlite3_column_int(st, 27) != 0;
    r.rgAlbumGainDb = sqlite3_column_double(st, 28);
    r.rgAlbumPeak = sqlite3_column_double(st, 29);
    r.integratedLufs = sqlite3_column_double(st, 30);
    r.truePeakDbtp = sqlite3_column_double(st, 31);
    r.dynamicRangeDb = sqlite3_column_double(st, 32);
    r.favorite = sqlite3_column_int(st, 33) != 0;
    r.playCount = sqlite3_column_int(st, 34);
    r.addedAt = sqlite3_column_int64(st, 35);
    return r;
}

const char* kSelectTrackCols =
    "SELECT t.id, t.segment_key, t.path, t.title, t.artist, t.album_artist, t.album, t.composer, t.genre, "
    "t.track_number, t.disc_number, t.year, t.start_sec, t.end_sec, t.duration_sec, t.is_cue_track, "
    "t.cue_source_path, t.sample_rate, t.bit_depth, t.channels, t.bitrate_kbps, t.codec, t.file_size, "
    "t.mtime, t.has_rg_track, t.rg_track_gain, t.rg_track_peak, t.has_rg_album, t.rg_album_gain, "
    "t.rg_album_peak, t.integrated_lufs, t.true_peak_dbtp, t.dynamic_range_db, "
    "t.favorite, t.play_count, t.added_at FROM tracks t ";

} // namespace

LibraryDatabase::~LibraryDatabase() {
    close();
}

bool LibraryDatabase::open(const std::string& dbPath, std::string* error) {
    close();
    if (dbPath != ":memory:") {
        std::error_code ec;
        const fs::path parent = fs::path(dbPath).parent_path();
        if (!parent.empty()) fs::create_directories(parent, ec);
    }

    if (sqlite3_open(dbPath.c_str(), &db_) != SQLITE_OK) {
        if (error) *error = db_ ? sqlite3_errmsg(db_) : "Failed to open SQLite database";
        close();
        return false;
    }

    sqlite3_busy_timeout(db_, 3000);
    exec("PRAGMA journal_mode=WAL;");
    exec("PRAGMA foreign_keys=ON;");
    return initSchema(error);
}

void LibraryDatabase::close() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool LibraryDatabase::exec(const char* sql) const {
    if (!db_) return false;
    char* err = nullptr;
    const int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}

bool LibraryDatabase::hasColumn(const char* table, const char* col) const {
    std::string sql = std::string("PRAGMA table_info(") + table + ");";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return false;
    bool found = false;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (colText(st, 1) == col) {
            found = true;
            break;
        }
    }
    sqlite3_finalize(st);
    return found;
}

bool LibraryDatabase::migrateIfNeeded() {
    // Check if Phase 1 tracks table exists without segment_key
    sqlite3_stmt* st = nullptr;
    bool tableExists = false;
    if (sqlite3_prepare_v2(db_, "SELECT name FROM sqlite_master WHERE type='table' AND name='tracks';",
                           -1, &st, nullptr) == SQLITE_OK) {
        tableExists = (sqlite3_step(st) == SQLITE_ROW);
        sqlite3_finalize(st);
    }
    if (!tableExists) return true;
    if (hasColumn("tracks", "segment_key")) {
        // Incremental column migrations for existing v3 databases
        if (!hasColumn("track_analysis", "first_beat_sec")) {
            exec("ALTER TABLE track_analysis ADD COLUMN first_beat_sec REAL DEFAULT 0;");
        }
        return true;
    }

    // Migrate Phase 1 tracks -> Phase 2 schema preserving all rows
    exec("PRAGMA foreign_keys=OFF;");
    exec("BEGIN TRANSACTION;");
    exec("ALTER TABLE tracks RENAME TO tracks_old_v1;");
    const char* newTable =
        "CREATE TABLE tracks ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  segment_key TEXT UNIQUE NOT NULL,"
        "  path TEXT NOT NULL,"
        "  title TEXT, artist TEXT, album_artist TEXT, album TEXT, composer TEXT, genre TEXT,"
        "  track_number INTEGER DEFAULT 0, disc_number INTEGER DEFAULT 0, year INTEGER DEFAULT 0,"
        "  start_sec REAL DEFAULT 0, end_sec REAL DEFAULT 0, duration_sec REAL DEFAULT 0,"
        "  is_cue_track INTEGER DEFAULT 0, cue_source_path TEXT DEFAULT '',"
        "  sample_rate INTEGER DEFAULT 0, bit_depth INTEGER DEFAULT 0,"
        "  channels INTEGER DEFAULT 0, bitrate_kbps INTEGER DEFAULT 0, codec TEXT,"
        "  file_size INTEGER DEFAULT 0, mtime INTEGER DEFAULT 0,"
        "  has_rg_track INTEGER DEFAULT 0, rg_track_gain REAL DEFAULT 0, rg_track_peak REAL DEFAULT 1,"
        "  has_rg_album INTEGER DEFAULT 0, rg_album_gain REAL DEFAULT 0, rg_album_peak REAL DEFAULT 1,"
        "  integrated_lufs REAL DEFAULT 0, true_peak_dbtp REAL DEFAULT 0, dynamic_range_db REAL DEFAULT 0,"
        "  favorite INTEGER DEFAULT 0, play_count INTEGER DEFAULT 0, added_at INTEGER DEFAULT 0"
        ");";
    const bool ok = exec(newTable)
        && exec("INSERT INTO tracks (id, segment_key, path, title, artist, album_artist, album, composer, genre, "
                "track_number, disc_number, year, duration_sec, sample_rate, bit_depth, channels, bitrate_kbps, "
                "codec, file_size, mtime, has_rg_track, rg_track_gain, rg_track_peak, has_rg_album, rg_album_gain, "
                "rg_album_peak, integrated_lufs, true_peak_dbtp, favorite, play_count, added_at) "
                "SELECT id, path, path, title, artist, album_artist, album, composer, genre, "
                "track_number, disc_number, year, duration_sec, sample_rate, bit_depth, channels, bitrate_kbps, "
                "codec, file_size, mtime, has_rg_track, rg_track_gain, rg_track_peak, has_rg_album, rg_album_gain, "
                "rg_album_peak, integrated_lufs, true_peak_dbtp, favorite, play_count, added_at FROM tracks_old_v1;")
        && exec("DROP TABLE tracks_old_v1;");
    exec(ok ? "COMMIT;" : "ROLLBACK;");
    exec("PRAGMA foreign_keys=ON;");
    return ok;
}

bool LibraryDatabase::initSchema(std::string* error) {
    if (!migrateIfNeeded()) {
        if (error) *error = "Failed to migrate existing library database schema.";
        return false;
    }

    const char* schema =
        "CREATE TABLE IF NOT EXISTS tracks ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  segment_key TEXT UNIQUE NOT NULL,"
        "  path TEXT NOT NULL,"
        "  title TEXT, artist TEXT, album_artist TEXT, album TEXT, composer TEXT, genre TEXT,"
        "  track_number INTEGER DEFAULT 0, disc_number INTEGER DEFAULT 0, year INTEGER DEFAULT 0,"
        "  start_sec REAL DEFAULT 0, end_sec REAL DEFAULT 0, duration_sec REAL DEFAULT 0,"
        "  is_cue_track INTEGER DEFAULT 0, cue_source_path TEXT DEFAULT '',"
        "  sample_rate INTEGER DEFAULT 0, bit_depth INTEGER DEFAULT 0,"
        "  channels INTEGER DEFAULT 0, bitrate_kbps INTEGER DEFAULT 0, codec TEXT,"
        "  file_size INTEGER DEFAULT 0, mtime INTEGER DEFAULT 0,"
        "  has_rg_track INTEGER DEFAULT 0, rg_track_gain REAL DEFAULT 0, rg_track_peak REAL DEFAULT 1,"
        "  has_rg_album INTEGER DEFAULT 0, rg_album_gain REAL DEFAULT 0, rg_album_peak REAL DEFAULT 1,"
        "  integrated_lufs REAL DEFAULT 0, true_peak_dbtp REAL DEFAULT 0, dynamic_range_db REAL DEFAULT 0,"
        "  favorite INTEGER DEFAULT 0, play_count INTEGER DEFAULT 0, added_at INTEGER DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_tracks_path ON tracks(path);"
        "CREATE INDEX IF NOT EXISTS idx_tracks_album ON tracks(album);"
        "CREATE INDEX IF NOT EXISTS idx_tracks_artist ON tracks(artist);"
        "CREATE TABLE IF NOT EXISTS track_waveforms ("
        "  segment_key TEXT PRIMARY KEY,"
        "  peaks BLOB,"
        "  rms BLOB"
        ");"
        "CREATE TABLE IF NOT EXISTS watched_folders ("
        "  path TEXT PRIMARY KEY"
        ");"
        "CREATE TABLE IF NOT EXISTS playlists ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  name TEXT UNIQUE NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS playlist_items ("
        "  playlist_id INTEGER NOT NULL,"
        "  position INTEGER NOT NULL,"
        "  track_id INTEGER NOT NULL,"
        "  FOREIGN KEY(playlist_id) REFERENCES playlists(id) ON DELETE CASCADE,"
        "  FOREIGN KEY(track_id) REFERENCES tracks(id) ON DELETE CASCADE"
        ");"
        "CREATE TABLE IF NOT EXISTS dsp_presets ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  name TEXT UNIQUE NOT NULL,"
        "  json TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS bookmarks ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  segment_key TEXT NOT NULL,"
        "  track_title TEXT,"
        "  position_sec REAL NOT NULL,"
        "  note TEXT,"
        "  created_at INTEGER DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS track_analysis ("
        "  segment_key TEXT PRIMARY KEY,"
        "  bpm REAL DEFAULT 0,"
        "  musical_key INTEGER DEFAULT -1,"
        "  confidence REAL DEFAULT 0,"
        "  first_beat_sec REAL DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS queue_state ("
        "  position INTEGER PRIMARY KEY,"
        "  segment_key TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS queue_meta ("
        "  id INTEGER PRIMARY KEY CHECK (id = 1),"
        "  current_index INTEGER DEFAULT -1,"
        "  position_sec REAL DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS remix_presets ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  name TEXT UNIQUE NOT NULL,"
        "  json TEXT NOT NULL"
        ");";

    if (!exec(schema)) {
        if (error) *error = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool LibraryDatabase::addWatchedFolder(const std::string& folderPath) {
    if (!db_ || folderPath.empty()) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "INSERT OR IGNORE INTO watched_folders(path) VALUES(?);", -1, &st, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_text(st, 1, folderPath.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::removeWatchedFolder(const std::string& folderPath) {
    if (!db_) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM watched_folders WHERE path=?;", -1, &st, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_text(st, 1, folderPath.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

std::vector<std::string> LibraryDatabase::watchedFolders() const {
    std::vector<std::string> out;
    if (!db_) return out;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT path FROM watched_folders ORDER BY path;", -1, &st, nullptr) != SQLITE_OK)
        return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        out.push_back(colText(st, 0));
    }
    sqlite3_finalize(st);
    return out;
}

bool LibraryDatabase::upsertTrack(const TrackRecord& r) {
    if (!db_ || r.path.empty()) return false;
    const std::string key = r.effectiveKey();
    const char* sql =
        "INSERT INTO tracks (segment_key, path, title, artist, album_artist, album, composer, genre, "
        "track_number, disc_number, year, start_sec, end_sec, duration_sec, is_cue_track, cue_source_path, "
        "sample_rate, bit_depth, channels, bitrate_kbps, codec, file_size, mtime, "
        "has_rg_track, rg_track_gain, rg_track_peak, has_rg_album, rg_album_gain, rg_album_peak, "
        "integrated_lufs, true_peak_dbtp, dynamic_range_db, added_at) "
        "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
        "ON CONFLICT(segment_key) DO UPDATE SET "
        "path=excluded.path, title=excluded.title, artist=excluded.artist, album_artist=excluded.album_artist, "
        "album=excluded.album, composer=excluded.composer, genre=excluded.genre, "
        "track_number=excluded.track_number, disc_number=excluded.disc_number, year=excluded.year, "
        "start_sec=excluded.start_sec, end_sec=excluded.end_sec, duration_sec=excluded.duration_sec, "
        "is_cue_track=excluded.is_cue_track, cue_source_path=excluded.cue_source_path, "
        "sample_rate=excluded.sample_rate, bit_depth=excluded.bit_depth, channels=excluded.channels, "
        "bitrate_kbps=excluded.bitrate_kbps, codec=excluded.codec, file_size=excluded.file_size, mtime=excluded.mtime, "
        "has_rg_track=CASE WHEN excluded.has_rg_track=1 THEN 1 ELSE tracks.has_rg_track END, "
        "rg_track_gain=CASE WHEN excluded.has_rg_track=1 THEN excluded.rg_track_gain ELSE tracks.rg_track_gain END, "
        "rg_track_peak=CASE WHEN excluded.has_rg_track=1 THEN excluded.rg_track_peak ELSE tracks.rg_track_peak END, "
        "has_rg_album=CASE WHEN excluded.has_rg_album=1 THEN 1 ELSE tracks.has_rg_album END, "
        "rg_album_gain=CASE WHEN excluded.has_rg_album=1 THEN excluded.rg_album_gain ELSE tracks.rg_album_gain END, "
        "rg_album_peak=CASE WHEN excluded.has_rg_album=1 THEN excluded.rg_album_peak ELSE tracks.rg_album_peak END;";

    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    int idx = 1;
    sqlite3_bind_text(st, idx++, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.path.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.artist.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.albumArtist.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.album.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.composer.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.genre.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, idx++, r.trackNumber);
    sqlite3_bind_int(st, idx++, r.discNumber);
    sqlite3_bind_int(st, idx++, r.year);
    sqlite3_bind_double(st, idx++, r.startSec);
    sqlite3_bind_double(st, idx++, r.endSec);
    sqlite3_bind_double(st, idx++, r.durationSec);
    sqlite3_bind_int(st, idx++, r.isCueTrack ? 1 : 0);
    sqlite3_bind_text(st, idx++, r.cueSourcePath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, idx++, static_cast<int>(r.sampleRate));
    sqlite3_bind_int(st, idx++, static_cast<int>(r.bitDepth));
    sqlite3_bind_int(st, idx++, static_cast<int>(r.channels));
    sqlite3_bind_int(st, idx++, r.bitrateKbps);
    sqlite3_bind_text(st, idx++, r.codec.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, idx++, r.fileSize);
    sqlite3_bind_int64(st, idx++, r.mtime);
    sqlite3_bind_int(st, idx++, r.hasRgTrack ? 1 : 0);
    sqlite3_bind_double(st, idx++, r.rgTrackGainDb);
    sqlite3_bind_double(st, idx++, r.rgTrackPeak);
    sqlite3_bind_int(st, idx++, r.hasRgAlbum ? 1 : 0);
    sqlite3_bind_double(st, idx++, r.rgAlbumGainDb);
    sqlite3_bind_double(st, idx++, r.rgAlbumPeak);
    sqlite3_bind_double(st, idx++, r.integratedLufs);
    sqlite3_bind_double(st, idx++, r.truePeakDbtp);
    sqlite3_bind_double(st, idx++, r.dynamicRangeDb);
    sqlite3_bind_int64(st, idx++, static_cast<int64_t>(std::time(nullptr)));

    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::updateTrackMetadata(const TrackRecord& r) {
    if (!db_) return false;
    const std::string key = r.effectiveKey();
    sqlite3_stmt* st = nullptr;
    const char* sql =
        "UPDATE tracks SET title=?, artist=?, album_artist=?, album=?, composer=?, genre=?, "
        "year=?, track_number=?, disc_number=? WHERE segment_key=?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    int idx = 1;
    sqlite3_bind_text(st, idx++, r.title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.artist.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.albumArtist.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.album.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.composer.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, idx++, r.genre.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, idx++, r.year);
    sqlite3_bind_int(st, idx++, r.trackNumber);
    sqlite3_bind_int(st, idx++, r.discNumber);
    sqlite3_bind_text(st, idx++, key.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

int LibraryDatabase::scanFolder(const std::string& folderPath,
                                const std::function<void(int, const std::string&)>& progress) {
    if (!db_) return 0;
    std::error_code ec;
    if (!fs::is_directory(folderPath, ec)) return 0;

    std::vector<std::string> cueFiles;
    std::vector<std::string> audioFiles;
    for (auto it = fs::recursive_directory_iterator(
             folderPath, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); ++it) {
        if (ec) { ec.clear(); continue; }
        if (!it->is_regular_file(ec)) continue;
        const std::string p = it->path().string();
        const std::string ext = toLower(it->path().extension().string());
        if (ext == ".cue") cueFiles.push_back(p);
        else if (MetadataReader::isSupportedAudioExtension(p)) audioFiles.push_back(p);
    }

    int count = 0;
    std::set<std::string> cueBackedImages;

    exec("BEGIN TRANSACTION;");

    // Pass 1: Index standalone .cue files first so referenced monolithic album images aren't duplicated
    for (const auto& cuePath : cueFiles) {
        std::vector<std::string> refs;
        const auto tracks = CueSheetParser::parseFile(cuePath, &refs);
        for (const auto& img : refs) cueBackedImages.insert(img);
        for (const auto& tr : tracks) {
            if (upsertTrack(tr)) {
                ++count;
                if (progress) progress(count, tr.effectiveKey());
            }
        }
    }

    // Pass 2: Index audio files (skipping images already expanded by a .cue sheet)
    for (const auto& audioPath : audioFiles) {
        std::string canon = audioPath;
        if (auto c = fs::canonical(audioPath, ec); !ec) canon = c.string();
        else ec.clear();
        if (cueBackedImages.count(canon) > 0) continue;

        // Check embedded CUESHEET tag on lossless images
        const std::string ext = toLower(fs::path(canon).extension().string());
        if (ext == ".flac" || ext == ".wv" || ext == ".ape" || ext == ".mka") {
            const std::string embCue = MetadataReader::readEmbeddedCueSheet(canon);
            if (!embCue.empty()) {
                const auto tracks = CueSheetParser::parseEmbedded(embCue, canon);
                if (!tracks.empty()) {
                    for (const auto& tr : tracks) {
                        if (upsertTrack(tr)) {
                            ++count;
                            if (progress) progress(count, tr.effectiveKey());
                        }
                    }
                    continue;
                }
            }
        }

        TrackRecord rec;
        if (MetadataReader::readFile(canon, rec)) {
            if (upsertTrack(rec)) {
                ++count;
                if (progress) progress(count, rec.effectiveKey());
            }
        }
    }

    exec("COMMIT;");
    return count;
}

int LibraryDatabase::scanAllFolders(const std::function<void(int, const std::string&)>& progress) {
    int total = 0;
    for (const auto& folder : watchedFolders()) {
        total += scanFolder(folder, progress);
    }
    return total;
}

LibraryRefreshStats LibraryDatabase::refreshLibrary(const std::function<void(int, const std::string&)>& progress) {
    LibraryRefreshStats stats;
    if (!db_) return stats;

    struct ExistingMeta {
        std::string path;
        int64_t mtime = 0;
        int64_t fileSize = 0;
        bool isCue = false;
        uint32_t sampleRate = 0;
    };

    std::unordered_map<std::string, ExistingMeta> existing;
    {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(db_, "SELECT segment_key, path, mtime, file_size, is_cue_track, sample_rate FROM tracks;",
                               -1, &st, nullptr) == SQLITE_OK) {
            while (sqlite3_step(st) == SQLITE_ROW) {
                ExistingMeta m;
                const std::string key = colText(st, 0);
                m.path = colText(st, 1);
                m.mtime = sqlite3_column_int64(st, 2);
                m.fileSize = sqlite3_column_int64(st, 3);
                m.isCue = sqlite3_column_int(st, 4) != 0;
                m.sampleRate = static_cast<uint32_t>(sqlite3_column_int(st, 5));
                existing.emplace(key, std::move(m));
            }
            sqlite3_finalize(st);
        }
    }

    // 1. Prune entries whose underlying file no longer exists on disk.
    std::error_code ec;
    std::vector<std::string> toRemove;
    for (const auto& [key, meta] : existing) {
        ec.clear();
        if (meta.path.empty() || !fs::exists(meta.path, ec)) {
            toRemove.push_back(key);
        }
    }
    for (const auto& key : toRemove) {
        if (deleteTrack(key)) {
            existing.erase(key);
            ++stats.removed;
        }
    }

    // 2. Resolve folders to refresh: watched folders, or unique parent dirs if user only dropped files.
    std::set<std::string> folders;
    for (const auto& f : watchedFolders()) {
        ec.clear();
        if (fs::is_directory(f, ec)) folders.insert(f);
    }
    if (folders.empty()) {
        for (const auto& [key, meta] : existing) {
            ec.clear();
            const fs::path parent = fs::path(meta.path).parent_path();
            if (!parent.empty() && fs::is_directory(parent, ec)) {
                folders.insert(parent.string());
            }
        }
    }

    // 3. Incremental recursive scan across all folders.
    int scanned = 0;
    std::set<std::string> seenPaths;
    for (const auto& folderPath : folders) {
        std::vector<std::string> cueFiles;
        std::vector<std::string> audioFiles;
        ec.clear();
        for (auto it = fs::recursive_directory_iterator(
                 folderPath, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); ++it) {
            if (ec) { ec.clear(); continue; }
            if (!it->is_regular_file(ec)) continue;
            const std::string p = it->path().string();
            const std::string ext = toLower(it->path().extension().string());
            if (ext == ".cue") cueFiles.push_back(p);
            else if (MetadataReader::isSupportedAudioExtension(p)) audioFiles.push_back(p);
        }

        std::set<std::string> cueBackedImages;
        exec("BEGIN TRANSACTION;");

        // Pass 1: .cue sheets (always re-parsed since they are small text files)
        for (const auto& cuePath : cueFiles) {
            std::vector<std::string> refs;
            const auto tracks = CueSheetParser::parseFile(cuePath, &refs);
            for (const auto& img : refs) cueBackedImages.insert(img);
            for (const auto& tr : tracks) {
                const std::string key = tr.effectiveKey();
                const auto itEx = existing.find(key);
                if (upsertTrack(tr)) {
                    if (itEx == existing.end()) {
                        ++stats.added;
                        existing.emplace(key, ExistingMeta{tr.path, tr.mtime, tr.fileSize, true, tr.sampleRate});
                    } else if (itEx->second.mtime != tr.mtime || itEx->second.fileSize != tr.fileSize) {
                        ++stats.updated;
                        itEx->second.mtime = tr.mtime;
                        itEx->second.fileSize = tr.fileSize;
                    }
                    ++scanned;
                    if (progress) progress(scanned, key);
                }
            }
        }

        // Pass 2: normal audio files (skip unchanged files by file_size + mtime)
        for (const auto& audioPath : audioFiles) {
            std::string canon = audioPath;
            ec.clear();
            if (auto c = fs::canonical(audioPath, ec); !ec) canon = c.string();
            else ec.clear();
            if (cueBackedImages.count(canon) > 0) continue;
            if (!seenPaths.insert(canon).second) continue;

            const auto fsize = static_cast<int64_t>(fs::file_size(canon, ec));
            if (ec) { ec.clear(); continue; }
            const auto ftime = fs::last_write_time(canon, ec);
            if (ec) { ec.clear(); continue; }
            const auto mtime = static_cast<int64_t>(ftime.time_since_epoch().count());

            const auto itEx = existing.find(canon);
            if (itEx != existing.end()
                && !itEx->second.isCue
                && itEx->second.fileSize == fsize
                && itEx->second.mtime == mtime
                && itEx->second.sampleRate > 0) {
                continue; // Unchanged — skip FFmpeg/TagLib re-read!
            }

            // Check embedded CUESHEET on lossless images
            const std::string ext = toLower(fs::path(canon).extension().string());
            if (ext == ".flac" || ext == ".wv" || ext == ".ape" || ext == ".mka") {
                const std::string embCue = MetadataReader::readEmbeddedCueSheet(canon);
                if (!embCue.empty()) {
                    const auto tracks = CueSheetParser::parseEmbedded(embCue, canon);
                    if (!tracks.empty()) {
                        for (const auto& tr : tracks) {
                            const std::string key = tr.effectiveKey();
                            const auto itCue = existing.find(key);
                            if (upsertTrack(tr)) {
                                if (itCue == existing.end()) {
                                    ++stats.added;
                                    existing.emplace(key, ExistingMeta{tr.path, tr.mtime, tr.fileSize, true, tr.sampleRate});
                                } else if (itCue->second.mtime != tr.mtime || itCue->second.fileSize != tr.fileSize) {
                                    ++stats.updated;
                                    itCue->second.mtime = tr.mtime;
                                    itCue->second.fileSize = tr.fileSize;
                                }
                                ++scanned;
                                if (progress) progress(scanned, key);
                            }
                        }
                        continue;
                    }
                }
            }

            TrackRecord rec;
            if (MetadataReader::readFile(canon, rec)) {
                const std::string key = rec.effectiveKey();
                const bool existed = (existing.find(key) != existing.end());
                if (upsertTrack(rec)) {
                    if (existed) ++stats.updated;
                    else ++stats.added;
                    existing[key] = ExistingMeta{rec.path, rec.mtime, rec.fileSize, false, rec.sampleRate};
                    ++scanned;
                    if (progress) progress(scanned, key);
                }
            }
        }

        exec("COMMIT;");
    }

    stats.totalTracks = trackCount();
    return stats;
}

bool LibraryDatabase::updateLoudness(const std::string& path, double integratedLufs,
                                     double truePeakDbtp, double rgGainDb, double rgPeak) {
    return updateLoudnessAndDr(path, integratedLufs, truePeakDbtp, rgGainDb, rgPeak, 0.0);
}

bool LibraryDatabase::updateLoudnessAndDr(const std::string& segmentKey, double integratedLufs,
                                          double truePeakDbtp, double rgGainDb, double rgPeak,
                                          double dynamicRangeDb) {
    if (!db_) return false;
    sqlite3_stmt* st = nullptr;
    const char* sql = "UPDATE tracks SET integrated_lufs=?, true_peak_dbtp=?, "
                      "has_rg_track=1, rg_track_gain=?, rg_track_peak=?, dynamic_range_db=? "
                      "WHERE segment_key=? OR path=?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_double(st, 1, integratedLufs);
    sqlite3_bind_double(st, 2, truePeakDbtp);
    sqlite3_bind_double(st, 3, rgGainDb);
    sqlite3_bind_double(st, 4, rgPeak);
    sqlite3_bind_double(st, 5, dynamicRangeDb);
    sqlite3_bind_text(st, 6, segmentKey.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 7, segmentKey.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::updateAlbumLoudness(const std::string& album, const std::string& albumArtist,
                                          double rgAlbumGainDb, double rgAlbumPeak) {
    if (!db_) return false;
    std::string sql = "UPDATE tracks SET has_rg_album=1, rg_album_gain=?, rg_album_peak=? "
                      "WHERE COALESCE(NULLIF(album,''),'Unknown Album')=? ";
    if (!albumArtist.empty()) {
        sql += "AND COALESCE(NULLIF(album_artist,''), NULLIF(artist,''), 'Unknown Artist')=? ";
    }
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_double(st, 1, rgAlbumGainDb);
    sqlite3_bind_double(st, 2, rgAlbumPeak);
    sqlite3_bind_text(st, 3, album.c_str(), -1, SQLITE_TRANSIENT);
    if (!albumArtist.empty()) sqlite3_bind_text(st, 4, albumArtist.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::setFavorite(int64_t trackId, bool favorite) {
    if (!db_) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE tracks SET favorite=? WHERE id=?;", -1, &st, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_int(st, 1, favorite ? 1 : 0);
    sqlite3_bind_int64(st, 2, trackId);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::incrementPlayCount(const std::string& segmentKeyOrPath) {
    if (!db_) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE tracks SET play_count = play_count + 1 WHERE segment_key=? OR path=?;",
                           -1, &st, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_text(st, 1, segmentKeyOrPath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, segmentKeyOrPath.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::saveWaveform(const std::string& segmentKey,
                                   const std::vector<uint8_t>& peaks,
                                   const std::vector<uint8_t>& rms) {
    if (!db_ || segmentKey.empty() || peaks.empty()) return false;
    sqlite3_stmt* st = nullptr;
    const char* sql = "INSERT INTO track_waveforms(segment_key, peaks, rms) VALUES(?,?,?) "
                      "ON CONFLICT(segment_key) DO UPDATE SET peaks=excluded.peaks, rms=excluded.rms;";
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, segmentKey.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_blob(st, 2, peaks.data(), static_cast<int>(peaks.size()), SQLITE_TRANSIENT);
    sqlite3_bind_blob(st, 3, rms.data(), static_cast<int>(rms.size()), SQLITE_TRANSIENT);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::loadWaveform(const std::string& segmentKey,
                                   std::vector<uint8_t>& peaks,
                                   std::vector<uint8_t>& rms) const {
    peaks.clear();
    rms.clear();
    if (!db_ || segmentKey.empty()) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT peaks, rms FROM track_waveforms WHERE segment_key=?;",
                           -1, &st, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_text(st, 1, segmentKey.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const auto* pkData = static_cast<const uint8_t*>(sqlite3_column_blob(st, 0));
        const int pkLen = sqlite3_column_bytes(st, 0);
        const auto* rmData = static_cast<const uint8_t*>(sqlite3_column_blob(st, 1));
        const int rmLen = sqlite3_column_bytes(st, 1);
        if (pkData && pkLen > 0) {
            peaks.assign(pkData, pkData + pkLen);
            if (rmData && rmLen > 0) rms.assign(rmData, rmData + rmLen);
            ok = true;
        }
    }
    sqlite3_finalize(st);
    return ok;
}

std::vector<TrackRecord> LibraryDatabase::allTracks() const {
    std::vector<TrackRecord> out;
    if (!db_) return out;
    std::string sql = std::string(kSelectTrackCols) + "ORDER BY album_artist, artist, album, disc_number, track_number, title;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(readTrackRow(st));
    sqlite3_finalize(st);
    return out;
}

std::vector<TrackRecord> LibraryDatabase::searchTracks(const std::string& query) const {
    if (query.empty()) return allTracks();
    std::vector<TrackRecord> out;
    if (!db_) return out;
    std::string sql = std::string(kSelectTrackCols) +
        "WHERE title LIKE ? OR artist LIKE ? OR album LIKE ? OR album_artist LIKE ? OR genre LIKE ? OR path LIKE ? "
        "ORDER BY artist, album, disc_number, track_number, title;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    const std::string pat = "%" + query + "%";
    for (int i = 1; i <= 6; ++i) sqlite3_bind_text(st, i, pat.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(readTrackRow(st));
    sqlite3_finalize(st);
    return out;
}

std::vector<TrackRecord> LibraryDatabase::hiResTracks() const {
    std::vector<TrackRecord> out;
    if (!db_) return out;
    std::string sql = std::string(kSelectTrackCols) +
        "WHERE sample_rate > 48000 OR bit_depth > 16 OR codec LIKE 'dsd%' "
        "ORDER BY sample_rate DESC, bit_depth DESC, artist, album, track_number;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(readTrackRow(st));
    sqlite3_finalize(st);
    return out;
}

std::vector<AlbumSummary> LibraryDatabase::albums() const {
    std::vector<AlbumSummary> out;
    if (!db_) return out;
    const char* sql =
        "SELECT COALESCE(NULLIF(album,''),'Unknown Album') AS alb, "
        "       COALESCE(NULLIF(album_artist,''), NULLIF(artist,''), 'Unknown Artist') AS aa, "
        "       MAX(year), COUNT(*), SUM(duration_sec), MIN(path), MAX(sample_rate), MAX(bit_depth) "
        "FROM tracks GROUP BY alb, aa ORDER BY alb;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        AlbumSummary s;
        s.album = colText(st, 0);
        s.albumArtist = colText(st, 1);
        s.year = sqlite3_column_int(st, 2);
        s.trackCount = sqlite3_column_int(st, 3);
        s.totalDurationSec = sqlite3_column_double(st, 4);
        s.sampleTrackPath = colText(st, 5);
        s.maxSampleRate = static_cast<uint32_t>(sqlite3_column_int(st, 6));
        s.maxBitDepth = static_cast<uint32_t>(sqlite3_column_int(st, 7));
        out.push_back(std::move(s));
    }
    sqlite3_finalize(st);
    return out;
}

std::vector<TrackRecord> LibraryDatabase::tracksByAlbum(const std::string& album,
                                                        const std::string& albumArtist) const {
    std::vector<TrackRecord> out;
    if (!db_) return out;
    std::string sql = std::string(kSelectTrackCols) +
        "WHERE COALESCE(NULLIF(album,''),'Unknown Album')=? ";
    if (!albumArtist.empty()) {
        sql += "AND COALESCE(NULLIF(album_artist,''), NULLIF(artist,''), 'Unknown Artist')=? ";
    }
    sql += "ORDER BY disc_number, track_number, title;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_text(st, 1, album.c_str(), -1, SQLITE_TRANSIENT);
    if (!albumArtist.empty()) sqlite3_bind_text(st, 2, albumArtist.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(readTrackRow(st));
    sqlite3_finalize(st);
    return out;
}

std::vector<std::string> LibraryDatabase::artists() const {
    std::vector<std::string> out;
    if (!db_) return out;
    const char* sql =
        "SELECT DISTINCT COALESCE(NULLIF(artist,''), NULLIF(album_artist,''), 'Unknown Artist') AS a "
        "FROM tracks ORDER BY a;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(colText(st, 0));
    sqlite3_finalize(st);
    return out;
}

std::vector<TrackRecord> LibraryDatabase::tracksByArtist(const std::string& artist) const {
    std::vector<TrackRecord> out;
    if (!db_) return out;
    std::string sql = std::string(kSelectTrackCols) +
        "WHERE COALESCE(NULLIF(artist,''), NULLIF(album_artist,''), 'Unknown Artist')=? "
        "ORDER BY album, disc_number, track_number, title;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_text(st, 1, artist.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(readTrackRow(st));
    sqlite3_finalize(st);
    return out;
}

std::vector<std::string> LibraryDatabase::composers() const {
    std::vector<std::string> out;
    if (!db_) return out;
    const char* sql = "SELECT DISTINCT composer FROM tracks WHERE composer IS NOT NULL AND composer != '' ORDER BY composer;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(colText(st, 0));
    sqlite3_finalize(st);
    return out;
}

std::vector<TrackRecord> LibraryDatabase::tracksByComposer(const std::string& composer) const {
    std::vector<TrackRecord> out;
    if (!db_) return out;
    std::string sql = std::string(kSelectTrackCols) + "WHERE composer=? ORDER BY album, disc_number, track_number, title;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_text(st, 1, composer.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(readTrackRow(st));
    sqlite3_finalize(st);
    return out;
}

std::vector<std::string> LibraryDatabase::genres() const {
    std::vector<std::string> out;
    if (!db_) return out;
    const char* sql = "SELECT DISTINCT genre FROM tracks WHERE genre IS NOT NULL AND genre != '' ORDER BY genre;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(colText(st, 0));
    sqlite3_finalize(st);
    return out;
}

std::vector<TrackRecord> LibraryDatabase::tracksByGenre(const std::string& genre) const {
    std::vector<TrackRecord> out;
    if (!db_) return out;
    std::string sql = std::string(kSelectTrackCols) + "WHERE genre=? ORDER BY artist, album, disc_number, track_number, title;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_text(st, 1, genre.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(readTrackRow(st));
    sqlite3_finalize(st);
    return out;
}

std::vector<TrackRecord> LibraryDatabase::favoriteTracks() const {
    std::vector<TrackRecord> out;
    if (!db_) return out;
    std::string sql = std::string(kSelectTrackCols) + "WHERE favorite != 0 ORDER BY artist, album, track_number, title;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(readTrackRow(st));
    sqlite3_finalize(st);
    return out;
}

std::vector<TrackRecord> LibraryDatabase::recentlyPlayedTracks(int limit) const {
    std::vector<TrackRecord> out;
    if (!db_) return out;
    std::string sql = std::string(kSelectTrackCols) + "WHERE play_count > 0 ORDER BY play_count DESC, id DESC LIMIT ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(st, 1, std::max(1, limit));
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(readTrackRow(st));
    sqlite3_finalize(st);
    return out;
}

std::vector<TrackRecord> LibraryDatabase::tracksInFolder(const std::string& folderPrefix) const {
    std::vector<TrackRecord> out;
    if (!db_) return out;
    std::string sql = std::string(kSelectTrackCols) + "WHERE path LIKE ? ORDER BY path, track_number;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    const std::string pat = folderPrefix + "%";
    sqlite3_bind_text(st, 1, pat.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(readTrackRow(st));
    sqlite3_finalize(st);
    return out;
}

bool LibraryDatabase::trackByPath(const std::string& path, TrackRecord& out) const {
    if (!db_) return false;
    std::string sql = std::string(kSelectTrackCols) + "WHERE path=? ORDER BY track_number LIMIT 1;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, path.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        out = readTrackRow(st);
        found = true;
    }
    sqlite3_finalize(st);
    return found;
}

bool LibraryDatabase::trackBySegmentKey(const std::string& segmentKey, TrackRecord& out) const {
    if (!db_) return false;
    std::string sql = std::string(kSelectTrackCols) + "WHERE segment_key=? LIMIT 1;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, segmentKey.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        out = readTrackRow(st);
        found = true;
    }
    sqlite3_finalize(st);
    return found;
}

int LibraryDatabase::trackCount() const {
    if (!db_) return 0;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM tracks;", -1, &st, nullptr) != SQLITE_OK) return 0;
    int n = 0;
    if (sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return n;
}

CollectionStats LibraryDatabase::collectionStats() const {
    CollectionStats cs;
    if (!db_) return cs;
    sqlite3_stmt* st = nullptr;
    const char* sql =
        "SELECT COUNT(*), "
        "       SUM(CASE WHEN sample_rate > 48000 OR bit_depth > 16 OR codec LIKE 'dsd%' THEN 1 ELSE 0 END), "
        "       SUM(CASE WHEN is_cue_track != 0 THEN 1 ELSE 0 END), "
        "       COALESCE(SUM(duration_sec), 0) "
        "FROM tracks;";
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) {
            cs.totalTracks = sqlite3_column_int(st, 0);
            cs.hiResTracks = sqlite3_column_int(st, 1);
            cs.cueTracks = sqlite3_column_int(st, 2);
            cs.totalDurationSec = sqlite3_column_double(st, 3);
        }
        sqlite3_finalize(st);
    }
    if (sqlite3_prepare_v2(db_, "SELECT COALESCE(SUM(sz), 0) FROM (SELECT MAX(file_size) AS sz FROM tracks GROUP BY path);",
                           -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) cs.totalDiskBytes = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    cs.totalAlbums = static_cast<int>(albums().size());
    cs.totalArtists = static_cast<int>(artists().size());
    return cs;
}

int64_t LibraryDatabase::createPlaylist(const std::string& name) {
    if (!db_ || name.empty()) return -1;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "INSERT OR IGNORE INTO playlists(name) VALUES(?);", -1, &st, nullptr) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_step(st);
    sqlite3_finalize(st);

    if (sqlite3_prepare_v2(db_, "SELECT id FROM playlists WHERE name=?;", -1, &st, nullptr) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    int64_t id = -1;
    if (sqlite3_step(st) == SQLITE_ROW) id = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return id;
}

bool LibraryDatabase::deletePlaylist(int64_t playlistId) {
    if (!db_) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM playlists WHERE id=?;", -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st, 1, playlistId);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

std::vector<PlaylistInfo> LibraryDatabase::playlists() const {
    std::vector<PlaylistInfo> out;
    if (!db_) return out;
    const char* sql =
        "SELECT p.id, p.name, COUNT(pi.track_id) "
        "FROM playlists p LEFT JOIN playlist_items pi ON pi.playlist_id = p.id "
        "GROUP BY p.id ORDER BY p.name;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        PlaylistInfo pi;
        pi.id = sqlite3_column_int64(st, 0);
        pi.name = colText(st, 1);
        pi.trackCount = sqlite3_column_int(st, 2);
        out.push_back(std::move(pi));
    }
    sqlite3_finalize(st);
    return out;
}

bool LibraryDatabase::addToPlaylist(int64_t playlistId, int64_t trackId) {
    if (!db_) return false;
    sqlite3_stmt* st = nullptr;
    int nextPos = 0;
    if (sqlite3_prepare_v2(db_, "SELECT COALESCE(MAX(position), -1) + 1 FROM playlist_items WHERE playlist_id=?;", -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, playlistId);
        if (sqlite3_step(st) == SQLITE_ROW) nextPos = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    if (sqlite3_prepare_v2(db_, "INSERT INTO playlist_items(playlist_id, position, track_id) VALUES(?,?,?);", -1, &st, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_int64(st, 1, playlistId);
    sqlite3_bind_int(st, 2, nextPos);
    sqlite3_bind_int64(st, 3, trackId);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::removeFromPlaylist(int64_t playlistId, int position) {
    if (!db_) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM playlist_items WHERE playlist_id=? AND position=?;", -1, &st, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_int64(st, 1, playlistId);
    sqlite3_bind_int(st, 2, position);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::replacePlaylistItems(int64_t playlistId, const std::vector<int64_t>& trackIds) {
    if (!db_) return false;
    exec("BEGIN TRANSACTION;");
    sqlite3_stmt* del = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM playlist_items WHERE playlist_id=?;", -1, &del, nullptr) != SQLITE_OK) {
        exec("ROLLBACK;");
        return false;
    }
    sqlite3_bind_int64(del, 1, playlistId);
    const bool delOk = (sqlite3_step(del) == SQLITE_DONE);
    sqlite3_finalize(del);
    if (!delOk) { exec("ROLLBACK;"); return false; }

    sqlite3_stmt* ins = nullptr;
    if (sqlite3_prepare_v2(db_, "INSERT INTO playlist_items(playlist_id, position, track_id) VALUES(?,?,?);", -1, &ins, nullptr) != SQLITE_OK) {
        exec("ROLLBACK;");
        return false;
    }
    bool ok = true;
    for (int i = 0; i < static_cast<int>(trackIds.size()); ++i) {
        sqlite3_reset(ins);
        sqlite3_bind_int64(ins, 1, playlistId);
        sqlite3_bind_int(ins, 2, i);
        sqlite3_bind_int64(ins, 3, trackIds[i]);
        if (sqlite3_step(ins) != SQLITE_DONE) { ok = false; break; }
    }
    sqlite3_finalize(ins);
    exec(ok ? "COMMIT;" : "ROLLBACK;");
    return ok;
}

std::vector<TrackRecord> LibraryDatabase::playlistTracks(int64_t playlistId) const {
    std::vector<TrackRecord> out;
    if (!db_) return out;
    std::string sql = std::string(kSelectTrackCols) +
        "INNER JOIN playlist_items pi ON pi.track_id = t.id "
        "WHERE pi.playlist_id=? ORDER BY pi.position;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(st, 1, playlistId);
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(readTrackRow(st));
    sqlite3_finalize(st);
    return out;
}

int64_t LibraryDatabase::importM3u(const std::string& m3uPath, const std::string& playlistName) {
    std::ifstream ifs(m3uPath);
    if (!ifs) return -1;

    const std::string name = playlistName.empty() ? fs::path(m3uPath).stem().string() : playlistName;
    const int64_t plId = createPlaylist(name);
    if (plId < 0) return -1;

    const fs::path baseDir = fs::path(m3uPath).parent_path();
    std::string line;
    while (std::getline(ifs, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        // Strict offline guard: reject any URL/stream entry inside playlists
        if (line.find("://") != std::string::npos) continue;

        fs::path p(line);
        if (p.is_relative()) p = baseDir / p;
        std::error_code ec;
        if (!fs::is_regular_file(p, ec)) continue;
        const std::string full = fs::canonical(p, ec).string();

        TrackRecord rec;
        if (!trackByPath(full, rec)) {
            if (MetadataReader::readFile(full, rec)) {
                upsertTrack(rec);
                trackByPath(full, rec);
            }
        }
        if (rec.id > 0) addToPlaylist(plId, rec.id);
    }
    return plId;
}

bool LibraryDatabase::exportM3u(int64_t playlistId, const std::string& m3uPath) const {
    std::ofstream ofs(m3uPath);
    if (!ofs) return false;
    ofs << "#EXTM3U\n";
    for (const auto& t : playlistTracks(playlistId)) {
        ofs << "#EXTINF:" << static_cast<int>(t.durationSec) << ","
            << t.displayArtist() << " - " << t.displayTitle() << "\n"
            << t.path << "\n";
    }
    return ofs.good();
}

bool LibraryDatabase::saveDspPreset(const std::string& name, const std::string& json) {
    if (!db_ || name.empty()) return false;
    sqlite3_stmt* st = nullptr;
    const char* sql = "INSERT INTO dsp_presets(name, json) VALUES(?,?) "
                      "ON CONFLICT(name) DO UPDATE SET json=excluded.json;";
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, json.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::deleteDspPreset(const std::string& name) {
    if (!db_) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM dsp_presets WHERE name=?;", -1, &st, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_text(st, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

std::vector<DspPresetRecord> LibraryDatabase::loadDspPresets() const {
    std::vector<DspPresetRecord> out;
    if (!db_) return out;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT id, name, json FROM dsp_presets ORDER BY name;", -1, &st, nullptr) != SQLITE_OK)
        return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        DspPresetRecord r;
        r.id = sqlite3_column_int64(st, 0);
        r.name = colText(st, 1);
        r.json = colText(st, 2);
        out.push_back(std::move(r));
    }
    sqlite3_finalize(st);
    return out;
}

int64_t LibraryDatabase::addBookmark(const std::string& segmentKey, const std::string& trackTitle,
                                     double positionSec, const std::string& note) {
    if (!db_ || segmentKey.empty()) return -1;
    sqlite3_stmt* st = nullptr;
    const char* sql = "INSERT INTO bookmarks(segment_key, track_title, position_sec, note, created_at) VALUES(?,?,?,?,?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return -1;
    sqlite3_bind_text(st, 1, segmentKey.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, trackTitle.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(st, 3, std::max(0.0, positionSec));
    sqlite3_bind_text(st, 4, note.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 5, static_cast<int64_t>(std::time(nullptr)));
    int64_t id = -1;
    if (sqlite3_step(st) == SQLITE_DONE) id = sqlite3_last_insert_rowid(db_);
    sqlite3_finalize(st);
    return id;
}

std::vector<BookmarkRecord> LibraryDatabase::bookmarks() const {
    std::vector<BookmarkRecord> out;
    if (!db_) return out;
    const char* sql = "SELECT id, segment_key, track_title, position_sec, note, created_at FROM bookmarks ORDER BY created_at DESC, id DESC;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        BookmarkRecord b;
        b.id = sqlite3_column_int64(st, 0);
        b.segmentKey = colText(st, 1);
        b.trackTitle = colText(st, 2);
        b.positionSec = sqlite3_column_double(st, 3);
        b.note = colText(st, 4);
        b.createdAt = sqlite3_column_int64(st, 5);
        out.push_back(std::move(b));
    }
    sqlite3_finalize(st);
    return out;
}

bool LibraryDatabase::deleteBookmark(int64_t id) {
    if (!db_) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM bookmarks WHERE id=?;", -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st, 1, id);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::deleteTrack(const std::string& segmentKey) {
    if (!db_ || segmentKey.empty()) return false;
    exec("BEGIN TRANSACTION;");
    auto delStr = [&](const char* sql) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(st, 1, segmentKey.c_str(), -1, SQLITE_TRANSIENT);
        const bool ok = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
        return ok;
    };
    const bool ok1 = delStr("DELETE FROM playlist_items WHERE track_id IN (SELECT id FROM tracks WHERE segment_key=?);");
    const bool ok2 = delStr("DELETE FROM track_waveforms WHERE segment_key=?;");
    const bool ok3 = delStr("DELETE FROM bookmarks WHERE segment_key=?;");
    const bool ok4 = delStr("DELETE FROM tracks WHERE segment_key=?;");
    exec((ok1 && ok2 && ok3 && ok4) ? "COMMIT;" : "ROLLBACK;");
    return ok1 && ok2 && ok3 && ok4;
}

bool LibraryDatabase::deleteTracksByPath(const std::string& path) {
    if (!db_ || path.empty()) return false;
    exec("BEGIN TRANSACTION;");
    auto delStr = [&](const char* sql) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(st, 1, path.c_str(), -1, SQLITE_TRANSIENT);
        const bool ok = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
        return ok;
    };
    const bool ok1 = delStr("DELETE FROM playlist_items WHERE track_id IN (SELECT id FROM tracks WHERE path=?);");
    const bool ok2 = delStr("DELETE FROM track_waveforms WHERE segment_key IN (SELECT segment_key FROM tracks WHERE path=?);");
    const bool ok3 = delStr("DELETE FROM bookmarks WHERE segment_key IN (SELECT segment_key FROM tracks WHERE path=?);");
    const bool ok4 = delStr("DELETE FROM tracks WHERE path=?;");
    exec((ok1 && ok2 && ok3 && ok4) ? "COMMIT;" : "ROLLBACK;");
    return ok1 && ok2 && ok3 && ok4;
}

bool LibraryDatabase::saveTrackAnalysis(const TrackAnalysisRecord& rec) {
    if (!db_ || rec.segmentKey.empty()) return false;
    const char* sql =
        "INSERT INTO track_analysis (segment_key, bpm, musical_key, confidence, first_beat_sec) VALUES (?,?,?,?,?) "
        "ON CONFLICT(segment_key) DO UPDATE SET "
        "bpm=excluded.bpm, musical_key=excluded.musical_key, confidence=excluded.confidence, first_beat_sec=excluded.first_beat_sec;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, rec.segmentKey.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(st, 2, rec.bpm);
    sqlite3_bind_int(st, 3, rec.musicalKey);
    sqlite3_bind_double(st, 4, rec.confidence);
    sqlite3_bind_double(st, 5, rec.firstBeatSec);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::loadTrackAnalysis(const std::string& segmentKey, TrackAnalysisRecord& out) const {
    if (!db_ || segmentKey.empty()) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT segment_key, bpm, musical_key, confidence, first_beat_sec FROM track_analysis WHERE segment_key=?;",
                           -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, segmentKey.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        out.segmentKey = colText(st, 0);
        out.bpm = sqlite3_column_double(st, 1);
        out.musicalKey = sqlite3_column_int(st, 2);
        out.confidence = sqlite3_column_double(st, 3);
        out.firstBeatSec = sqlite3_column_double(st, 4);
        found = true;
    }
    sqlite3_finalize(st);
    return found;
}

bool LibraryDatabase::saveQueueState(const std::vector<std::string>& segmentKeys, int currentIndex, double positionSec) {
    if (!db_) return false;
    exec("BEGIN TRANSACTION;");
    if (!exec("DELETE FROM queue_state;")) { exec("ROLLBACK;"); return false; }
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "INSERT INTO queue_state (position, segment_key) VALUES (?,?);", -1, &st, nullptr) != SQLITE_OK) {
        exec("ROLLBACK;");
        return false;
    }
    bool ok = true;
    for (size_t i = 0; i < segmentKeys.size(); ++i) {
        sqlite3_reset(st);
        sqlite3_bind_int(st, 1, static_cast<int>(i));
        sqlite3_bind_text(st, 2, segmentKeys[i].c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) != SQLITE_DONE) { ok = false; break; }
    }
    sqlite3_finalize(st);
    if (ok) {
        sqlite3_stmt* mst = nullptr;
        if (sqlite3_prepare_v2(db_,
                "INSERT INTO queue_meta (id, current_index, position_sec) VALUES (1, ?, ?) "
                "ON CONFLICT(id) DO UPDATE SET current_index=excluded.current_index, position_sec=excluded.position_sec;",
                -1, &mst, nullptr) == SQLITE_OK) {
            sqlite3_bind_int(mst, 1, currentIndex);
            sqlite3_bind_double(mst, 2, std::max(0.0, positionSec));
            ok = (sqlite3_step(mst) == SQLITE_DONE);
            sqlite3_finalize(mst);
        } else {
            ok = false;
        }
    }
    exec(ok ? "COMMIT;" : "ROLLBACK;");
    return ok;
}

bool LibraryDatabase::loadQueueState(std::vector<std::string>& segmentKeys, int& currentIndex, double& positionSec) const {
    segmentKeys.clear();
    currentIndex = -1;
    positionSec = 0.0;
    if (!db_) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT segment_key FROM queue_state ORDER BY position ASC;", -1, &st, nullptr) != SQLITE_OK) {
        return false;
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        segmentKeys.push_back(colText(st, 0));
    }
    sqlite3_finalize(st);
    sqlite3_stmt* mst = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT current_index, position_sec FROM queue_meta WHERE id=1;", -1, &mst, nullptr) == SQLITE_OK) {
        if (sqlite3_step(mst) == SQLITE_ROW) {
            currentIndex = sqlite3_column_int(mst, 0);
            positionSec = sqlite3_column_double(mst, 1);
        }
        sqlite3_finalize(mst);
    }
    return !segmentKeys.empty();
}

bool LibraryDatabase::saveRemixPreset(const std::string& name, const std::string& json) {
    if (!db_ || name.empty()) return false;
    const char* sql =
        "INSERT INTO remix_presets (name, json) VALUES (?,?) "
        "ON CONFLICT(name) DO UPDATE SET json=excluded.json;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, json.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool LibraryDatabase::deleteRemixPreset(const std::string& name) {
    if (!db_ || name.empty()) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM remix_presets WHERE name=?;", -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

std::vector<RemixPresetRecord> LibraryDatabase::loadRemixPresets() const {
    std::vector<RemixPresetRecord> out;
    if (!db_) return out;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT id, name, json FROM remix_presets ORDER BY name COLLATE NOCASE;",
                           -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        RemixPresetRecord r;
        r.id = sqlite3_column_int64(st, 0);
        r.name = colText(st, 1);
        r.json = colText(st, 2);
        out.push_back(std::move(r));
    }
    sqlite3_finalize(st);
    return out;
}

} // namespace harmonious
