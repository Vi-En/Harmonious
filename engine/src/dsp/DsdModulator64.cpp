#include "harmonious/dsp/DsdModulator64.h"
#include "harmonious/core/SamplePacking.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace harmonious {

uint32_t DsdModulator64::outputRateForMode(DsdOutputMode mode) {
    switch (mode) {
    case DsdOutputMode::DoP64:        return 176400; // 16 DSD bits per frame = 2.8224 MHz
    case DsdOutputMode::DoP128:       return 352800; // 16 DSD bits per frame = 5.6448 MHz
    case DsdOutputMode::NativeDsd64:  return 88200;  // 32 DSD bits per frame = 2.8224 MHz
    case DsdOutputMode::NativeDsd128: return 176400; // 32 DSD bits per frame = 5.6448 MHz
    case DsdOutputMode::Off:
    default:                          return 0;
    }
}

bool DsdModulator64::isNativeMode(DsdOutputMode mode) {
    return mode == DsdOutputMode::NativeDsd64 || mode == DsdOutputMode::NativeDsd128;
}

void DsdModulator64::configure(const DsdOutputConfig& config, uint32_t inRate,
                               uint32_t channels, SampleFormat outFmt) {
    config_ = config;
    inRate_ = inRate > 0 ? inRate : 48000;
    channels_ = channels > 0 ? channels : 2;
    outFmt_ = outFmt;
    gainLinear_ = std::pow(10.0, std::clamp(config.gainDb, -18.0, 0.0) / 20.0);

    active_ = (config.mode != DsdOutputMode::Off);
    if (!active_) {
        upsampler_.destroy();
        return;
    }

    // Upsample stage feeds 16x linear oversampling per DoP frame (176.4 kHz for DSD64, 352.8 kHz for DSD128)
    const uint32_t stageRate = (config.mode == DsdOutputMode::DoP128 || config.mode == DsdOutputMode::NativeDsd128)
        ? 352800u
        : 176400u;

    ResamplerConfig rcfg;
    rcfg.quality = ResamplerQuality::VeryHigh;
    rcfg.phase = ResamplerPhase::Linear;
    if (inRate_ != stageRate) {
        upsampler_.configure(inRate_, stageRate, channels_, rcfg);
    } else {
        upsampler_.destroy();
    }

    if (int1_.size() != channels_) {
        int1_.assign(channels_, 0.0);
        int2_.assign(channels_, 0.0);
        prevSample_.assign(channels_, 0.0);
    }
    bitAccum_.clear();
}

void DsdModulator64::reset() {
    upsampler_.reset();
    std::fill(int1_.begin(), int1_.end(), 0.0);
    std::fill(int2_.begin(), int2_.end(), 0.0);
    std::fill(prevSample_.begin(), prevSample_.end(), 0.0);
    dopMarkerToggle_ = false;
    bitAccum_.clear();
}

uint8_t DsdModulator64::modulateSampleToByte(double target, uint32_t ch) {
    // 2nd-order error-feedback Sigma-Delta Modulator (8 oversampled 1-bit PDM ticks per byte)
    // Linearly interpolates from prevSample_ to target across 8 sub-steps for smooth HF response.
    const double p = prevSample_[ch];
    double s1 = int1_[ch];
    double s2 = int2_[ch];
    uint8_t outByte = 0;

    for (int bit = 7; bit >= 0; --bit) {
        const double t = static_cast<double>(8 - bit) * (1.0 / 8.0);
        const double x = p + (target - p) * t;
        const double y = (s2 >= 0.0) ? 1.0 : -1.0;
        const double err = x - y;
        s1 = std::clamp(s1 + err, -4.0, 4.0);
        s2 = std::clamp(s2 + s1 + 0.5 * err, -4.0, 4.0);
        if (y > 0.0) outByte |= static_cast<uint8_t>(1u << bit);
    }

    int1_[ch] = s1;
    int2_[ch] = s2;
    prevSample_[ch] = target;
    return outByte;
}

size_t DsdModulator64::processAndPack(const double* in, size_t inFrames, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    if (!active_ || !in || inFrames == 0) return 0;

    const double* src = in;
    size_t stageFrames = inFrames;
    if (upsampler_.isActive()) {
        upBuf_.clear();
        stageFrames = upsampler_.process(in, inFrames, upBuf_);
        if (stageFrames == 0) return 0;
        src = upBuf_.data();
    }

    const uint32_t ch = channels_;
    const double g = gainLinear_;

    if (!isNativeMode(config_.mode)) {
        // DoP v1.1: each frame carries 16 PDM bits per channel with alternating 0x05 / 0xFA MSB marker
        const size_t bps = (outFmt_ == SampleFormat::S24_3LE) ? 3 : 4;
        outBytes.resize(stageFrames * ch * bps, 0);

        for (size_t i = 0; i < stageFrames; ++i) {
            const uint8_t marker = dopMarkerToggle_ ? 0xFA : 0x05;
            dopMarkerToggle_ = !dopMarkerToggle_;

            for (uint32_t c = 0; c < ch; ++c) {
                const double s = std::clamp(src[i * ch + c] * g, -0.95, 0.95);
                // 16 bits = 2 PDM bytes linearly interpolated across the entire 16-bit frame
                const double mid = 0.5 * (prevSample_[c] + s);
                const uint8_t bHi = modulateSampleToByte(mid, c);
                const uint8_t bLo = modulateSampleToByte(s, c);

                const size_t idx = (i * ch + c) * bps;
                if (outFmt_ == SampleFormat::S24_3LE) {
                    outBytes[idx + 0] = bLo;
                    outBytes[idx + 1] = bHi;
                    outBytes[idx + 2] = marker;
                } else {
                    // S32LE: 24-bit DoP word left-shifted into top 3 bytes (MSB aligned)
                    outBytes[idx + 0] = 0;
                    outBytes[idx + 1] = bLo;
                    outBytes[idx + 2] = bHi;
                    outBytes[idx + 3] = marker;
                }
            }
        }
        return stageFrames;
    }

    // Native DSD U32: 2 stage frames (4 bytes = 32 PDM bits) per Native DSD32 frame
    const size_t prevBytes = bitAccum_.size();
    const size_t addedFrames = stageFrames;
    bitAccum_.resize(prevBytes + addedFrames * ch * 2);
    for (size_t i = 0; i < addedFrames; ++i) {
        for (uint32_t c = 0; c < ch; ++c) {
            const double s = std::clamp(src[i * ch + c] * g, -0.95, 0.95);
            const double mid = 0.5 * (prevSample_[c] + s);
            bitAccum_[prevBytes + (i * ch + c) * 2 + 0] = modulateSampleToByte(mid, c);
            bitAccum_[prevBytes + (i * ch + c) * 2 + 1] = modulateSampleToByte(s, c);
        }
    }

    const size_t totalStageFrames = bitAccum_.size() / (ch * 2);
    const size_t outDsdFrames = totalStageFrames / 2;
    if (outDsdFrames == 0) return 0;

    outBytes.resize(outDsdFrames * ch * 4);
    for (size_t f = 0; f < outDsdFrames; ++f) {
        const size_t sf0 = f * 2;
        const size_t sf1 = f * 2 + 1;
        for (uint32_t c = 0; c < ch; ++c) {
            const uint8_t b0 = bitAccum_[(sf0 * ch + c) * 2 + 0];
            const uint8_t b1 = bitAccum_[(sf0 * ch + c) * 2 + 1];
            const uint8_t b2 = bitAccum_[(sf1 * ch + c) * 2 + 0];
            const uint8_t b3 = bitAccum_[(sf1 * ch + c) * 2 + 1];
            uint8_t* dst = outBytes.data() + (f * ch + c) * 4;
            if (outFmt_ == SampleFormat::DsdU32LE) {
                dst[0] = b3; dst[1] = b2; dst[2] = b1; dst[3] = b0;
            } else {
                dst[0] = b0; dst[1] = b1; dst[2] = b2; dst[3] = b3;
            }
        }
    }

    const size_t consumedBytes = outDsdFrames * 2 * ch * 2;
    bitAccum_.erase(bitAccum_.begin(), bitAccum_.begin() + consumedBytes);
    return outDsdFrames;
}

} // namespace harmonious
