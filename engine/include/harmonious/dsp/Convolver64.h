#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <complex>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace harmonious {

struct ConvolverInfo {
    bool loaded = false;
    std::string path;
    uint32_t channels = 0;
    size_t taps = 0;
    uint32_t nativeSampleRate = 0;
    uint32_t workingSampleRate = 0;
    std::string error;
};

// 64-bit Uniformly Partitioned Overlap-Save (UPOLS) FIR Convolver using FFTW3.
// Supports 1-channel (mono), 2-channel (stereo L/R), and 4-channel (true-stereo LL, LR, RL, RR) IRs.
class Convolver64 {
public:
    static constexpr size_t kBlockSize = 1024;
    static constexpr size_t kFftSize = kBlockSize * 2;
    static constexpr size_t kFreqBins = kFftSize / 2 + 1;
    static constexpr size_t kMaxIrFrames = 524288;

    Convolver64();
    ~Convolver64();

    Convolver64(const Convolver64&) = delete;
    Convolver64& operator=(const Convolver64&) = delete;

    void configure(const ConvolverConfig& config, uint32_t sampleRate);
    // Load directly from in-memory interleaved IR samples (for tests or procedural IRs).
    bool loadIrSamples(const double* interleaved, size_t frames, uint32_t irChannels,
                       uint32_t irSampleRate, uint32_t targetSampleRate,
                       bool normalize, const std::string& label = "memory");
    void clearIr();
    void reset();

    bool isActive() const { return enabled_ && info_.loaded && numPartitions_ > 0; }
    const ConvolverInfo& info() const { return info_; }

    // Processes interleaved audio in-place (zero allocations in steady-state).
    void process(double* interleaved, size_t frames, uint32_t channels);

private:
    void initPlans();
    void destroyPlans();
    bool buildPartitionsFromPlanar(const std::vector<std::vector<double>>& irCh,
                                   uint32_t irChannels,
                                   uint32_t targetSampleRate,
                                   bool normalize);
    void processBlock();

    ConvolverConfig config_{};
    ConvolverInfo info_{};
    bool enabled_ = false;
    uint32_t sampleRate_ = 48000;
    double wet_ = 1.0;
    double dry_ = 0.0;
    double preampLinear_ = 1.0;

    // FFTW plans & scratch buffers (64-bit)
    void* fwdPlan_ = nullptr;
    void* invPlan_ = nullptr;
    double* fftTime_ = nullptr;
    void* fftFreq_ = nullptr;

    size_t numPartitions_ = 0;
    uint32_t irChannels_ = 0; // 1, 2, or 4

    // Partitioned IR spectra: [filterIdx][partition][bin]
    // 1ch: filter 0 -> both L/R
    // 2ch: filter 0 -> L->L, filter 1 -> R->R
    // 4ch: 0 -> L->L, 1 -> L->R, 2 -> R->L, 3 -> R->R
    std::vector<std::vector<std::vector<std::complex<double>>>> irPart_;

    // Input overlap-save buffers (size kFftSize per channel)
    std::vector<double> inBufL_;
    std::vector<double> inBufR_;
    // FDL (frequency delay line) per input channel: [partition][bin]
    std::vector<std::vector<std::complex<double>>> fdlL_;
    std::vector<std::vector<std::complex<double>>> fdlR_;
    size_t fdlPos_ = 0;

    // Frequency accumulator & time-domain block queue
    std::vector<std::complex<double>> accL_;
    std::vector<std::complex<double>> accR_;
    std::vector<double> wetOutL_;
    std::vector<double> wetOutR_;
    std::vector<double> dryDelayL_;
    std::vector<double> dryDelayR_;
    size_t hopPos_ = 0;
};

} // namespace harmonious
