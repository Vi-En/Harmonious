#include "harmonious/dsp/TimePitch64.h"

#include <rubberband/RubberBandStretcher.h>

#include <algorithm>
#include <cmath>

namespace harmonious {

TimePitch64::TimePitch64() = default;
TimePitch64::~TimePitch64() = default;

void TimePitch64::rebuildStretcher() {
    using RBS = RubberBand::RubberBandStretcher;
    RBS::Options opts = RBS::OptionProcessRealTime | RBS::OptionPitchHighQuality;
    opts |= config_.highQualityR3 ? RBS::OptionEngineFiner : RBS::OptionEngineFaster;
    opts |= config_.preserveFormants ? RBS::OptionFormantPreserved : RBS::OptionFormantShifted;

    stretcher_ = std::make_unique<RBS>(sampleRate_, channels_, opts);
    stretcher_->setMaxProcessSize(8192);
    lastFormants_ = config_.preserveFormants;
    lastR3_ = config_.highQualityR3;

    inPlanar_.assign(channels_, {});
    inPtrs_.resize(channels_, nullptr);
    outPlanar_.assign(channels_, {});
    outPtrs_.resize(channels_, nullptr);
}

void TimePitch64::configure(const TimePitchConfig& config, uint32_t sampleRate, uint32_t channels) {
    const uint32_t sr = sampleRate > 0 ? sampleRate : 48000;
    const uint32_t ch = channels > 0 ? channels : 2;

    const double tempo = std::clamp(config.tempoRatio, 0.5, 2.0);
    const double pitchSt = std::clamp(config.pitchSemitones, -12.0, 12.0);

    config_ = config;
    config_.tempoRatio = tempo;
    config_.pitchSemitones = pitchSt;

    active_ = config.enabled && (std::abs(tempo - 1.0) >= 1e-4 || std::abs(pitchSt) >= 1e-3);
    if (!active_) {
        sampleRate_ = sr;
        channels_ = ch;
        return;
    }

    const bool needRebuild = !stretcher_
        || sampleRate_ != sr
        || channels_ != ch
        || lastFormants_ != config_.preserveFormants
        || lastR3_ != config_.highQualityR3;

    sampleRate_ = sr;
    channels_ = ch;
    if (needRebuild) {
        rebuildStretcher();
    }

    // RubberBand timeRatio = outputDuration / inputDuration = 1.0 / tempoRatio
    stretcher_->setTimeRatio(1.0 / tempo);
    stretcher_->setPitchScale(std::pow(2.0, pitchSt / 12.0));
}

void TimePitch64::reset() {
    if (stretcher_) {
        stretcher_->reset();
    }
}

size_t TimePitch64::process(const double* in, size_t inFrames, std::vector<double>& out) {
    if (!active_ || !stretcher_ || !in || inFrames == 0) return 0;

    for (uint32_t c = 0; c < channels_; ++c) {
        inPlanar_[c].resize(inFrames);
        for (size_t i = 0; i < inFrames; ++i) {
            inPlanar_[c][i] = static_cast<float>(in[i * channels_ + c]);
        }
        inPtrs_[c] = inPlanar_[c].data();
    }

    stretcher_->process(inPtrs_.data(), inFrames, false);

    size_t totalOut = 0;
    int avail = stretcher_->available();
    while (avail > 0) {
        const size_t chunk = static_cast<size_t>(avail);
        for (uint32_t c = 0; c < channels_; ++c) {
            outPlanar_[c].resize(chunk);
            outPtrs_[c] = outPlanar_[c].data();
        }
        const size_t got = stretcher_->retrieve(outPtrs_.data(), chunk);
        if (got == 0) break;

        const size_t base = out.size();
        out.resize(base + got * channels_);
        for (size_t i = 0; i < got; ++i) {
            for (uint32_t c = 0; c < channels_; ++c) {
                out[base + i * channels_ + c] = static_cast<double>(outPlanar_[c][i]);
            }
        }
        totalOut += got;
        avail = stretcher_->available();
    }
    return totalOut;
}

size_t TimePitch64::flush(std::vector<double>& out) {
    if (!active_ || !stretcher_) return 0;

    for (uint32_t c = 0; c < channels_; ++c) {
        inPlanar_[c].clear();
        inPtrs_[c] = nullptr;
    }
    stretcher_->process(inPtrs_.data(), 0, true);

    size_t totalOut = 0;
    int avail = stretcher_->available();
    while (avail > 0) {
        const size_t chunk = static_cast<size_t>(avail);
        for (uint32_t c = 0; c < channels_; ++c) {
            outPlanar_[c].resize(chunk);
            outPtrs_[c] = outPlanar_[c].data();
        }
        const size_t got = stretcher_->retrieve(outPtrs_.data(), chunk);
        if (got == 0) break;

        const size_t base = out.size();
        out.resize(base + got * channels_);
        for (size_t i = 0; i < got; ++i) {
            for (uint32_t c = 0; c < channels_; ++c) {
                out[base + i * channels_ + c] = static_cast<double>(outPlanar_[c][i]);
            }
        }
        totalOut += got;
        avail = stretcher_->available();
    }
    return totalOut;
}

} // namespace harmonious
