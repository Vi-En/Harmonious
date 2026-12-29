#pragma once

#include "harmonious/dsp/Biquad64.h"
#include "harmonious/dsp/DspConfig.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace harmonious {

class ParametricEq {
public:
    ParametricEq() = default;

    void configure(const ParametricEqConfig& config, uint32_t sampleRate, uint32_t channels);
    void reset();
    void process(double* interleaved, size_t frames);

    bool isEnabled() const { return enabled_; }
    bool isGraphicMode() const { return graphicMode_; }
    size_t activeBandCount() const;
    double compositeMagnitudeDb(double freqHz, double sampleRate) const;
    double compositeMagnitudeDbForChannel(double freqHz, double sampleRate, int channel) const;
    double compositePhaseRad(double freqHz, double sampleRate) const;
    double bandMagnitudeDb(size_t index, double freqHz, double sampleRate) const;
    bool hasDistinctChannelBands() const;

private:
    bool enabled_ = false;
    bool graphicMode_ = false;
    bool hasMidSide_ = false;
    double preampLinear_ = 1.0;
    uint32_t channels_ = 2;
    uint32_t sampleRate_ = 48000;
    std::vector<Biquad64> sections_;
    std::vector<bool> bandActive_;
    std::vector<EqChannel> bandChannels_;
    std::array<Biquad64, kGraphicEqBands> graphicSections_;
    std::array<bool, kGraphicEqBands> graphicActive_{};
};

} // namespace harmonious
