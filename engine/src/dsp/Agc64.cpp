#include "harmonious/dsp/Agc64.h"

#include <algorithm>
#include <cmath>

namespace harmonious {

void Agc64::configure(const AgcConfig& config, uint32_t sampleRate) {
    enabled_ = config.enabled;
    targetDb_ = std::clamp(config.targetDb, -36.0, -3.0);
    maxBoostDb_ = std::clamp(config.maxBoostDb, 0.0, 24.0);
    maxCutDb_ = std::clamp(config.maxCutDb, 0.0, 24.0);
    gateDb_ = std::clamp(config.gateDb, -90.0, -20.0);

    const double sr = sampleRate > 0 ? static_cast<double>(sampleRate) : 48000.0;
    attackCoeff_ = std::exp(-1.0 / (std::max(0.005, config.attackMs * 0.001) * sr));
    releaseCoeff_ = std::exp(-1.0 / (std::max(0.020, config.releaseMs * 0.001) * sr));
    envAttackAlpha_ = 1.0 - std::exp(-1.0 / (0.002 * sr));
    envReleaseAlpha_ = 1.0 - std::exp(-1.0 / (0.020 * sr));
}

void Agc64::reset() {
    rmsEnvSq_ = 1e-6;
    currentGainDb_ = 0.0;
}

void Agc64::process(double* interleaved, size_t frames, uint32_t channels) {
    if (!enabled_ || !interleaved || frames == 0 || channels == 0) {
        currentGainDb_ = 0.0;
        return;
    }

    for (size_t i = 0; i < frames; ++i) {
        double* f = interleaved + i * channels;
        double sq = 0.0;
        for (uint32_t c = 0; c < channels; ++c) sq += f[c] * f[c];
        sq /= static_cast<double>(channels);

        // Scale RMS envelope alphas accurately by sample rate (~2 ms attack, ~20 ms release).
        const double envAlpha = (sq > rmsEnvSq_) ? envAttackAlpha_ : envReleaseAlpha_;
        rmsEnvSq_ = (1.0 - envAlpha) * rmsEnvSq_ + envAlpha * sq;
        const double rmsDb = 10.0 * std::log10(std::max(rmsEnvSq_, 1e-12));

        // Noise gate freezes gain during quiet passages/silence
        if (rmsDb > gateDb_) {
            const double desiredDb = std::clamp(targetDb_ - rmsDb, -maxCutDb_, maxBoostDb_);
            const double coeff = (desiredDb < currentGainDb_) ? attackCoeff_ : releaseCoeff_;
            currentGainDb_ = coeff * currentGainDb_ + (1.0 - coeff) * desiredDb;
        }

        const double g = std::pow(10.0, currentGainDb_ / 20.0);
        for (uint32_t c = 0; c < channels; ++c) f[c] *= g;
    }
}

} // namespace harmonious
