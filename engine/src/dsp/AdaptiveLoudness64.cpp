#include "harmonious/dsp/AdaptiveLoudness64.h"

#include <algorithm>

namespace harmonious {

void AdaptiveLoudness64::configure(const AdaptiveLoudnessConfig& config, double currentVolumeDb,
                                   uint32_t sampleRate, uint32_t channels) {
    const double sr = sampleRate > 0 ? static_cast<double>(sampleRate) : 48000.0;
    const double strength = std::clamp(config.strength, 0.0, 1.0);
    const double attenDb = std::max(0.0, config.referenceDb - currentVolumeDb);

    bassDb_ = std::min(12.0, attenDb * 0.35 * strength);
    trebleDb_ = std::min(6.0, attenDb * 0.16 * strength);
    active_ = config.enabled && (bassDb_ > 0.05 || trebleDb_ > 0.05);

    lowShelf_.setChannels(channels > 0 ? channels : 2);
    highShelf_.setChannels(channels > 0 ? channels : 2);
    if (active_) {
        lowShelf_.configure(FilterType::LowShelf, 85.0, bassDb_, 0.65, sr);
        highShelf_.configure(FilterType::HighShelf, 9500.0, trebleDb_, 0.70, sr);
    } else {
        lowShelf_.setIdentity();
        highShelf_.setIdentity();
    }
}

void AdaptiveLoudness64::reset() {
    lowShelf_.reset();
    highShelf_.reset();
}

void AdaptiveLoudness64::process(double* interleaved, size_t frames, uint32_t channels) {
    if (!active_ || frames == 0) return;
    lowShelf_.process(interleaved, frames, channels);
    highShelf_.process(interleaved, frames, channels);
}

} // namespace harmonious
