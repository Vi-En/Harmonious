#pragma once

#include "harmonious/core/AudioFormat.h"
#include "harmonious/dsp/DspConfig.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace harmonious {

class Dither64 {
public:
    Dither64();

    void seed(uint64_t s);
    void configure(const DitherConfig& config, SampleFormat outputFormat,
                   uint32_t sampleRate, uint32_t channels, uint32_t significantBits = 0);
    void reset();

    // Quantizes (with optional dither & error-feedback noise shaping) and packs into dst.
    void processAndPack(const double* src, void* dst, size_t frames, bool bypassDither);

    DitherMode effectiveMode() const { return effectiveMode_; }
    uint32_t effectiveBits() const { return effectiveBits_; }

private:
    double nextUniform01();
    double nextDither(uint32_t ch);
    double applyNoiseShape(double x, uint32_t ch, int64_t& quantizedOut);

    DitherMode requestedMode_ = DitherMode::TPDF;
    DitherMode effectiveMode_ = DitherMode::TPDF;
    SampleFormat outputFormat_ = SampleFormat::Float32;
    uint32_t effectiveBits_ = 24;
    uint32_t channels_ = 2;
    double scale_ = 8388608.0;
    int64_t qMin_ = -8388608;
    int64_t qMax_ = 8388607;

    // xoshiro256** PRNG state
    uint64_t rngState_[4]{};

    // Per-channel state for high-pass TPDF and error-feedback noise shaping
    std::vector<double> prevRand_;
    static constexpr size_t kMaxErrTaps = 9;
    std::vector<std::array<double, kMaxErrTaps>> errHist_;
    std::array<double, kMaxErrTaps> shapeCoeffs_{};
    size_t shapeOrder_ = 0;
};

} // namespace harmonious
