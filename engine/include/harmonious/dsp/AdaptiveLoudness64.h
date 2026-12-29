#pragma once

#include "harmonious/dsp/Biquad64.h"
#include "harmonious/dsp/DspConfig.h"

#include <cstddef>
#include <cstdint>

namespace harmonious {

// ISO 226 volume-linked adaptive equal-loudness compensation.
class AdaptiveLoudness64 {
public:
    AdaptiveLoudness64() = default;

    void configure(const AdaptiveLoudnessConfig& config, double currentVolumeDb,
                   uint32_t sampleRate, uint32_t channels);
    void reset();
    void process(double* interleaved, size_t frames, uint32_t channels);

    bool isActive() const { return active_; }
    double bassBoostDb() const { return bassDb_; }
    double trebleBoostDb() const { return trebleDb_; }

private:
    bool active_ = false;
    double bassDb_ = 0.0;
    double trebleDb_ = 0.0;
    Biquad64 lowShelf_;
    Biquad64 highShelf_;
};

} // namespace harmonious
