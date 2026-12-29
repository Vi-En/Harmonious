#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace harmonious {

// 64-bit Recursive Ambiophonic Crosstalk Elimination (R.A.C.E.).
class Ambiophonics64 {
public:
    Ambiophonics64() = default;

    void configure(const AmbiophonicsConfig& config, uint32_t sampleRate);
    void reset();
    void process(double* interleaved, size_t frames, uint32_t channels);

private:
    bool enabled_ = false;
    uint32_t sampleRate_ = 48000;
    double atten_ = 0.707;
    double delaySamples_ = 3.0;
    double normGain_ = 0.74;
    double lpfCoeff_ = 0.5;

    std::vector<double> fbBufL_;
    std::vector<double> fbBufR_;
    size_t writePos_ = 0;
    double lpL_ = 0.0;
    double lpR_ = 0.0;
};

} // namespace harmonious
