#pragma once

#include "harmonious/core/AudioFormat.h"
#include "harmonious/dsp/DspConfig.h"
#include "harmonious/dsp/SoxrResampler64.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace harmonious {

// Real-time 64-bit PCM -> DSD64 (2.8224 MHz) / DSD128 (5.6448 MHz) Sigma-Delta Modulator
// supporting DoP v1.1 (0x05/0xFA markers) and Native DSD (U32 BE/LE).
class DsdModulator64 {
public:
    DsdModulator64() = default;

    void configure(const DsdOutputConfig& config, uint32_t inRate, uint32_t channels, SampleFormat outFmt);
    void reset();

    bool isActive() const { return active_; }
    DsdOutputMode mode() const { return config_.mode; }

    static uint32_t outputRateForMode(DsdOutputMode mode);
    static bool isNativeMode(DsdOutputMode mode);

    // Modulates interleaved 64-bit PCM frames into packed DoP or Native DSD bytes in outBytes.
    // Returns number of output frames written at outputRateForMode(mode).
    size_t processAndPack(const double* in, size_t inFrames, std::vector<uint8_t>& outBytes);

private:
    uint8_t modulateSampleToByte(double target, uint32_t ch);

    DsdOutputConfig config_{};
    bool active_ = false;
    uint32_t inRate_ = 48000;
    uint32_t channels_ = 2;
    SampleFormat outFmt_ = SampleFormat::S32LE;
    SoxrResampler64 upsampler_;
    double gainLinear_ = 0.5;
    bool dopMarkerToggle_ = false; // alternates 0x05 / 0xFA

    // 2nd-order error-feedback SDM state per channel
    std::vector<double> int1_;
    std::vector<double> int2_;
    std::vector<double> prevSample_;
    std::vector<double> upBuf_;
    std::vector<uint8_t> bitAccum_; // stores pending bytes for Native DSD32 packing
};

} // namespace harmonious
