#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <cstddef>
#include <cstdint>

namespace harmonious {

// 64-bit stereo-linked RMS Automatic Gain Control with noise gate.
class Agc64 {
public:
    Agc64() = default;

    void configure(const AgcConfig& config, uint32_t sampleRate);
    void reset();
    void process(double* interleaved, size_t frames, uint32_t channels);

    double currentGainDb() const { return currentGainDb_; }

private:
    bool enabled_ = false;
    double targetDb_ = -14.0;
    double maxBoostDb_ = 12.0;
    double maxCutDb_ = 12.0;
    double gateDb_ = -55.0;
    double attackCoeff_ = 0.0;
    double releaseCoeff_ = 0.0;
    double envAttackAlpha_ = 0.01;
    double envReleaseAlpha_ = 0.001;
    double rmsEnvSq_ = 1e-6;
    double currentGainDb_ = 0.0;
};

} // namespace harmonious
