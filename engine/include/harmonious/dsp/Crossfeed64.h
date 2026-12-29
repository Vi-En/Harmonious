#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <cstddef>
#include <cstdint>

namespace harmonious {

// Native 64-bit Bauer stereophonic-to-binaural crossfeed filter.
class Crossfeed64 {
public:
    Crossfeed64() = default;

    void configure(const CrossfeedConfig& config, uint32_t sampleRate);
    void reset();
    void process(double* interleaved, size_t frames, uint32_t channels);

    static void presetParams(CrossfeedPreset preset, double& cutoffHz, double& feedDb);

private:
    bool enabled_ = false;
    double a0_lo_ = 1.0, b1_lo_ = 0.0;
    double a0_hi_ = 1.0, a1_hi_ = 0.0, b1_hi_ = 0.0;
    double gain_ = 1.0;

    // Filter state (stereo)
    double loL_ = 0.0, loR_ = 0.0;
    double hiInL_ = 0.0, hiOutL_ = 0.0;
    double hiInR_ = 0.0, hiOutR_ = 0.0;
};

} // namespace harmonious
