#pragma once

#include <string>
#include <vector>

namespace harmonious {

struct LoudnessResult {
    bool ok = false;
    double integratedLufs = -70.0;
    double loudnessRangeLu = 0.0;
    double truePeakLinear = 0.0;
    double truePeakDbtp = -120.0;
    double replayGainDb = 0.0;
    double dynamicRangeDb = 0.0; // TT-DR estimate (dB)
    std::string error;
};

struct AlbumTrackSpec {
    std::string path;
    double startSec = 0.0;
    double endSec = 0.0;
};

class LoudnessScanner {
public:
    static LoudnessResult scanFile(const std::string& path,
                                   double targetLufs = -18.0,
                                   double startSec = 0.0,
                                   double endSec = 0.0);
    static LoudnessResult scanAlbum(const std::vector<std::string>& paths,
                                    double targetLufs = -18.0);
    static LoudnessResult scanAlbumSegments(const std::vector<AlbumTrackSpec>& tracks,
                                            double targetLufs = -18.0);
};

} // namespace harmonious
