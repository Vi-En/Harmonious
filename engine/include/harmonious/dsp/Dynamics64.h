#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace harmonious {

class Dynamics64 {
public:
    Dynamics64() = default;

    void configure(const DynamicsConfig& config, uint32_t sampleRate, uint32_t channels);
    void reset();

    void processCompressor(double* interleaved, size_t frames);
    void processLimiter(double* interleaved, size_t frames);

    double currentCompGainReductionDb() const { return lastCompGrDb_; }
    double currentLimiterGainReductionDb() const { return lastLimGrDb_; }
    size_t limiterLatencyFrames() const { return lookaheadFrames_; }

private:
    uint32_t sampleRate_ = 48000;
    uint32_t channels_ = 2;

    // Compressor
    bool compEnabled_ = false;
    double compThresholdDb_ = -18.0;
    double compRatio_ = 3.0;
    double compKneeDb_ = 6.0;
    double compMakeupLinear_ = 1.0;
    double compAttackCoeff_ = 0.0;
    double compReleaseCoeff_ = 0.0;
    double compEnvDb_ = -120.0;
    double lastCompGrDb_ = 0.0;

    // Lookahead brickwall limiter
    bool limiterEnabled_ = true;
    bool softClip_ = false;
    double ceilingLinear_ = 0.96605; // -0.3 dBFS
    double limReleaseCoeff_ = 0.0;
    size_t lookaheadFrames_ = 1;
    size_t maxLookaheadCap_ = 0;
    std::vector<double> delayBuf_;
    std::deque<std::pair<uint64_t, double>> peakDeque_; // O(1) monotonic sliding-window max
    uint64_t limSampleIdx_ = 0;
    size_t delayWrite_ = 0;
    double limGain_ = 1.0;
    double lastLimGrDb_ = 0.0;
};

} // namespace harmonious
