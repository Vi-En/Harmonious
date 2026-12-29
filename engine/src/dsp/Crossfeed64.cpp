#include "harmonious/dsp/Crossfeed64.h"

#include <algorithm>
#include <cmath>

namespace harmonious {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

void Crossfeed64::presetParams(CrossfeedPreset preset, double& cutoffHz, double& feedDb) {
    switch (preset) {
    case CrossfeedPreset::DefaultBauer:
        cutoffHz = 700.0;
        feedDb = 4.5;
        break;
    case CrossfeedPreset::CMoy:
        cutoffHz = 700.0;
        feedDb = 6.0;
        break;
    case CrossfeedPreset::JanMeier:
        cutoffHz = 650.0;
        feedDb = 9.5;
        break;
    case CrossfeedPreset::Custom:
    default:
        break;
    }
}

void Crossfeed64::configure(const CrossfeedConfig& config, uint32_t sampleRate) {
    enabled_ = config.enabled;
    if (!enabled_ || sampleRate == 0) return;

    double cutoffHz = config.cutoffHz;
    double feedDb = config.feedDb;
    if (config.preset != CrossfeedPreset::Custom) {
        presetParams(config.preset, cutoffHz, feedDb);
    }

    cutoffHz = std::clamp(cutoffHz, 200.0, 2000.0);
    feedDb = std::clamp(feedDb, 1.0, 15.0);

    const double sr = static_cast<double>(sampleRate);
    // Bauer crossfeed matching classic BS2B formulation at arbitrary sample rates
    const double g = std::pow(10.0, -feedDb / 20.0);
    const double gBoost = 1.0 / (1.0 - g + 1.0); // normalization factor so DC sum stays <= 0 dB
    const double omega = 2.0 * kPi * cutoffHz / sr;

    // Cross-channel 1st-order low-pass filter: y[n] = a0_lo * x[n] + b1_lo * y[n-1]
    const double xLo = std::exp(-omega);
    b1_lo_ = xLo;
    a0_lo_ = (1.0 - xLo) * g;

    // Direct-channel 1st-order high-shelf filter boosting above cutoff to match acoustic HRTF shadow
    const double b1h = std::exp(-omega / (g > 0.01 ? std::sqrt(g) : 0.1));
    const double highGain = 1.0;
    const double lowGain = 1.0 - g;
    b1_hi_ = b1h;
    const double k = (highGain - lowGain) * b1h;
    a0_hi_ = highGain + (lowGain - highGain) * (1.0 - b1h) * 0.5;
    // Simpler exact first-order shelf: DC = lowGain, Nyquist = highGain
    (void)k;
    const double tanHalf = std::tan(std::min(omega * 0.5, kPi * 0.45));
    const double norm = 1.0 / (1.0 + tanHalf);
    a0_hi_ = (lowGain * tanHalf + highGain) * norm;
    a1_hi_ = (lowGain * tanHalf - highGain) * norm;
    b1_hi_ = (tanHalf - 1.0) * norm; // Note: y[n] = a0*x[n] + a1*x[n-1] - b1*y[n-1]

    gain_ = gBoost * 1.4142135623730951; // keep unity on mono signals
    if (gain_ > 1.0) gain_ = 1.0;
}

void Crossfeed64::reset() {
    loL_ = loR_ = 0.0;
    hiInL_ = hiOutL_ = 0.0;
    hiInR_ = hiOutR_ = 0.0;
}

void Crossfeed64::process(double* interleaved, size_t frames, uint32_t channels) {
    if (!enabled_ || channels < 2 || frames == 0) return;

    for (size_t i = 0; i < frames; ++i) {
        double& L = interleaved[i * channels];
        double& R = interleaved[i * channels + 1];
        const double inL = L;
        const double inR = R;

        // Low-pass cross-feed paths
        loL_ = a0_lo_ * inL + b1_lo_ * loL_;
        loR_ = a0_lo_ * inR + b1_lo_ * loR_;

        // High-shelf direct paths
        const double dirL = a0_hi_ * inL + a1_hi_ * hiInL_ - b1_hi_ * hiOutL_;
        hiInL_ = inL;
        hiOutL_ = dirL;

        const double dirR = a0_hi_ * inR + a1_hi_ * hiInR_ - b1_hi_ * hiOutR_;
        hiInR_ = inR;
        hiOutR_ = dirR;

        L = (dirL + loR_) * gain_;
        R = (dirR + loL_) * gain_;
    }
}

} // namespace harmonious
