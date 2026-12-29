#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <cstddef>
#include <cstdint>
#include <vector>

struct soxr;

namespace harmonious {

class SoxrResampler64 {
public:
    SoxrResampler64() = default;
    ~SoxrResampler64();

    SoxrResampler64(const SoxrResampler64&) = delete;
    SoxrResampler64& operator=(const SoxrResampler64&) = delete;

    bool configure(uint32_t inRate, uint32_t outRate, uint32_t channels, const ResamplerConfig& config);
    void destroy();
    void reset();

    bool isActive() const { return active_; }
    uint32_t inputRate() const { return inRate_; }
    uint32_t outputRate() const { return outRate_; }

    // Appends resampled interleaved double samples into out.
    size_t process(const double* in, size_t inFrames, std::vector<double>& out);
    size_t flush(std::vector<double>& out);

    static uint32_t computeTargetRate(uint32_t sourceRate, const ResamplerConfig& config,
                                      uint32_t maxSupportedRate = 384000);

private:
    soxr* soxr_ = nullptr;
    bool active_ = false;
    uint32_t inRate_ = 0;
    uint32_t outRate_ = 0;
    uint32_t channels_ = 0;
    ResamplerConfig config_{};
};

} // namespace harmonious
