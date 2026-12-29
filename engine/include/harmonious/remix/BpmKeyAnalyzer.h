#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace harmonious {

struct TrackAnalysis {
    double bpm = 0.0;          // 60.0..180.0 (0 = unknown), refined to sub-BPM precision
    double firstBeatSec = 0.0; // Detected downbeat phase offset in [0, 60/bpm)
    int musicalKey = -1;       // 0..11 = C..B Major, 12..23 = C..B Minor (-1 = unknown)
    double confidence = 0.0;   // 0..1

    bool valid() const { return bpm > 0.0 || musicalKey >= 0; }
};

// Pure C++20 offline BPM (spectral-flux autocorrelation) and Key (Krumhansl-Schmuckler chromagram) analyzer.
class BpmKeyAnalyzer {
public:
    static TrackAnalysis analyzeFile(const std::string& path, double startSec = 0.0, double endSec = 0.0);
    static TrackAnalysis analyzeMono(const double* samples, size_t numSamples, uint32_t sampleRate);

    // Returns human-readable key with Camelot notation, e.g. "C Major (8B)" / "A Minor (8A)".
    static std::string keyName(int keyIndex);
    // Short label, e.g. "Am (8A)".
    static std::string keyShortName(int keyIndex);
    // Shortest pitch shift in semitones [-6, +6] to move fromKey to toKey (ignoring Major/Minor mode or matching relative).
    static int semitonesBetween(int fromKey, int toKey);
};

} // namespace harmonious
