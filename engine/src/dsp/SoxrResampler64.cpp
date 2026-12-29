#include "harmonious/dsp/SoxrResampler64.h"

#include <soxr.h>

#include <algorithm>
#include <cmath>

namespace harmonious {

SoxrResampler64::~SoxrResampler64() {
    destroy();
}

void SoxrResampler64::destroy() {
    if (soxr_) {
        soxr_delete(soxr_);
        soxr_ = nullptr;
    }
    active_ = false;
    inRate_ = 0;
    outRate_ = 0;
    channels_ = 0;
}

uint32_t SoxrResampler64::computeTargetRate(uint32_t sourceRate, const ResamplerConfig& config,
                                            uint32_t maxSupportedRate) {
    if (sourceRate == 0) return 48000;
    if (maxSupportedRate == 0) maxSupportedRate = 384000;

    switch (config.mode) {
    case ResamplerMode::FollowSource:
        return sourceRate;
    case ResamplerMode::FixedRate:
        return std::min(config.fixedTargetRate > 0 ? config.fixedTargetRate : sourceRate,
                        maxSupportedRate);
    case ResamplerMode::Oversample2x: {
        uint32_t r = sourceRate * 2;
        return r <= maxSupportedRate ? r : sourceRate;
    }
    case ResamplerMode::Oversample4x: {
        uint32_t r = sourceRate * 4;
        if (r <= maxSupportedRate) return r;
        if (sourceRate * 2 <= maxSupportedRate) return sourceRate * 2;
        return sourceRate;
    }
    case ResamplerMode::MaxIntegerMultiple: {
        uint32_t best = sourceRate;
        for (uint32_t mult = 2; mult <= 16; ++mult) {
            uint64_t candidate = static_cast<uint64_t>(sourceRate) * mult;
            if (candidate <= maxSupportedRate) {
                best = static_cast<uint32_t>(candidate);
            } else {
                break;
            }
        }
        return best;
    }
    default:
        return sourceRate;
    }
}

bool SoxrResampler64::configure(uint32_t inRate, uint32_t outRate, uint32_t channels,
                                const ResamplerConfig& config) {
    if (inRate == 0 || outRate == 0 || channels == 0) {
        destroy();
        return false;
    }

    if (inRate == outRate) {
        destroy();
        inRate_ = inRate;
        outRate_ = outRate;
        channels_ = channels;
        config_ = config;
        active_ = false;
        return true;
    }

    if (soxr_ && inRate_ == inRate && outRate_ == outRate && channels_ == channels
        && config_ == config) {
        return true;
    }

    destroy();

    unsigned long recipe = SOXR_VHQ;
    switch (config.quality) {
    case ResamplerQuality::High:       recipe = SOXR_HQ; break;
    case ResamplerQuality::VeryHigh:   recipe = SOXR_VHQ; break;
    case ResamplerQuality::UltraSteep: recipe = SOXR_32_BITQ; break;
    }

    switch (config.phase) {
    case ResamplerPhase::Linear:       recipe |= SOXR_LINEAR_PHASE; break;
    case ResamplerPhase::Intermediate: recipe |= SOXR_INTERMEDIATE_PHASE; break;
    case ResamplerPhase::Minimum:      recipe |= SOXR_MINIMUM_PHASE; break;
    }

    if (config.quality == ResamplerQuality::UltraSteep) {
        recipe |= SOXR_STEEP_FILTER;
    }

    unsigned long flags = SOXR_DOUBLE_PRECISION | SOXR_HI_PREC_CLOCK;

    soxr_quality_spec_t qSpec = soxr_quality_spec(recipe, flags);
    qSpec.passband_end = std::clamp(config.passbandPercent / 100.0, 0.70, 0.995);
    if (config.allowAliasing) {
        qSpec.stopband_begin = 2.0 - qSpec.passband_end;
    }

    soxr_io_spec_t ioSpec = soxr_io_spec(SOXR_FLOAT64_I, SOXR_FLOAT64_I);
    soxr_runtime_spec_t rtSpec = soxr_runtime_spec(1);

    soxr_error_t err = nullptr;
    soxr_ = soxr_create(static_cast<double>(inRate),
                        static_cast<double>(outRate),
                        channels,
                        &err,
                        &ioSpec,
                        &qSpec,
                        &rtSpec);
    if (err || !soxr_) {
        destroy();
        return false;
    }

    inRate_ = inRate;
    outRate_ = outRate;
    channels_ = channels;
    config_ = config;
    active_ = true;
    return true;
}

void SoxrResampler64::reset() {
    if (soxr_) {
        soxr_clear(soxr_);
    }
}

size_t SoxrResampler64::process(const double* in, size_t inFrames, std::vector<double>& out) {
    if (!active_ || !soxr_ || !in || inFrames == 0) return 0;

    const double ratio = static_cast<double>(outRate_) / static_cast<double>(inRate_);
    const size_t estOut = static_cast<size_t>(std::ceil(inFrames * ratio)) + 64;
    const size_t base = out.size();
    out.resize(base + estOut * channels_);

    size_t idone = 0;
    size_t odone = 0;
    soxr_process(soxr_, in, inFrames, &idone,
                 out.data() + base, estOut, &odone);

    out.resize(base + odone * channels_);
    return odone;
}

size_t SoxrResampler64::flush(std::vector<double>& out) {
    if (!active_ || !soxr_) return 0;

    constexpr size_t kChunk = 1024;
    size_t total = 0;
    for (;;) {
        const size_t base = out.size();
        out.resize(base + kChunk * channels_);
        size_t odone = 0;
        soxr_process(soxr_, nullptr, 0, nullptr, out.data() + base, kChunk, &odone);
        out.resize(base + odone * channels_);
        total += odone;
        if (odone == 0) break;
    }
    return total;
}

} // namespace harmonious
