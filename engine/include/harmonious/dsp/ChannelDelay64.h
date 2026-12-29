#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace harmonious {

// Independent Left/Right fractional time-delay alignment (0.0 .. 50.0 ms).
class ChannelDelay64 {
public:
    ChannelDelay64() = default;

    void configure(const ChannelDelayConfig& config, uint32_t sampleRate);
    void reset();
    void process(double* interleaved, size_t frames, uint32_t channels);

    bool isActive() const { return active_; }

private:
    bool active_ = false;
    double delaySamplesL_ = 0.0;
    double delaySamplesR_ = 0.0;
    std::vector<double> ringL_;
    std::vector<double> ringR_;
    size_t writePos_ = 0;
};

} // namespace harmonious
