#pragma once

#include "harmonious/core/MeterSnapshot.h"
#include "harmonious/core/RingBuffer.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace harmonious {

class SpectrumAnalyzer {
public:
    static constexpr size_t kFftSize = 4096;

    SpectrumAnalyzer();
    ~SpectrumAnalyzer();

    SpectrumAnalyzer(const SpectrumAnalyzer&) = delete;
    SpectrumAnalyzer& operator=(const SpectrumAnalyzer&) = delete;

    // Called from audio thread (lock-free, zero allocation).
    void pushInterleaved(const double* data, size_t frames, uint32_t channels, uint32_t sampleRate);
    void reset();

    // Called from UI thread (runs FFTW r2c transform with smoothing).
    void computeSpectrum(std::array<float, kSpectrumBins>& outBinsDb, uint32_t& outSampleRate);

private:
    SpscRingBuffer<double> tapRing_{16384};
    std::atomic<uint32_t> sampleRate_{48000};
    std::vector<double> timeBuf_;
    std::vector<double> window_;
    std::vector<double> fftIn_;
    void* fftOut_ = nullptr;
    void* plan_ = nullptr;
    std::array<float, kSpectrumBins> smoothDb_{};
};

} // namespace harmonious
