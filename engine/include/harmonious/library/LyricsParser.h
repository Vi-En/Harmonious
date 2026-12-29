#pragma once

#include <string>
#include <vector>

namespace harmonious {

struct LyricLine {
    double timeSec = -1.0; // -1.0 for unsynced lines
    std::string text;
};

struct LyricsDocument {
    bool synced = false;
    std::string source; // e.g., "sidecar .lrc", "embedded tag", "sidecar .txt"
    std::vector<LyricLine> lines;

    bool empty() const { return lines.empty(); }
    int activeLineIndex(double posSec) const;
};

class LyricsParser {
public:
    static LyricsDocument loadForTrack(const std::string& audioPath);
    static LyricsDocument parseText(const std::string& text, const std::string& source = "text");
};

} // namespace harmonious
