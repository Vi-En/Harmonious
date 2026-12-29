#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace RubberBand { class RubberBandStretcher; }

namespace harmonious {

// Studio-quality Pitch & Tempo processor backed by Rubber Band Library (R3 / R2).
class TimePitch64 {
public:
    TimePitch64();
    ~TimePitch64();

    TimePitch64(const TimePitch64&) = delete;
    TimePitch64& operator=(const TimePitch64&) = delete;

    void configure(const TimePitchConfig& config, uint32_t sampleRate, uint32_t channels);
    void reset();

    bool isActive() const { return active_; }

    // Appends processed interleaved double samples into out.
    size_t process(const double* in, size_t inFrames, std::vector<double>& out);
    size_t flush(std::vector<double>& out);

private:
    void rebuildStretcher();

    TimePitchConfig config_{};
    uint32_t sampleRate_ = 48000;
    uint32_t channels_ = 2;
    bool active_ = false;
    bool lastFormants_ = true;
    bool lastR3_ = true;

    std::unique_ptr<RubberBand::RubberBandStretcher> stretcher_;
    std::vector<std::vector<float>> inPlanar_;
    std::vector<const float*> inPtrs_;
    std::vector<std::vector<float>> outPlanar_;
    std::vector<float*> outPtrs_;
};

} // namespace harmonious
