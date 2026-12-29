#include "harmonious/dsp/ChannelDelay64.h"

#include <algorithm>
#include <cmath>

namespace harmonious {

void ChannelDelay64::configure(const ChannelDelayConfig& config, uint32_t sampleRate) {
    const double sr = sampleRate > 0 ? static_cast<double>(sampleRate) : 48000.0;
    const double msL = std::clamp(config.leftMs, 0.0, 50.0);
    const double msR = std::clamp(config.rightMs, 0.0, 50.0);
    active_ = config.enabled && (msL > 1e-4 || msR > 1e-4);
    if (!active_) return;

    delaySamplesL_ = msL * 0.001 * sr;
    delaySamplesR_ = msR * 0.001 * sr;
    // Pre-allocate full 50 ms max delay capacity once per sample rate so dragging knobs never wipes audio.
    const size_t maxCap = static_cast<size_t>(std::ceil(0.050 * sr)) + 8;
    if (ringL_.size() < maxCap) {
        ringL_.assign(maxCap, 0.0);
        ringR_.assign(maxCap, 0.0);
        writePos_ = 0;
    }
}

void ChannelDelay64::reset() {
    std::fill(ringL_.begin(), ringL_.end(), 0.0);
    std::fill(ringR_.begin(), ringR_.end(), 0.0);
    writePos_ = 0;
}

void ChannelDelay64::process(double* interleaved, size_t frames, uint32_t channels) {
    if (!active_ || channels < 2 || frames == 0 || ringL_.empty()) return;

    const size_t N = ringL_.size();
    auto readFrac = [&](const std::vector<double>& ring, double delay) {
        if (delay <= 1e-6) return ring[writePos_];
        const double dFloor = std::floor(delay);
        const size_t d0 = static_cast<size_t>(dFloor) % N;
        const size_t d1 = (d0 + 1) % N;
        const double frac = delay - dFloor;
        const size_t r0 = (writePos_ + N - d0) % N;
        const size_t r1 = (writePos_ + N - d1) % N;
        return ring[r0] * (1.0 - frac) + ring[r1] * frac;
    };

    for (size_t i = 0; i < frames; ++i) {
        double& L = interleaved[i * channels];
        double& R = interleaved[i * channels + 1];
        ringL_[writePos_] = L;
        ringR_[writePos_] = R;
        L = readFrac(ringL_, delaySamplesL_);
        R = readFrac(ringR_, delaySamplesR_);
        writePos_ = (writePos_ + 1) % N;
    }
}

} // namespace harmonious
