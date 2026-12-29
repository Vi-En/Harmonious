#include "harmonious/dsp/ParametricEq.h"

#include <algorithm>
#include <cmath>

namespace harmonious {

void ParametricEq::configure(const ParametricEqConfig& config, uint32_t sampleRate, uint32_t channels) {
    sampleRate_ = sampleRate > 0 ? sampleRate : 48000;
    channels_ = channels > 0 ? channels : 2;
    enabled_ = config.enabled;
    graphicMode_ = config.graphicMode;
    preampLinear_ = std::pow(10.0, std::clamp(config.preampDb, -36.0, 24.0) / 20.0);

    // 10-band ISO octave graphic EQ
    for (size_t i = 0; i < kGraphicEqBands; ++i) {
        graphicSections_[i].setChannels(channels_);
        const double g = config.graphicGainsDb[i];
        if (std::abs(g) > 1e-4) {
            graphicSections_[i].configure(FilterType::Peaking, kGraphicEqFreqs[i], g, 1.414,
                                          static_cast<double>(sampleRate_));
            graphicActive_[i] = graphicSections_[i].isActive();
        } else {
            graphicSections_[i].setIdentity();
            graphicActive_[i] = false;
        }
    }

    // Up to 60-band parametric EQ with per-channel Stereo/L/R/M/S routing.
    // Preserve active filter states across band-count changes to eliminate blind-toggle clicks.
    const size_t count = std::min(config.bands.size(), kMaxEqBands);
    if (sections_.size() < count) sections_.resize(count);
    if (sections_.size() > count) sections_.resize(count);
    bandActive_.assign(count, false);
    bandChannels_.assign(count, EqChannel::Stereo);
    hasMidSide_ = false;

    for (size_t i = 0; i < count; ++i) {
        const auto& b = config.bands[i];
        bandChannels_[i] = b.channel;
        sections_[i].setChannels(channels_);
        if (b.enabled) {
            sections_[i].configure(b.type, b.freqHz, b.gainDb, b.q,
                                   static_cast<double>(sampleRate_));
            bandActive_[i] = sections_[i].isActive();
            if (bandActive_[i] && (b.channel == EqChannel::Mid || b.channel == EqChannel::Side)) {
                hasMidSide_ = true;
            }
        } else {
            sections_[i].setIdentity();
            bandActive_[i] = false;
        }
    }
}

void ParametricEq::reset() {
    for (auto& s : sections_) s.reset();
    for (auto& g : graphicSections_) g.reset();
}

void ParametricEq::process(double* interleaved, size_t frames) {
    if (!enabled_ || frames == 0) return;

    const size_t samples = frames * channels_;
    if (std::abs(preampLinear_ - 1.0) > 1e-9) {
        const double g = preampLinear_;
        for (size_t i = 0; i < samples; ++i) {
            interleaved[i] *= g;
        }
    }

    if (graphicMode_) {
        for (size_t i = 0; i < kGraphicEqBands; ++i) {
            if (graphicActive_[i]) {
                graphicSections_[i].process(interleaved, frames, channels_);
            }
        }
        return;
    }

    // Standard Stereo / Left / Right bands first
    for (size_t i = 0; i < sections_.size(); ++i) {
        if (!bandActive_[i]) continue;
        const EqChannel ch = bandChannels_[i];
        if (ch == EqChannel::Stereo) {
            sections_[i].process(interleaved, frames, channels_);
        } else if (ch == EqChannel::Left) {
            sections_[i].processSingleChannel(interleaved, frames, channels_, 0);
        } else if (ch == EqChannel::Right && channels_ >= 2) {
            sections_[i].processSingleChannel(interleaved, frames, channels_, 1);
        }
    }

    // Exact reversible Mid/Side matrix if any M/S bands are active
    if (hasMidSide_ && channels_ >= 2) {
        for (size_t n = 0; n < frames; ++n) {
            double& L = interleaved[n * channels_];
            double& R = interleaved[n * channels_ + 1];
            const double m = 0.5 * (L + R);
            const double s = 0.5 * (L - R);
            L = m;
            R = s;
        }
        for (size_t i = 0; i < sections_.size(); ++i) {
            if (!bandActive_[i]) continue;
            if (bandChannels_[i] == EqChannel::Mid) {
                sections_[i].processSingleChannel(interleaved, frames, channels_, 0);
            } else if (bandChannels_[i] == EqChannel::Side) {
                sections_[i].processSingleChannel(interleaved, frames, channels_, 1);
            }
        }
        for (size_t n = 0; n < frames; ++n) {
            double& M = interleaved[n * channels_];
            double& S = interleaved[n * channels_ + 1];
            const double l = M + S;
            const double r = M - S;
            M = l;
            S = r;
        }
    }
}

size_t ParametricEq::activeBandCount() const {
    size_t count = 0;
    if (graphicMode_) {
        for (bool a : graphicActive_) if (a) ++count;
        return count;
    }
    for (bool a : bandActive_) if (a) ++count;
    return count;
}

bool ParametricEq::hasDistinctChannelBands() const {
    if (graphicMode_) return false;
    for (size_t i = 0; i < sections_.size(); ++i) {
        if (bandActive_[i] && (bandChannels_[i] == EqChannel::Left || bandChannels_[i] == EqChannel::Right)) {
            return true;
        }
    }
    return false;
}

double ParametricEq::compositeMagnitudeDbForChannel(double freqHz, double sampleRate, int channel) const {
    if (sampleRate <= 0.0) return 0.0;
    std::complex<double> resp{1.0, 0.0};
    if (graphicMode_) {
        for (size_t i = 0; i < kGraphicEqBands; ++i) {
            if (graphicActive_[i]) {
                resp *= graphicSections_[i].complexResponse(freqHz, sampleRate);
            }
        }
    } else {
        for (size_t i = 0; i < sections_.size(); ++i) {
            if (!bandActive_[i]) continue;
            const EqChannel ch = bandChannels_[i];
            if (channel == 0 && ch == EqChannel::Right) continue;
            if (channel == 1 && ch == EqChannel::Left) continue;
            resp *= sections_[i].complexResponse(freqHz, sampleRate);
        }
    }
    return 20.0 * std::log10(std::max(std::abs(resp), 1e-12));
}

double ParametricEq::compositeMagnitudeDb(double freqHz, double sampleRate) const {
    if (sampleRate <= 0.0) return 0.0;
    std::complex<double> resp{preampLinear_, 0.0};
    if (graphicMode_) {
        for (size_t i = 0; i < kGraphicEqBands; ++i) {
            if (graphicActive_[i]) {
                resp *= graphicSections_[i].complexResponse(freqHz, sampleRate);
            }
        }
    } else {
        for (size_t i = 0; i < sections_.size(); ++i) {
            if (bandActive_[i]) {
                resp *= sections_[i].complexResponse(freqHz, sampleRate);
            }
        }
    }
    return 20.0 * std::log10(std::max(std::abs(resp), 1e-12));
}

double ParametricEq::compositePhaseRad(double freqHz, double sampleRate) const {
    if (sampleRate <= 0.0) return 0.0;
    std::complex<double> resp{1.0, 0.0};
    if (graphicMode_) {
        for (size_t i = 0; i < kGraphicEqBands; ++i) {
            if (graphicActive_[i]) {
                resp *= graphicSections_[i].complexResponse(freqHz, sampleRate);
            }
        }
    } else {
        for (size_t i = 0; i < sections_.size(); ++i) {
            if (bandActive_[i]) {
                resp *= sections_[i].complexResponse(freqHz, sampleRate);
            }
        }
    }
    return std::arg(resp);
}

double ParametricEq::bandMagnitudeDb(size_t index, double freqHz, double sampleRate) const {
    if (graphicMode_) {
        if (index >= kGraphicEqBands || !graphicActive_[index]) return 0.0;
        return graphicSections_[index].magnitudeDb(freqHz, sampleRate);
    }
    if (index >= sections_.size() || !bandActive_[index]) return 0.0;
    return sections_[index].magnitudeDb(freqHz, sampleRate);
}

} // namespace harmonious
