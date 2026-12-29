#include "harmonious/library/TrackMetadata.h"
#include "harmonious/core/AudioFormat.h"
#include "harmonious/decode/AudioDecoder.h"

#include <taglib/audioproperties.h>
#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/tpropertymap.h>
#include <taglib/tvariant.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>

namespace fs = std::filesystem;

namespace harmonious {

namespace {

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string firstProp(const TagLib::PropertyMap& props, const char* key) {
    auto it = props.find(key);
    if (it != props.end() && !it->second.isEmpty()) {
        return it->second.front().to8Bit(true);
    }
    return {};
}

bool parseDouble(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(v)) return false;
    out = v;
    return true;
}

} // namespace

std::string TrackRecord::displayTitle() const {
    if (!title.empty()) return title;
    return fs::path(path).stem().string();
}

std::string TrackRecord::displayArtist() const {
    if (!artist.empty()) return artist;
    if (!albumArtist.empty()) return albumArtist;
    return "Unknown Artist";
}

std::string TrackRecord::displayAlbum() const {
    if (!album.empty()) return album;
    return "Unknown Album";
}

std::string TrackRecord::formatBadge() const {
    char buf[96];
    std::string c = codec;
    std::transform(c.begin(), c.end(), c.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
    if (c.empty()) {
        c = toLower(fs::path(path).extension().string());
        if (!c.empty() && c[0] == '.') c.erase(0, 1);
        std::transform(c.begin(), c.end(), c.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
    }
    if (sampleRate > 0 && bitDepth > 0) {
        std::snprintf(buf, sizeof(buf), "%s %ub/%s",
                      c.c_str(), bitDepth, formatRateKhz(sampleRate).c_str());
    } else if (sampleRate > 0) {
        std::snprintf(buf, sizeof(buf), "%s %s", c.c_str(), formatRateKhz(sampleRate).c_str());
    } else {
        std::snprintf(buf, sizeof(buf), "%s", c.c_str());
    }
    if (isCueTrack) {
        return std::string(buf) + " · CUE";
    }
    return std::string(buf);
}

bool MetadataReader::isSupportedAudioExtension(const std::string& path) {
    static const std::set<std::string> kExts = {
        ".flac", ".wav", ".aif", ".aiff", ".wv", ".ape",
        ".alac", ".m4a", ".mp3", ".ogg", ".opus", ".dsf",
        ".dff", ".wma", ".mpc", ".aac", ".mka", ".tta"
    };
    const std::string ext = toLower(fs::path(path).extension().string());
    return kExts.count(ext) > 0;
}

bool MetadataReader::readFile(const std::string& path, TrackRecord& out) {
    if (!AudioDecoder::isLocalRegularFile(path)) return false;

    std::error_code ec;
    out = TrackRecord{};
    out.path = fs::canonical(path, ec).string();
    if (ec) out.path = path;
    out.segmentKey = out.path;

    out.fileSize = static_cast<int64_t>(fs::file_size(out.path, ec));
    auto ftime = fs::last_write_time(out.path, ec);
    if (!ec) {
        out.mtime = static_cast<int64_t>(ftime.time_since_epoch().count());
    }

    TagLib::FileRef ref(out.path.c_str(), true, TagLib::AudioProperties::Average);
    if (!ref.isNull()) {
        if (auto* tag = ref.tag()) {
            out.title = tag->title().to8Bit(true);
            out.artist = tag->artist().to8Bit(true);
            out.album = tag->album().to8Bit(true);
            out.genre = tag->genre().to8Bit(true);
            out.trackNumber = static_cast<int>(tag->track());
            out.year = static_cast<int>(tag->year());
        }

        const TagLib::PropertyMap props = ref.properties();
        if (out.albumArtist.empty()) out.albumArtist = firstProp(props, "ALBUMARTIST");
        if (out.composer.empty()) out.composer = firstProp(props, "COMPOSER");
        const std::string discStr = firstProp(props, "DISCNUMBER");
        if (!discStr.empty()) out.discNumber = std::atoi(discStr.c_str());

        double val = 0.0;
        if (parseDouble(firstProp(props, "REPLAYGAIN_TRACK_GAIN"), val)) {
            out.hasRgTrack = true;
            out.rgTrackGainDb = val;
        }
        if (parseDouble(firstProp(props, "REPLAYGAIN_TRACK_PEAK"), val)) {
            out.rgTrackPeak = val;
        }
        if (parseDouble(firstProp(props, "REPLAYGAIN_ALBUM_GAIN"), val)) {
            out.hasRgAlbum = true;
            out.rgAlbumGainDb = val;
        }
        if (parseDouble(firstProp(props, "REPLAYGAIN_ALBUM_PEAK"), val)) {
            out.rgAlbumPeak = val;
        }
        // RFC 7845 Opus Q7.8 fixed-point loudness gain (relative to -23 LUFS -> +5 dB for -18 LUFS RG2)
        if (!out.hasRgTrack && parseDouble(firstProp(props, "R128_TRACK_GAIN"), val)) {
            out.hasRgTrack = true;
            out.rgTrackGainDb = (val / 256.0) + 5.0;
        }
        if (!out.hasRgAlbum && parseDouble(firstProp(props, "R128_ALBUM_GAIN"), val)) {
            out.hasRgAlbum = true;
            out.rgAlbumGainDb = (val / 256.0) + 5.0;
        }

        if (auto* ap = ref.audioProperties()) {
            out.durationSec = static_cast<double>(ap->lengthInMilliseconds()) / 1000.0;
            out.sampleRate = static_cast<uint32_t>(std::max(0, ap->sampleRate()));
            out.channels = static_cast<uint32_t>(std::max(0, ap->channels()));
            out.bitrateKbps = std::max(0, ap->bitrate());
        }
    }

    // Lightweight header-only FFmpeg probe (3-5x faster library scans without opening codecs or SwrContext)
    StreamFormat fmt;
    double probedDur = 0.0;
    TrackReplayGainInfo probedRg;
    if (AudioDecoder::probeFormat(out.path, fmt, probedDur, probedRg)) {
        if (out.sampleRate == 0) out.sampleRate = fmt.sampleRate;
        if (out.channels == 0) out.channels = fmt.channels;
        out.bitDepth = fmt.bitsPerSample;
        out.codec = fmt.codecName;
        if (out.durationSec <= 0.0 && probedDur > 0.0) {
            out.durationSec = probedDur;
        }
        if (out.bitrateKbps <= 0 && fmt.bitrate > 0) {
            out.bitrateKbps = static_cast<int>(fmt.bitrate / 1000);
        }
        if (!out.hasRgTrack && probedRg.hasTrackGain) {
            out.hasRgTrack = true;
            out.rgTrackGainDb = probedRg.trackGainDb;
            out.rgTrackPeak = probedRg.trackPeak;
        }
        if (!out.hasRgAlbum && probedRg.hasAlbumGain) {
            out.hasRgAlbum = true;
            out.rgAlbumGainDb = probedRg.albumGainDb;
            out.rgAlbumPeak = probedRg.albumPeak;
        }
    }

    if (out.title.empty()) {
        out.title = fs::path(out.path).stem().string();
    }
    return true;
}

bool MetadataReader::writeTags(const TrackRecord& track,
                               const std::string& lyrics,
                               bool updateLyrics,
                               std::string* error) {
    if (track.isCueTrack) {
        if (error) *error = "Cannot overwrite embedded tags on a virtual CUE sheet track.";
        return false;
    }
    if (!AudioDecoder::isLocalRegularFile(track.path)) {
        if (error) *error = "File does not exist locally: " + track.path;
        return false;
    }

    TagLib::FileRef ref(track.path.c_str(), false);
    if (ref.isNull() || !ref.tag()) {
        if (error) *error = "TagLib could not open file for writing: " + track.path;
        return false;
    }

    TagLib::PropertyMap props = ref.properties();
    auto setOrErase = [&](const char* key, const std::string& value) {
        if (value.empty()) props.erase(key);
        else props.replace(key, TagLib::StringList(TagLib::String(value, TagLib::String::UTF8)));
    };

    setOrErase("TITLE", track.title);
    setOrErase("ARTIST", track.artist);
    setOrErase("ALBUMARTIST", track.albumArtist);
    setOrErase("ALBUM", track.album);
    setOrErase("COMPOSER", track.composer);
    setOrErase("GENRE", track.genre);
    setOrErase("DATE", track.year > 0 ? std::to_string(track.year) : "");
    setOrErase("TRACKNUMBER", track.trackNumber > 0 ? std::to_string(track.trackNumber) : "");
    setOrErase("DISCNUMBER", track.discNumber > 0 ? std::to_string(track.discNumber) : "");
    if (updateLyrics) {
        setOrErase("LYRICS", lyrics);
    }

    ref.setProperties(props);
    if (!ref.save()) {
        if (error) *error = "Failed to save tags to file: " + track.path;
        return false;
    }
    return true;
}

bool MetadataReader::writeArtwork(const std::string& path,
                                  const std::vector<uint8_t>& imageBytes,
                                  const std::string& mimeType,
                                  std::string* error) {
    if (imageBytes.empty()) {
        if (error) *error = "Artwork data is empty.";
        return false;
    }
    if (!AudioDecoder::isLocalRegularFile(path)) {
        if (error) *error = "File does not exist locally: " + path;
        return false;
    }
    TagLib::FileRef ref(path.c_str(), false);
    if (ref.isNull()) {
        if (error) *error = "TagLib could not open file for artwork embedding: " + path;
        return false;
    }
    TagLib::VariantMap pic;
    pic["data"] = TagLib::ByteVector(reinterpret_cast<const char*>(imageBytes.data()),
                                     static_cast<unsigned int>(imageBytes.size()));
    pic["pictureType"] = TagLib::String("Front Cover");
    pic["mimeType"] = TagLib::String(mimeType.empty() ? "image/jpeg" : mimeType, TagLib::String::UTF8);
    pic["description"] = TagLib::String("Cover");
    ref.setComplexProperties("PICTURE", {pic});
    if (!ref.save()) {
        if (error) *error = "Format rejected embedded artwork write: " + path;
        return false;
    }
    return true;
}

std::string MetadataReader::readEmbeddedCueSheet(const std::string& path) {
    if (!AudioDecoder::isLocalRegularFile(path)) return {};
    TagLib::FileRef ref(path.c_str(), false);
    if (ref.isNull()) return {};
    const auto props = ref.properties();
    std::string cue = firstProp(props, "CUESHEET");
    return cue;
}

std::string MetadataReader::readEmbeddedLyrics(const std::string& path) {
    if (!AudioDecoder::isLocalRegularFile(path)) return {};
    TagLib::FileRef ref(path.c_str(), false);
    if (ref.isNull()) return {};
    const auto props = ref.properties();
    for (const char* key : {"LYRICS", "UNSYNCEDLYRICS", "USLT"}) {
        std::string val = firstProp(props, key);
        if (!val.empty()) return val;
    }
    return {};
}

ArtworkData MetadataReader::extractArtwork(const std::string& path) {
    ArtworkData art;
    if (!AudioDecoder::isLocalRegularFile(path)) return art;

    // 1. Embedded artwork via TagLib 2.x complexProperties("PICTURE")
    TagLib::FileRef ref(path.c_str(), false);
    if (!ref.isNull()) {
        const auto pics = ref.complexProperties("PICTURE");
        for (const auto& map : pics) {
            auto dataIt = map.find("data");
            if (dataIt != map.end()) {
                const TagLib::ByteVector bv = dataIt->second.toByteVector();
                if (!bv.isEmpty()) {
                    art.bytes.assign(reinterpret_cast<const uint8_t*>(bv.data()),
                                     reinterpret_cast<const uint8_t*>(bv.data()) + bv.size());
                    auto mimeIt = map.find("mimeType");
                    if (mimeIt != map.end()) {
                        art.mimeType = mimeIt->second.toString().to8Bit(true);
                    }
                    return art;
                }
            }
        }
    }

    // 2. Fallback to folder cover art
    std::error_code ec;
    const fs::path dir = fs::path(path).parent_path();
    if (fs::is_directory(dir, ec)) {
        static const std::vector<std::string> kNames = {
            "cover.jpg", "cover.jpeg", "cover.png", "cover.webp",
            "folder.jpg", "folder.jpeg", "folder.png", "front.jpg", "front.png", "album.jpg"
        };
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const std::string fn = toLower(entry.path().filename().string());
            if (std::find(kNames.begin(), kNames.end(), fn) != kNames.end()) {
                std::ifstream ifs(entry.path(), std::ios::binary);
                if (ifs) {
                    art.bytes.assign(std::istreambuf_iterator<char>(ifs),
                                     std::istreambuf_iterator<char>());
                    if (!art.bytes.empty()) return art;
                }
            }
        }
    }

    return art;
}

} // namespace harmonious
