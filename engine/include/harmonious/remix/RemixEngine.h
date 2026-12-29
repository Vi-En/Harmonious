#pragma once

#include "harmonious/decode/AudioDecoder.h"
#include "harmonious/dsp/SoxrResampler64.h"
#include "harmonious/dsp/TimePitch64.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace harmonious {

inline constexpr int kRemixLanes = 4; // 0=Vocals, 1=Drums, 2=Bass, 3=Other

struct StemLaneConfig {
    std::string trackKey;
    std::string trackTitle;
    std::string stemPath;     // Cached FLAC stem path (or any local audio file for testing)
    double sourceBpm = 120.0;
    int sourceKey = -1;       // 0..23 or -1 unknown
    double gainDb = 0.0;      // -60..+12
    double pan = 0.0;         // -1 (L) .. +1 (R)
    bool muted = false;
    bool solo = false;
    double offsetMs = 0.0;    // -2000..+2000 beat alignment nudge
    double manualPitchSemitones = 0.0;
    double manualTempoRatio = 1.0;
};

struct RemixConfig {
    double masterBpm = 120.0;
    int masterKey = -1; // -1 = no key lock
    bool autoSync = true;
    std::array<StemLaneConfig, kRemixLanes> lanes{};
};

// Non-destructive 4-lane 64-bit real-time & offline stem mixer with RubberBand BPM/Key Auto-Sync.
class RemixEngine {
public:
    RemixEngine();
    ~RemixEngine() = default;

    RemixEngine(const RemixEngine&) = delete;
    RemixEngine& operator=(const RemixEngine&) = delete;

    static const char* laneName(int lane);

    bool configure(const RemixConfig& cfg, std::string* error = nullptr);
    void updateParameters(const RemixConfig& cfg); // Lock-safe live gain/pan/mute/solo/tempo/pitch update
    RemixConfig config() const;

    uint32_t sampleRate() const { return outRate_; }
    double durationSeconds() const { return maxDurationSec_; }

    void seekSeconds(double sec);
    size_t readMixedFrames(double* dstInterleavedStereo, size_t maxFrames);

    // Offline non-destructive export to a brand-new 24-bit FLAC or WAV file.
    bool exportMixToFile(const std::string& outPath,
                         bool asFlac,
                         const std::function<void(double progress01)>& progress,
                         std::atomic<bool>& cancel,
                         std::string* error = nullptr);

private:
    struct LaneRuntime {
        AudioDecoder decoder;
        SoxrResampler64 resampler;
        TimePitch64 timePitch;
        std::string openedPath;
        double durationSec = 0.0;
        std::vector<double> staging;
        size_t stagingOff = 0;
        size_t delayFramesRemaining = 0;
        double lastTempo = 1.0;
        double lastPitch = 0.0;
    };

    void reconfigureLaneDsp(int idx, const StemLaneConfig& lc);
    size_t pullLaneFrames(int idx, double* outStereo, size_t maxFrames);

    mutable std::mutex mutex_;
    RemixConfig config_;
    std::array<LaneRuntime, kRemixLanes> runtimes_;
    uint32_t outRate_ = 44100;
    double maxDurationSec_ = 0.0;
    double cursorSec_ = 0.0;
};

} // namespace harmonious
