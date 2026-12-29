#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <atomic>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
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
// - Contiguous flat complex slabs (zero nested vector heap fragmentation)
// - Full-IR spectral peak normalization (handles linear-phase symmetric FIRs accurately)
// - Asynchronous background IR loading with atomic immutable shared_ptr swap
// - Click-free wet/dry mix smoothing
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
    // Load directly from in-memory interleaved IR samples (synchronous; used for tests/procedural IRs).
    bool loadIrSamples(const double* interleaved, size_t frames, uint32_t irChannels,
                       uint32_t irSampleRate, uint32_t targetSampleRate,
                       bool normalize, const std::string& label = "memory");
    void clearIr();
    void reset();

    bool isActive() const {
        auto ir = activeIr_.load(std::memory_order_acquire);
        return enabled_ && ir && ir->info.loaded && ir->numPartitions > 0;
    }
    ConvolverInfo info() const {
        std::lock_guard<std::mutex> lock(infoMutex_);
        return info_;
    }

    // Processes interleaved audio in-place (zero allocations in steady-state).
    void process(double* interleaved, size_t frames, uint32_t channels);

private:
    struct CompiledIr {
        ConvolverInfo info;
        size_t numPartitions = 0;
        uint32_t irChannels = 0; // 1, 2, or 4
        // Flat contiguous slab: [(filterIdx * numPartitions + partitionIdx) * kFreqBins + bin]
        std::vector<std::complex<double>> irSlab;
    };

    void initPlans();
    void destroyPlans();
    std::shared_ptr<CompiledIr> buildIrFromPlanar(const std::vector<std::vector<double>>& irCh,
                                                  uint32_t irChannels,
                                                  uint32_t targetSampleRate,
                                                  bool normalize);
    void installCompiledIr(std::shared_ptr<CompiledIr> ir);
    void processBlock(const CompiledIr& ir);

    ConvolverConfig config_{};
    mutable std::mutex infoMutex_;
    ConvolverInfo info_{};
    bool inMemoryIr_ = false;
    bool enabled_ = false;
    uint32_t sampleRate_ = 48000;
    double targetWet_ = 1.0;
    double currentWet_ = 1.0;
    double mixSlewCoeff_ = 0.0;
    double preampLinear_ = 1.0;
    double targetPreampLinear_ = 1.0;

    // FFTW plans & scratch buffers (64-bit)
    void* fwdPlan_ = nullptr;
    void* invPlan_ = nullptr;
    double* fftTime_ = nullptr;
    void* fftFreq_ = nullptr;

    std::atomic<std::shared_ptr<const CompiledIr>> activeIr_;
    std::mutex loadMutex_;
    std::atomic<uint64_t> loadGen_{0};
    std::atomic<bool> shuttingDown_{false};
    std::thread loaderThread_;

    // Input overlap-save buffers (size kFftSize per channel)
    std::vector<double> inBufL_;
    std::vector<double> inBufR_;
    // Flat contiguous FDL slabs: [partition * kFreqBins + bin]
    std::vector<std::complex<double>> fdlL_;
    std::vector<std::complex<double>> fdlR_;
    size_t fdlPartitions_ = 0;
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
