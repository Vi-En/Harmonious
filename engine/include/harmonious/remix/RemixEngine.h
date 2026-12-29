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
    double sourceFirstBeatSec = 0.0; // Detected downbeat phase offset for beat-1 Auto-Sync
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
    bool autoSync = false; // Default OFF: keep each track at its own natural speed/pitch unless user opts in
    std::array<StemLaneConfig, kRemixLanes> lanes{};
};

// Non-destructive 4-lane 64-bit real-time & offline stem mixer with RubberBand BPM/Key Auto-Sync,
// beat-1 downbeat phase alignment, lock-free live lane controls, pre-allocated buffers,
// tempo-scaled seek/duration, and per-lane peak metering.
class RemixEngine {
public:
    RemixEngine();
    ~RemixEngine() = default;

    RemixEngine(const RemixEngine&) = delete;
    RemixEngine& operator=(const RemixEngine&) = delete;

    static const char* laneName(int lane);

    bool configure(const RemixConfig& cfg, std::string* error = nullptr);
    void updateParameters(const RemixConfig& cfg); // Lock-free live gain/pan/mute/solo/offset updates
    RemixConfig config() const;

    uint32_t sampleRate() const { return outRate_; }
    double durationSeconds() const { return maxDurationSec_; }
    float lanePeakDb(int lane) const;

    void seekSeconds(double sec);
    size_t readMixedFrames(double* dstInterleavedStereo, size_t maxFrames);

    // Offline non-destructive export to a brand-new 24-bit FLAC or WAV file.
    bool exportMixToFile(const std::string& outPath,
                         bool asFlac,
                         const std::function<void(double progress01)>& progress,
                         std::atomic<bool>& cancel,
                         std::string* error = nullptr);

private:
    struct LiveLaneAtomics {
        std::atomic<double> gainDb{0.0};
        std::atomic<double> pan{0.0};
        std::atomic<bool> muted{false};
        std::atomic<bool> solo{false};
        std::atomic<double> offsetMs{0.0};
        std::atomic<double> tempoRatio{1.0};
        std::atomic<double> pitchSemitones{0.0};
        std::atomic<float> peakDb{-96.0f};
    };

    struct LaneRuntime {
        AudioDecoder decoder;
        SoxrResampler64 resampler;
        TimePitch64 timePitch;
        std::string openedPath;
        double sourceDurationSec = 0.0;
        std::vector<double> staging;
        size_t stagingOff = 0;
        std::vector<double> rawBuf;
        std::vector<double> stereoBuf;
        std::vector<double> rsOutBuf;
        int64_t delayFramesRemaining = 0;
        double appliedOffsetMs = 0.0;
        double phaseAlignOffsetSec = 0.0;
        double lastTempo = 1.0;
        double lastPitch = 0.0;
    };

    double computeLaneTempo(const StemLaneConfig& lc) const;
    double computeLanePitch(const StemLaneConfig& lc) const;
    double computePhaseOffsetSec(int idx) const;
    void recomputeMaxDurationLocked();
    void reconfigureLaneDsp(int idx, double tempo, double pitchSt);
    size_t pullLaneFrames(int idx, double* outStereo, size_t maxFrames);

    mutable std::mutex mutex_;
    RemixConfig config_;
    std::array<LiveLaneAtomics, kRemixLanes> live_;
    std::array<LaneRuntime, kRemixLanes> runtimes_;
    std::vector<double> mixLaneBuf_;
    std::atomic<bool> dspDirty_{false};
    uint32_t outRate_ = 44100;
    double maxDurationSec_ = 0.0;
    double cursorSec_ = 0.0;
    double masterPhaseRefSec_ = 0.0;
};

} // namespace harmonious
