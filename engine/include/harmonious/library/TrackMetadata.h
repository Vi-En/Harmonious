#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace harmonious {

struct TrackRecord {
    int64_t id = 0;
    std::string segmentKey; // normal: path; CUE: path + "#cue=N"
    std::string path;
    std::string title;
    std::string artist;
    std::string albumArtist;
    std::string album;
    std::string composer;
    std::string genre;
    int trackNumber = 0;
    int discNumber = 0;
    int year = 0;
    double startSec = 0.0;
    double endSec = 0.0;
    double durationSec = 0.0;
    bool isCueTrack = false;
    std::string cueSourcePath;
    uint32_t sampleRate = 0;
    uint32_t bitDepth = 0;
    uint32_t channels = 0;
    int bitrateKbps = 0;
    std::string codec;
    int64_t fileSize = 0;
    int64_t mtime = 0;
    bool hasRgTrack = false;
    double rgTrackGainDb = 0.0;
    double rgTrackPeak = 1.0;
    bool hasRgAlbum = false;
    double rgAlbumGainDb = 0.0;
    double rgAlbumPeak = 1.0;
    double integratedLufs = 0.0;
    double truePeakDbtp = 0.0;
    double dynamicRangeDb = 0.0;
    bool favorite = false;
    int playCount = 0;
    int64_t addedAt = 0;

    bool isHiRes() const {
        return sampleRate > 48000 || bitDepth > 16 || codec.rfind("dsd", 0) == 0;
    }

    std::string effectiveKey() const {
        if (!segmentKey.empty()) return segmentKey;
        if (isCueTrack) return path + "#cue=" + std::to_string(trackNumber);
        return path;
    }

    std::string displayTitle() const;
    std::string displayArtist() const;
    std::string displayAlbum() const;
    std::string formatBadge() const;
};

struct AlbumSummary {
    std::string album;
    std::string albumArtist;
    int year = 0;
    int trackCount = 0;
    double totalDurationSec = 0.0;
    std::string sampleTrackPath;
    uint32_t maxSampleRate = 0;
    uint32_t maxBitDepth = 0;
};

struct ArtworkData {
    std::vector<uint8_t> bytes;
    std::string mimeType;
    bool empty() const { return bytes.empty(); }
};

class MetadataReader {
public:
    static bool readFile(const std::string& path, TrackRecord& out);
    static bool writeTags(const TrackRecord& track,
                          const std::string& lyrics = "",
                          bool updateLyrics = false,
                          std::string* error = nullptr);
    static bool writeArtwork(const std::string& path,
                             const std::vector<uint8_t>& imageBytes,
                             const std::string& mimeType = "image/jpeg",
                             std::string* error = nullptr);
    static std::string readEmbeddedCueSheet(const std::string& path);
    static std::string readEmbeddedLyrics(const std::string& path);
    static ArtworkData extractArtwork(const std::string& path);
    static bool isSupportedAudioExtension(const std::string& path);
};

} // namespace harmonious
