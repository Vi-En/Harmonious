#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace harmonious {

class Biquad64 {
public:
    Biquad64() = default;

    void setIdentity();
    void configure(FilterType type, double freqHz, double gainDb, double q, double sampleRate);
    void setChannels(uint32_t channels);
    void reset();

    double processSample(double x, uint32_t ch);
    void process(double* interleaved, size_t frames, uint32_t channels);
    void processSingleChannel(double* interleaved, size_t frames, uint32_t channels, uint32_t targetCh);

    std::complex<double> complexResponse(double freqHz, double sampleRate) const;
    double magnitudeDb(double freqHz, double sampleRate) const;
    double phaseRad(double freqHz, double sampleRate) const;

    bool isActive() const { return active_; }

    // Creates 2 cascaded biquads for a 4th-order Butterworth HP or LP filter.
    static void makeButterworth4th(bool highPass, double cutoffHz, double sampleRate,
                                   Biquad64& stage1, Biquad64& stage2);

private:
    double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0;
    double a1_ = 0.0, a2_ = 0.0;
    double tb0_ = 1.0, tb1_ = 0.0, tb2_ = 0.0;
    double ta1_ = 0.0, ta2_ = 0.0;
    double coeffSlew_ = 0.0; // ~8 ms exponential slew; 0.0 = snap immediately
    bool initialized_ = false;
    bool active_ = false;
    std::vector<double> z1_;
    std::vector<double> z2_;
};

} // namespace harmonious
