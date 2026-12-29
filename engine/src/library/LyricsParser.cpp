#include "harmonious/library/LyricsParser.h"
#include "harmonious/library/TrackMetadata.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>

namespace fs = std::filesystem;

namespace harmonious {

int LyricsDocument::activeLineIndex(double posSec) const {
    if (!synced || lines.empty()) return -1;
    int active = -1;
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        if (lines[i].timeSec >= 0.0 && lines[i].timeSec <= posSec + 0.05) {
            active = i;
        } else if (lines[i].timeSec > posSec + 0.05) {
            break;
        }
    }
    return active;
}

LyricsDocument LyricsParser::parseText(const std::string& rawText, const std::string& source) {
    LyricsDocument doc;
    doc.source = source;
    if (rawText.empty()) return doc;

    std::string text = rawText;
    if (text.size() >= 3 && static_cast<uint8_t>(text[0]) == 0xEF
        && static_cast<uint8_t>(text[1]) == 0xBB && static_cast<uint8_t>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    const std::regex reOffset(R"(^\s*\[offset\s*:\s*([+-]?\d+)\s*\])", std::regex::icase);
    const std::regex reTime(R"(\[(\d{1,3}):(\d{2})(?:[.:](\d{1,3}))?\])");
    const std::regex reMetaTag(R"(^\s*\[(ar|ti|al|by|re|ve|length|au|id)\s*:.*\]\s*$)", std::regex::icase);

    double offsetSec = 0.0;
    bool anyTimed = false;
    std::vector<LyricLine> plainLines;

    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::smatch m;
        if (std::regex_search(line, m, reOffset)) {
            offsetSec = static_cast<double>(std::atoi(m[1].str().c_str())) / 1000.0;
            continue;
        }
        if (std::regex_match(line, reMetaTag)) {
            continue;
        }

        // Collect all [mm:ss.xx] timestamps on this line
        std::vector<double> times;
        auto begin = std::sregex_iterator(line.begin(), line.end(), reTime);
        auto end = std::sregex_iterator();
        size_t lastEnd = 0;
        for (auto it = begin; it != end; ++it) {
            const int mm = std::atoi((*it)[1].str().c_str());
            const int ss = std::atoi((*it)[2].str().c_str());
            double frac = 0.0;
            if ((*it)[3].matched) {
                const std::string fsStr = (*it)[3].str();
                frac = static_cast<double>(std::atoi(fsStr.c_str()));
                if (fsStr.size() == 1) frac /= 10.0;
                else if (fsStr.size() == 2) frac /= 100.0;
                else frac /= 1000.0;
            }
            times.push_back(static_cast<double>(mm) * 60.0 + static_cast<double>(ss) + frac);
            lastEnd = static_cast<size_t>(it->position() + it->length());
        }

        if (!times.empty()) {
            anyTimed = true;
            std::string body = line.substr(lastEnd);
            while (!body.empty() && std::isspace(static_cast<unsigned char>(body.front()))) body.erase(body.begin());
            for (double t : times) {
                doc.lines.push_back({std::max(0.0, t + offsetSec), body});
            }
        } else {
            plainLines.push_back({-1.0, line});
        }
    }

    if (anyTimed) {
        doc.synced = true;
        std::stable_sort(doc.lines.begin(), doc.lines.end(),
                         [](const LyricLine& a, const LyricLine& b) { return a.timeSec < b.timeSec; });
    } else {
        doc.synced = false;
        doc.lines = std::move(plainLines);
    }
    return doc;
}

LyricsDocument LyricsParser::loadForTrack(const std::string& audioPath) {
    if (audioPath.empty()) return {};

    const fs::path p(audioPath);
    const fs::path lrcPath = p.parent_path() / (p.stem().string() + ".lrc");
    std::error_code ec;
    if (fs::is_regular_file(lrcPath, ec)) {
        std::ifstream ifs(lrcPath, std::ios::binary);
        if (ifs) {
            std::ostringstream oss;
            oss << ifs.rdbuf();
            auto doc = parseText(oss.str(), "sidecar .lrc");
            if (!doc.empty()) return doc;
        }
    }

    // Embedded TagLib lyrics
    const std::string emb = MetadataReader::readEmbeddedLyrics(audioPath);
    if (!emb.empty()) {
        auto doc = parseText(emb, "embedded tag");
        if (!doc.empty()) return doc;
    }

    // Fallback plain sidecar .txt
    const fs::path txtPath = p.parent_path() / (p.stem().string() + ".txt");
    if (fs::is_regular_file(txtPath, ec)) {
        std::ifstream ifs(txtPath, std::ios::binary);
        if (ifs) {
            std::ostringstream oss;
            oss << ifs.rdbuf();
            auto doc = parseText(oss.str(), "sidecar .txt");
            if (!doc.empty()) return doc;
        }
    }

    return {};
}

} // namespace harmonious
