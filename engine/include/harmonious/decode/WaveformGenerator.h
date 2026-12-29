#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace harmonious {

struct WaveformData {
    std::vector<uint8_t> peaks; // 0..255
    std::vector<uint8_t> rms;   // 0..255

    bool empty() const { return peaks.empty(); }
};

class WaveformGenerator {
public:
    static WaveformData generate(const std::string& path,
                                 double startSec = 0.0,
                                 double endSec = 0.0,
                                 size_t numBuckets = 400);
};

} // namespace harmonious
