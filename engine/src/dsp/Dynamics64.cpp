#include "harmonious/dsp/Dynamics64.h"

#include <algorithm>
#include <cmath>

namespace harmonious {

namespace {
inline double dbToLinear(double db) {
    return std::pow(10.0, db / 20.0);
}
inline double linearToDb(double lin) {
    return 20.0 * std::log10(std::max(lin, 1e-12));
}
} // namespace

void Dynamics64::configure(const DynamicsConfig& config, uint32_t sampleRate, uint32_t channels) {
    sampleRate_ = sampleRate > 0 ? sampleRate : 48000;
    channels_ = channels > 0 ? channels : 2;

    // Compressor parameters
    compEnabled_ = config.compEnabled;
    compThresholdDb_ = std::clamp(config.thresholdDb, -60.0, 0.0);
    compRatio_ = std::clamp(config.ratio, 1.0, 20.0);
    compKneeDb_ = std::clamp(config.kneeDb, 0.0, 24.0);
    compMakeupLinear_ = dbToLinear(std::clamp(config.makeupDb, -12.0, 24.0));

    const double atkSec = std::max(0.0005, config.attackMs * 0.001);
    const double relSec = std::max(0.005, config.releaseMs * 0.001);
    compAttackCoeff_ = std::exp(-1.0 / (atkSec * static_cast<double>(sampleRate_)));
    compReleaseCoeff_ = std::exp(-1.0 / (relSec * static_cast<double>(sampleRate_)));

    // Lookahead limiter parameters
    limiterEnabled_ = config.limiterEnabled;
    softClip_ = config.softClip;
    ceilingLinear_ = dbToLinear(std::clamp(config.ceilingDb, -12.0, 0.0));
    const double limRelSec = std::max(0.005, config.limiterReleaseMs * 0.001);
    limReleaseCoeff_ = std::exp(-1.0 / (limRelSec * static_cast<double>(sampleRate_)));

    const size_t newLookahead = std::max<size_t>(
        1, static_cast<size_t>(std::round(std::clamp(config.lookaheadMs, 0.1, 20.0) * 0.001 * sampleRate_)));

    if (newLookahead != lookaheadFrames_ || delayBuf_.size() != newLookahead * channels_) {
        lookaheadFrames_ = newLookahead;
        delayBuf_.assign(lookaheadFrames_ * channels_, 0.0);
        peakRing_.assign(lookaheadFrames_, 0.0);
        delayWrite_ = 0;
        limGain_ = 1.0;
    }
}

void Dynamics64::reset() {
    compEnvDb_ = -120.0;
    lastCompGrDb_ = 0.0;
    std::fill(delayBuf_.begin(), delayBuf_.end(), 0.0);
    std::fill(peakRing_.begin(), peakRing_.end(), 0.0);
    delayWrite_ = 0;
    limGain_ = 1.0;
    lastLimGrDb_ = 0.0;
}

void Dynamics64::processCompressor(double* interleaved, size_t frames) {
    if (!compEnabled_ || frames == 0) {
        lastCompGrDb_ = 0.0;
        return;
    }

    const double halfKnee = compKneeDb_ * 0.5;
    const double slope = 1.0 - (1.0 / compRatio_);
    double maxGr = 0.0;

    for (size_t i = 0; i < frames; ++i) {
        double* frame = interleaved + i * channels_;
        double peak = 0.0;
        for (uint32_t ch = 0; ch < channels_; ++ch) {
            peak = std::max(peak, std::abs(frame[ch]));
        }
        const double inputDb = linearToDb(peak);
        if (inputDb > compEnvDb_) {
            compEnvDb_ = compAttackCoeff_ * compEnvDb_ + (1.0 - compAttackCoeff_) * inputDb;
        } else {
            compEnvDb_ = compReleaseCoeff_ * compEnvDb_ + (1.0 - compReleaseCoeff_) * inputDb;
        }

        double overDb = compEnvDb_ - compThresholdDb_;
        double grDb = 0.0;
        if (compKneeDb_ > 0.0 && overDb > -halfKnee && overDb < halfKnee) {
            const double x = overDb + halfKnee;
            grDb = -slope * (x * x) / (2.0 * compKneeDb_);
        } else if (overDb >= halfKnee) {
            grDb = -slope * overDb;
        }

        const double gain = dbToLinear(grDb) * compMakeupLinear_;
        for (uint32_t ch = 0; ch < channels_; ++ch) {
            frame[ch] *= gain;
        }
        if (grDb < maxGr) maxGr = grDb;
    }
    lastCompGrDb_ = maxGr;
}

void Dynamics64::processLimiter(double* interleaved, size_t frames) {
    if (!limiterEnabled_ || frames == 0 || lookaheadFrames_ == 0) {
        if (softClip_) {
            const double ceil = ceilingLinear_;
            for (size_t i = 0; i < frames * channels_; ++i) {
                interleaved[i] = ceil * std::tanh(interleaved[i] / ceil);
            }
        }
        lastLimGrDb_ = 0.0;
        return;
    }

    double minGain = 1.0;
    const double ceil = ceilingLinear_;
    const size_t N = lookaheadFrames_;

    for (size_t i = 0; i < frames; ++i) {
        double* frame = interleaved + i * channels_;

        // Measure current input frame peak
        double inPeak = 0.0;
        for (uint32_t ch = 0; ch < channels_; ++ch) {
            inPeak = std::max(inPeak, std::abs(frame[ch]));
        }

        // Read oldest delayed frame, store new frame
        double* slot = delayBuf_.data() + delayWrite_ * channels_;
        peakRing_[delayWrite_] = inPeak;

        // Compute required gain across the entire lookahead window
        double maxPeak = 0.0;
        for (size_t k = 0; k < N; ++k) {
            if (peakRing_[k] > maxPeak) maxPeak = peakRing_[k];
        }

        const double targetGain = (maxPeak > ceil) ? (ceil / maxPeak) : 1.0;
        if (targetGain < limGain_) {
            // Instant attack over lookahead ensures delayed peak never exceeds ceiling
            limGain_ = targetGain;
        } else {
            limGain_ = limReleaseCoeff_ * limGain_ + (1.0 - limReleaseCoeff_) * targetGain;
            if (limGain_ > targetGain) limGain_ = targetGain;
        }

        for (uint32_t ch = 0; ch < channels_; ++ch) {
            const double inSample = frame[ch];
            double outSample = slot[ch] * limGain_;
            slot[ch] = inSample;
            if (softClip_ && std::abs(outSample) > ceil * 0.95) {
                outSample = ceil * std::tanh(outSample / ceil);
            } else {
                outSample = std::clamp(outSample, -ceil, ceil);
            }
            frame[ch] = outSample;
        }

        if (limGain_ < minGain) minGain = limGain_;
        delayWrite_ = (delayWrite_ + 1) % N;
    }

    lastLimGrDb_ = linearToDb(minGain);
}

} // namespace harmonious
