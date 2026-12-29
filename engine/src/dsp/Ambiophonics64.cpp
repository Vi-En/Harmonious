#include "harmonious/dsp/Ambiophonics64.h"

#include <algorithm>
#include <cmath>

namespace harmonious {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

void Ambiophonics64::configure(const AmbiophonicsConfig& config, uint32_t sampleRate) {
    enabled_ = config.enabled;
    sampleRate_ = sampleRate > 0 ? sampleRate : 48000;
    if (!enabled_) return;

    // Strict BIBO stability clamp on feedback attenuation (<= 0.80)
    const double attenDb = std::clamp(config.attenuationDb, 1.5, 18.0);
    atten_ = std::min(0.80, std::pow(10.0, -attenDb / 20.0));
    normGain_ = 1.0 / (1.0 + 0.5 * atten_);

    const double delayUs = std::clamp(config.delayUs, 30.0, 200.0);
    delaySamples_ = std::max(1.0, (delayUs * 1e-6) * static_cast<double>(sampleRate_));

    const size_t maxCap = std::max<size_t>(16, static_cast<size_t>(std::ceil(200.0e-6 * static_cast<double>(sampleRate_))) + 16);
    if (fbBufL_.size() < maxCap) {
        fbBufL_.assign(maxCap, 0.0);
        fbBufR_.assign(maxCap, 0.0);
        writePos_ = 0;
        lpL_ = lpR_ = 0.0;
    }

    const double fc = std::clamp(config.lpfCutoffHz, 1000.0, static_cast<double>(sampleRate_) * 0.45);
    lpfCoeff_ = std::exp(-2.0 * kPi * fc / static_cast<double>(sampleRate_));
}

void Ambiophonics64::reset() {
    std::fill(fbBufL_.begin(), fbBufL_.end(), 0.0);
    std::fill(fbBufR_.begin(), fbBufR_.end(), 0.0);
    writePos_ = 0;
    lpL_ = lpR_ = 0.0;
}

void Ambiophonics64::process(double* interleaved, size_t frames, uint32_t channels) {
    if (!enabled_ || channels < 2 || frames == 0 || fbBufL_.empty()) return;

    const size_t N = fbBufL_.size();
    const double dIntFloor = std::floor(delaySamples_);
    const size_t d0 = static_cast<size_t>(dIntFloor);
    const size_t d1 = d0 + 1;
    const double frac = delaySamples_ - dIntFloor;
    const double oneMinusLpf = 1.0 - lpfCoeff_;

    for (size_t i = 0; i < frames; ++i) {
        double& L = interleaved[i * channels];
        double& R = interleaved[i * channels + 1];

        const size_t r0L = (writePos_ + N - (d0 % N)) % N;
        const size_t r1L = (writePos_ + N - (d1 % N)) % N;
        const double delL = fbBufL_[r0L] * (1.0 - frac) + fbBufL_[r1L] * frac;
        const double delR = fbBufR_[r0L] * (1.0 - frac) + fbBufR_[r1L] * frac;

        lpL_ = oneMinusLpf * delL + lpfCoeff_ * lpL_;
        lpR_ = oneMinusLpf * delR + lpfCoeff_ * lpR_;

        const double outL = (L - atten_ * lpR_) * normGain_;
        const double outR = (R - atten_ * lpL_) * normGain_;

        fbBufL_[writePos_] = outL;
        fbBufR_[writePos_] = outR;
        writePos_ = (writePos_ + 1) % N;

        L = outL;
        R = outR;
    }
}

} // namespace harmonious
