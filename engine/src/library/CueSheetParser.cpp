#include "harmonious/library/CueSheetParser.h"
#include "harmonious/decode/AudioDecoder.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace harmonious {

namespace {

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string unquote(const std::string& s) {
    const std::string t = trim(s);
    if (t.size() >= 2 && t.front() == '"' && t.back() == '"') {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

std::string toUpper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

double parseCueTime(const std::string& mmssff) {
    int mm = 0, ss = 0, ff = 0;
    if (std::sscanf(mmssff.c_str(), "%d:%d:%d", &mm, &ss, &ff) >= 2) {
        return static_cast<double>(mm) * 60.0 + static_cast<double>(ss) + static_cast<double>(ff) / 75.0;
    }
    return 0.0;
}

std::string resolveLocalAudioFile(const std::string& baseDir, const std::string& fileRef) {
    if (fileRef.empty() || fileRef.find("://") != std::string::npos) return {};
    fs::path p = fs::path(baseDir) / fileRef;
    std::error_code ec;
    if (fs::is_regular_file(p, ec)) {
        return fs::canonical(p, ec).string();
    }
    // Common lossless collection pattern: .cue references .wav, actual file is .flac/.wv/.ape/.m4a
    const std::string stem = p.stem().string();
    for (const char* ext : {".flac", ".wv", ".ape", ".alac", ".m4a", ".wav", ".aiff", ".aif", ".opus", ".mp3"}) {
        fs::path cand = fs::path(baseDir) / (stem + ext);
        if (fs::is_regular_file(cand, ec)) {
            return fs::canonical(cand, ec).string();
        }
    }
    return {};
}

} // namespace

std::vector<TrackRecord> CueSheetParser::parseFile(const std::string& cuePath,
                                                   std::vector<std::string>* referencedImagePaths) {
    if (!AudioDecoder::isLocalRegularFile(cuePath)) return {};
    std::ifstream ifs(cuePath, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string text = oss.str();
    // Strip UTF-8 BOM if present
    if (text.size() >= 3 && static_cast<uint8_t>(text[0]) == 0xEF
        && static_cast<uint8_t>(text[1]) == 0xBB && static_cast<uint8_t>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
    const std::string baseDir = fs::path(cuePath).parent_path().string();
    return parseTextInternal(text, baseDir, cuePath, "", referencedImagePaths);
}

std::vector<TrackRecord> CueSheetParser::parseEmbedded(const std::string& cueText,
                                                       const std::string& audioPath) {
    if (cueText.empty() || !AudioDecoder::isLocalRegularFile(audioPath)) return {};
    const std::string baseDir = fs::path(audioPath).parent_path().string();
    return parseTextInternal(cueText, baseDir, audioPath, audioPath, nullptr);
}

std::vector<TrackRecord> CueSheetParser::parseTextInternal(
    const std::string& cueText,
    const std::string& baseDir,
    const std::string& cueSourcePath,
    const std::string& forcedAudioPath,
    std::vector<std::string>* referencedImagePaths) {

    std::string albumTitle, albumPerformer, albumGenre;
    int albumYear = 0;
    std::string currentAudioPath = forcedAudioPath;
    std::set<std::string> seenImages;

    struct RawCueTrack {
        int trackNum = 0;
        std::string title;
        std::string performer;
        std::string audioPath;
        double startSec = 0.0;
        bool hasIndex01 = false;
    };

    std::vector<RawCueTrack> rawTracks;
    RawCueTrack* cur = nullptr;

    std::istringstream iss(cueText);
    std::string line;
    while (std::getline(iss, line)) {
        line = trim(line);
        if (line.empty()) continue;

        const size_t sp = line.find(' ');
        const std::string cmd = toUpper(sp == std::string::npos ? line : line.substr(0, sp));
        const std::string arg = sp == std::string::npos ? std::string() : trim(line.substr(sp + 1));

        if (cmd == "REM") {
            const size_t sp2 = arg.find(' ');
            const std::string rkey = toUpper(sp2 == std::string::npos ? arg : arg.substr(0, sp2));
            const std::string rval = sp2 == std::string::npos ? std::string() : unquote(arg.substr(sp2 + 1));
            if (rkey == "GENRE") albumGenre = rval;
            else if (rkey == "DATE") albumYear = std::atoi(rval.c_str());
        } else if (cmd == "PERFORMER") {
            const std::string val = unquote(arg);
            if (cur) cur->performer = val;
            else albumPerformer = val;
        } else if (cmd == "TITLE") {
            const std::string val = unquote(arg);
            if (cur) cur->title = val;
            else albumTitle = val;
        } else if (cmd == "FILE") {
            if (forcedAudioPath.empty()) {
                // Parse quoted or unquoted filename before WAVE/MP3/FLAC/BINARY token
                std::string fname;
                if (!arg.empty() && arg[0] == '"') {
                    const size_t endQ = arg.find('"', 1);
                    if (endQ != std::string::npos) fname = arg.substr(1, endQ - 1);
                } else {
                    const size_t spF = arg.find(' ');
                    fname = spF == std::string::npos ? arg : arg.substr(0, spF);
                }
                const std::string resolved = resolveLocalAudioFile(baseDir, fname);
                if (!resolved.empty()) {
                    currentAudioPath = resolved;
                    seenImages.insert(resolved);
                } else {
                    currentAudioPath.clear();
                }
            } else {
                seenImages.insert(forcedAudioPath);
            }
        } else if (cmd == "TRACK") {
            int num = 0;
            char typeBuf[32] = {0};
            if (std::sscanf(arg.c_str(), "%d %31s", &num, typeBuf) >= 2
                && toUpper(typeBuf) == "AUDIO") {
                rawTracks.emplace_back();
                cur = &rawTracks.back();
                cur->trackNum = num;
                cur->audioPath = currentAudioPath;
            } else {
                cur = nullptr;
            }
        } else if (cmd == "INDEX" && cur) {
            int idxNum = -1;
            char timeBuf[32] = {0};
            if (std::sscanf(arg.c_str(), "%d %31s", &idxNum, timeBuf) >= 2 && idxNum == 1) {
                cur->startSec = parseCueTime(timeBuf);
                cur->hasIndex01 = true;
            }
        }
    }

    if (referencedImagePaths) {
        for (const auto& img : seenImages) referencedImagePaths->push_back(img);
    }

    // Build TrackRecord entries using base audio file metadata
    std::vector<TrackRecord> result;
    for (size_t i = 0; i < rawTracks.size(); ++i) {
        const auto& rt = rawTracks[i];
        if (!rt.hasIndex01 || rt.audioPath.empty()) continue;

        TrackRecord base;
        if (!MetadataReader::readFile(rt.audioPath, base)) continue;

        double endSec = base.durationSec;
        if (i + 1 < rawTracks.size() && rawTracks[i + 1].audioPath == rt.audioPath
            && rawTracks[i + 1].hasIndex01 && rawTracks[i + 1].startSec > rt.startSec) {
            endSec = rawTracks[i + 1].startSec;
        }

        TrackRecord tr = base;
        tr.isCueTrack = true;
        tr.cueSourcePath = cueSourcePath;
        tr.trackNumber = rt.trackNum;
        tr.segmentKey = rt.audioPath + "#cue=" + std::to_string(rt.trackNum);
        tr.startSec = rt.startSec;
        tr.endSec = (endSec > rt.startSec) ? endSec : base.durationSec;
        tr.durationSec = std::max(0.0, tr.endSec - tr.startSec);
        tr.title = !rt.title.empty() ? rt.title : ("Track " + std::to_string(rt.trackNum));
        tr.artist = !rt.performer.empty() ? rt.performer : albumPerformer;
        tr.albumArtist = albumPerformer;
        tr.album = !albumTitle.empty() ? albumTitle : base.album;
        tr.genre = !albumGenre.empty() ? albumGenre : base.genre;
        tr.year = albumYear > 0 ? albumYear : base.year;
        result.push_back(std::move(tr));
    }

    return result;
}

} // namespace harmonious
