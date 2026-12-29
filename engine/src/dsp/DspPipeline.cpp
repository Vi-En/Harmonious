#include "harmonious/dsp/DspPipeline.h"
#include "harmonious/core/SamplePacking.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace harmonious {

namespace {
inline double dbToLinear(double db) {
    return std::pow(10.0, db / 20.0);
}
inline float linearToDbF(double lin) {
    return static_cast<float>(20.0 * std::log10(std::max(lin, 1e-6)));
}

bool isLossyCodec(const std::string& codecName) {
    static constexpr const char* kLossy[] = {
        "mp3", "mp2", "mp1", "aac", "vorbis", "opus",
        "wmav1", "wmav2", "wmapro", "wmalossless",
        "ac3", "eac3", "dts", "dca", "amr_nb", "amr_wb",
        "speex", "gsm", "musepack", "mpc7", "mpc8", "atrac3"
    };
    for (const char* name : kLossy) {
        if (codecName == name) return true;
    }
    return false;
}

void adaptChannels(const double* src, size_t frames, uint32_t inCh,
                   double* dst, uint32_t outCh) {
    if (inCh == outCh) {
        std::copy(src, src + frames * inCh, dst);
        return;
    }
    if (inCh == 1 && outCh == 2) {
        for (size_t i = 0; i < frames; ++i) {
            const double s = src[i];
            dst[i * 2] = s;
            dst[i * 2 + 1] = s;
        }
        return;
    }
    if (inCh == 1 && outCh > 2) {
        for (size_t i = 0; i < frames; ++i) {
            const double s = src[i];
            double* o = dst + i * outCh;
            o[0] = s;
            o[1] = s;
            for (uint32_t c = 2; c < outCh; ++c) o[c] = 0.0;
        }
        return;
    }
    if (inCh >= 3 && outCh == 2) {
        // ITU-R BS.775-3 normalized surround downmix (LFE omitted to prevent headroom collapse).
        constexpr double kSq = 0.7071067811865475;
        if (inCh == 3) {
            constexpr double kNorm = 1.0 / (1.0 + kSq);
            for (size_t i = 0; i < frames; ++i) {
                const double* s = src + i * 3;
                dst[i * 2] = (s[0] + kSq * s[2]) * kNorm;
                dst[i * 2 + 1] = (s[1] + kSq * s[2]) * kNorm;
            }
        } else if (inCh == 4) {
            constexpr double kNorm = 1.0 / (1.0 + kSq);
            for (size_t i = 0; i < frames; ++i) {
                const double* s = src + i * 4;
                dst[i * 2] = (s[0] + kSq * s[2]) * kNorm;
                dst[i * 2 + 1] = (s[1] + kSq * s[3]) * kNorm;
            }
        } else if (inCh == 5 || inCh == 6) {
            // 5ch: FL FR FC SL SR | 6ch: FL FR FC LFE SL SR
            const size_t slIdx = (inCh == 5) ? 3 : 4;
            const size_t srIdx = (inCh == 5) ? 4 : 5;
            constexpr double kNorm = 1.0 / (1.0 + kSq + kSq);
            for (size_t i = 0; i < frames; ++i) {
                const double* s = src + i * inCh;
                dst[i * 2] = (s[0] + kSq * s[2] + kSq * s[slIdx]) * kNorm;
                dst[i * 2 + 1] = (s[1] + kSq * s[2] + kSq * s[srIdx]) * kNorm;
            }
        } else if (inCh >= 8) {
            // 7.1: FL FR FC LFE BL BR SL SR
            constexpr double kNorm = 1.0 / (1.0 + 3.0 * kSq);
            for (size_t i = 0; i < frames; ++i) {
                const double* s = src + i * inCh;
                dst[i * 2] = (s[0] + kSq * s[2] + kSq * s[4] + kSq * s[6]) * kNorm;
                dst[i * 2 + 1] = (s[1] + kSq * s[2] + kSq * s[5] + kSq * s[7]) * kNorm;
            }
        } else {
            // 7ch fallback (FL FR FC LFE BC SL SR)
            constexpr double kNorm = 1.0 / (1.0 + 2.5 * kSq);
            for (size_t i = 0; i < frames; ++i) {
                const double* s = src + i * inCh;
                dst[i * 2] = (s[0] + kSq * s[2] + 0.5 * kSq * s[4] + kSq * s[5]) * kNorm;
                dst[i * 2 + 1] = (s[1] + kSq * s[2] + 0.5 * kSq * s[4] + kSq * s[6]) * kNorm;
            }
        }
        return;
    }
    const uint32_t copyCh = std::min(inCh, outCh);
    for (size_t i = 0; i < frames; ++i) {
        const double* s = src + i * inCh;
        double* o = dst + i * outCh;
        for (uint32_t c = 0; c < copyCh; ++c) o[c] = s[c];
        for (uint32_t c = copyCh; c < outCh; ++c) o[c] = 0.0;
    }
}
} // namespace

DspPipeline::DspPipeline() = default;

void DspPipeline::configure(const DspConfig& config,
                            const StreamFormat& sourceFormat,
                            const StreamFormat& outputFormat,
                            const TrackReplayGainInfo& rgInfo,
                            bool hardwareVolumeActive,
                            bool isPipeWire) {
    config_ = config;
    sourceFormat_ = sourceFormat;
    outputFormat_ = outputFormat;
    rgInfo_ = rgInfo;
    hardwareVolumeActive_ = hardwareVolumeActive;
    isPipeWire_ = isPipeWire;

    const uint32_t inRate = sourceFormat.sampleRate > 0 ? sourceFormat.sampleRate : 48000;
    const uint32_t outRate = outputFormat.sampleRate > 0 ? outputFormat.sampleRate : inRate;
    const uint32_t inCh = sourceFormat.channels > 0 ? sourceFormat.channels : 2;
    const uint32_t channels = outputFormat.channels > 0 ? outputFormat.channels : inCh;

    const bool lossy = isLossyCodec(sourceFormat.codecName);
    const uint32_t outEffBits = outputFormat.effectiveBits();
    const uint32_t srcBits = sourceFormat.bitsPerSample > 0
        ? sourceFormat.bitsPerSample
        : sampleFormatBitDepth(sourceFormat.sampleFormat);
    const bool bitDepthPreserved =
        (sourceFormat.isDsd && (outputFormat.sampleFormat == SampleFormat::DsdU32BE
                                || outputFormat.sampleFormat == SampleFormat::DsdU32LE))
        || (outEffBits == 0 || srcBits == 0 || outEffBits >= srcBits);

    bitPerfectActive_ = config.bitPerfectMode
        && !isPipeWire
        && !lossy
        && (inRate == outRate)
        && (inCh == channels)
        && bitDepthPreserved;

    // ReplayGain calculation
    effectiveRgDb_ = 0.0;
    if (!bitPerfectActive_ && !config.bitPerfectMode && config.replayGain.mode != ReplayGainMode::Off) {
        double gainDb = config.replayGain.preampWithoutRgDb;
        double peak = 1.0;
        bool hasRg = false;
        if (config.replayGain.mode == ReplayGainMode::Album && rgInfo.hasAlbumGain) {
            gainDb = rgInfo.albumGainDb + config.replayGain.preampWithRgDb;
            peak = rgInfo.albumPeak > 0.0 ? rgInfo.albumPeak : 1.0;
            hasRg = true;
        } else if (rgInfo.hasTrackGain) {
            gainDb = rgInfo.trackGainDb + config.replayGain.preampWithRgDb;
            peak = rgInfo.trackPeak > 0.0 ? rgInfo.trackPeak : 1.0;
            hasRg = true;
        }
        if (hasRg && config.replayGain.preventClipping) {
            const double maxGainDb = -20.0 * std::log10(std::max(peak, 1e-6));
            if (gainDb > maxGainDb) gainDb = maxGainDb;
        }
        effectiveRgDb_ = gainDb;
    }

    targetPreampLinear_ = config.bitPerfectMode
        ? 1.0
        : dbToLinear(std::clamp(config.preampDb + effectiveRgDb_, -36.0, 24.0));
    const double bal = std::clamp(config.balance, -1.0, 1.0);
    constexpr double kHalfPi = 1.5707963267948966;
    targetGainL_ = (bal > 0.0 ? std::cos(bal * kHalfPi) : 1.0) * (config.invertPhaseL ? -1.0 : 1.0);
    targetGainR_ = (bal < 0.0 ? std::cos(-bal * kHalfPi) : 1.0) * (config.invertPhaseR ? -1.0 : 1.0);
    // Double-attenuation guard: when ALSA hardware DAC mixer handles volume, keep 64-bit DSP at unity (0 dB).
    targetVolumeLinear_ = (hardwareVolumeActive || config.bitPerfectMode)
        ? 1.0
        : ((config.mute || config.volumeDb <= -60.0)
            ? 0.0
            : dbToLinear(std::clamp(config.volumeDb, -60.0, 0.0)));
    volumeSmoothCoeff_ = std::exp(-1.0 / (0.005 * static_cast<double>(outRate))); // ~5 ms smooth ramp

    // Subsonic / Ultrasonic 4th-order Butterworth filters
    subsonic1_.setChannels(channels);
    subsonic2_.setChannels(channels);
    if (config.filters.subsonicEnabled) {
        Biquad64::makeButterworth4th(true, config.filters.subsonicHz, static_cast<double>(inRate),
                                     subsonic1_, subsonic2_);
    } else {
        subsonic1_.setIdentity();
        subsonic2_.setIdentity();
    }

    ultrasonic1_.setChannels(channels);
    ultrasonic2_.setChannels(channels);
    if (config.filters.ultrasonicEnabled && config.filters.ultrasonicHz < inRate * 0.48) {
        Biquad64::makeButterworth4th(false, config.filters.ultrasonicHz, static_cast<double>(inRate),
                                     ultrasonic1_, ultrasonic2_);
    } else {
        ultrasonic1_.setIdentity();
        ultrasonic2_.setIdentity();
    }

    // 60-band Parametric EQ
    eq_.configure(config.eq, inRate, channels);

    // 64-bit Partitioned FIR Convolver
    if (!bitPerfectActive_) {
        convolver_.configure(config.convolver, inRate);
    }

    // Ambiophonics R.A.C.E.
    ambiophonics_.configure(config.ambiophonics, inRate);

    // Bauer Crossfeed
    crossfeed_.configure(config.crossfeed, inRate);

    // Channel Time Delay (L / R ms)
    channelDelay_.configure(config.channelDelay, inRate);

    // Adaptive Loudness (ISO 226 volume-linked contour)
    adaptiveLoudness_.configure(config.adaptiveLoudness, config.volumeDb, inRate, channels);

    // Automatic Gain Control (AGC)
    agc_.configure(config.agc, inRate);

    // RubberBand Pitch & Tempo
    if (!bitPerfectActive_) {
        timePitch_.configure(config.timePitch, inRate, channels);
    }

    // DSD Sigma-Delta Modulator (strict output format compatibility guard prevents raw DSD leaking into PCM!)
    bool dsdCompat = false;
    if (!bitPerfectActive_ && config.dsdOutput.mode != DsdOutputMode::Off) {
        if (DsdModulator64::isNativeMode(config.dsdOutput.mode)) {
            dsdCompat = (outputFormat.sampleFormat == SampleFormat::DsdU32BE
                         || outputFormat.sampleFormat == SampleFormat::DsdU32LE);
        } else {
            dsdCompat = ((outputFormat.sampleFormat == SampleFormat::S32LE
                          || outputFormat.sampleFormat == SampleFormat::S24_3LE)
                         && outputFormat.sampleRate >= 176400);
        }
    }
    if (dsdCompat) {
        resampler_.destroy();
        dsdMod_.configure(config.dsdOutput, inRate, channels, outputFormat.sampleFormat);
    } else {
        config_.dsdOutput.mode = DsdOutputMode::Off;
        DsdOutputConfig off{};
        dsdMod_.configure(off, inRate, channels, outputFormat.sampleFormat);
        // Resampler (libsoxr 64-bit)
        if (!bitPerfectActive_ && inRate != outRate) {
            resampler_.configure(inRate, outRate, channels, config.resampler);
        } else {
            resampler_.destroy();
        }
    }

    // Dynamics (Compressor + Lookahead Limiter)
    dynamics_.configure(config.dynamics, outRate, channels);

    // Dither & Noise Shaping (always honor hardware significantBits / msbits!)
    dither_.configure(config.dither, outputFormat.sampleFormat, outRate, channels, outputFormat.significantBits);
    meterSampleRate_.store(outRate, std::memory_order_relaxed);
}

void DspPipeline::resetState() {
    subsonic1_.reset();
    subsonic2_.reset();
    ultrasonic1_.reset();
    ultrasonic2_.reset();
    eq_.reset();
    convolver_.reset();
    ambiophonics_.reset();
    crossfeed_.reset();
    channelDelay_.reset();
    adaptiveLoudness_.reset();
    agc_.reset();
    dynamics_.reset();
    timePitch_.reset();
    resampler_.reset();
    dsdMod_.reset();
    dither_.reset();
    spectrum_.reset();
    currentPreampLinear_ = targetPreampLinear_;
    currentGainL_ = targetGainL_;
    currentGainR_ = targetGainR_;
    currentVolumeLinear_ = targetVolumeLinear_;
}

void DspPipeline::resetClipIndicators() {
    for (int ch = 0; ch < 2; ++ch) {
        clipped_[ch].store(false, std::memory_order_relaxed);
        clipCount_[ch].store(0, std::memory_order_relaxed);
        peakHoldDb_[ch].store(-120.0f, std::memory_order_relaxed);
        holdDecay_[ch] = -120.0;
    }
}

void DspPipeline::applyPreStages(double* data, size_t frames) {
    const uint32_t channels = outputFormat_.channels > 0 ? outputFormat_.channels : 2;

    // 1. Click-free smoothed Preamp + ReplayGain
    const double coeff = volumeSmoothCoeff_;
    const double pTarget = targetPreampLinear_;
    if (std::abs(currentPreampLinear_ - pTarget) > 1e-7 || std::abs(pTarget - 1.0) > 1e-7) {
        double p = currentPreampLinear_;
        for (size_t i = 0; i < frames; ++i) {
            p = coeff * p + (1.0 - coeff) * pTarget;
            if (std::abs(p - pTarget) < 1e-6) p = pTarget;
            double* f = data + i * channels;
            for (uint32_t c = 0; c < channels; ++c) f[c] *= p;
        }
        currentPreampLinear_ = p;
    }

    // 2. Click-free Channel utilities (Mono / Swap / Phase Invert / Constant-Power Balance)
    const bool needChannelOps = config_.monoMix || config_.swapChannels
        || config_.invertPhaseL || config_.invertPhaseR
        || std::abs(config_.balance) > 1e-4
        || std::abs(currentGainL_ - targetGainL_) > 1e-6
        || std::abs(currentGainR_ - targetGainR_) > 1e-6;
    if (needChannelOps && channels >= 2) {
        double gL = currentGainL_;
        double gR = currentGainR_;
        const double tL = targetGainL_;
        const double tR = targetGainR_;
        for (size_t i = 0; i < frames; ++i) {
            gL = coeff * gL + (1.0 - coeff) * tL;
            gR = coeff * gR + (1.0 - coeff) * tR;
            double& L = data[i * channels];
            double& R = data[i * channels + 1];
            double l = L, r = R;
            if (config_.monoMix) {
                const double m = 0.5 * (l + r);
                l = m;
                r = m;
            }
            if (config_.swapChannels) {
                std::swap(l, r);
            }
            L = l * gL;
            R = r * gR;
        }
        currentGainL_ = (std::abs(gL - tL) < 1e-6) ? tL : gL;
        currentGainR_ = (std::abs(gR - tR) < 1e-6) ? tR : gR;
    }

    // 3. Subsonic / Ultrasonic Butterworth filters
    if (config_.filters.subsonicEnabled) {
        subsonic1_.process(data, frames, channels);
        subsonic2_.process(data, frames, channels);
    }
    if (config_.filters.ultrasonicEnabled) {
        ultrasonic1_.process(data, frames, channels);
        ultrasonic2_.process(data, frames, channels);
    }

    // 4. 60-band Parametric EQ
    eq_.process(data, frames);

    // 4b. 64-bit Partitioned FIR Convolution
    convolver_.process(data, frames, channels);

    // 4c. Ambiophonics R.A.C.E.
    ambiophonics_.process(data, frames, channels);

    // 5. Bauer Crossfeed
    crossfeed_.process(data, frames, channels);

    // 5b. Channel Time Delay (L/R ms)
    channelDelay_.process(data, frames, channels);

    // 5c. Adaptive Loudness (ISO 226)
    adaptiveLoudness_.process(data, frames, channels);

    // 5d. Automatic Gain Control (AGC)
    agc_.process(data, frames, channels);

    // 6. Compressor
    dynamics_.processCompressor(data, frames);
}

void DspPipeline::updateMeters(const double* data, size_t frames, uint32_t channels, uint32_t sampleRate) {
    if (frames == 0 || channels == 0) return;

    double peak[2] = {0.0, 0.0};
    double sumSq[2] = {0.0, 0.0};
    uint64_t clips[2] = {0, 0};

    double dotLR = 0.0, sqL = 0.0, sqR = 0.0;
    const uint32_t chCount = std::min<uint32_t>(channels, 2);
    for (size_t i = 0; i < frames; ++i) {
        const double sL = data[i * channels];
        const double sR = (chCount >= 2) ? data[i * channels + 1] : sL;
        dotLR += sL * sR;
        sqL += sL * sL;
        sqR += sR * sR;
        for (uint32_t ch = 0; ch < chCount; ++ch) {
            const double s = data[i * channels + ch];
            const double a = std::abs(s);
            if (a > peak[ch]) peak[ch] = a;
            sumSq[ch] += s * s;
            if (a >= 0.9999) ++clips[ch];
        }
    }
    const double denom = std::sqrt(sqL * sqR);
    const float corr = (denom > 1e-12) ? static_cast<float>(std::clamp(dotLR / denom, -1.0, 1.0)) : 0.0f;
    stereoCorr_.store(corr, std::memory_order_relaxed);
    compGrDb_.store(static_cast<float>(dynamics_.currentCompGainReductionDb()), std::memory_order_relaxed);
    limiterGrDb_.store(static_cast<float>(dynamics_.currentLimiterGainReductionDb()), std::memory_order_relaxed);
    agcGainDb_.store(static_cast<float>(agc_.currentGainDb()), std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> lock(scopeMutex_);
        const size_t copyN = std::min(frames, kScopeSamples);
        const size_t step = frames / std::max<size_t>(1, copyN);
        for (size_t i = 0; i < copyN; ++i) {
            const size_t srcIdx = std::min(frames - 1, i * std::max<size_t>(1, step));
            scopeL_[i] = static_cast<float>(data[srcIdx * channels]);
            scopeR_[i] = static_cast<float>((chCount >= 2) ? data[srcIdx * channels + 1] : scopeL_[i]);
        }
        for (size_t i = copyN; i < kScopeSamples; ++i) {
            scopeL_[i] = 0.0f;
            scopeR_[i] = 0.0f;
        }
    }
    if (chCount == 1) {
        peak[1] = peak[0];
        sumSq[1] = sumSq[0];
        clips[1] = clips[0];
    }

    for (int ch = 0; ch < 2; ++ch) {
        const float pDb = linearToDbF(peak[ch]);
        const float rDb = linearToDbF(std::sqrt(sumSq[ch] / static_cast<double>(frames)));
        peakDb_[ch].store(pDb, std::memory_order_relaxed);
        rmsDb_[ch].store(rDb, std::memory_order_relaxed);
        if (static_cast<double>(pDb) > holdDecay_[ch]) {
            holdDecay_[ch] = static_cast<double>(pDb);
        } else {
            holdDecay_[ch] = std::max(-120.0, holdDecay_[ch] - 0.35);
        }
        peakHoldDb_[ch].store(static_cast<float>(holdDecay_[ch]), std::memory_order_relaxed);
        if (clips[ch] > 0) {
            clipped_[ch].store(true, std::memory_order_relaxed);
            clipCount_[ch].fetch_add(clips[ch], std::memory_order_relaxed);
        }
    }

    meterSampleRate_.store(sampleRate, std::memory_order_relaxed);
    spectrum_.pushInterleaved(data, frames, channels, sampleRate);
}

void DspPipeline::applyPostStagesAndPack(double* data, size_t frames, std::vector<uint8_t>& outBytes) {
    const uint32_t outCh = outputFormat_.channels > 0 ? outputFormat_.channels : 2;
    const uint32_t outRate = outputFormat_.sampleRate > 0 ? outputFormat_.sampleRate : 48000;

    // 8. Click-free exponential 64-bit digital volume ramp
    const double target = targetVolumeLinear_;
    const double coeff = volumeSmoothCoeff_;
    if (std::abs(currentVolumeLinear_ - target) > 1e-7 || std::abs(target - 1.0) > 1e-7) {
        double v = currentVolumeLinear_;
        for (size_t i = 0; i < frames; ++i) {
            v = coeff * v + (1.0 - coeff) * target;
            if (std::abs(v - target) < 1e-6) v = target;
            for (uint32_t ch = 0; ch < outCh; ++ch) {
                data[i * outCh + ch] *= v;
            }
        }
        currentVolumeLinear_ = v;
    }

    // 9. Lookahead true-peak brickwall limiter / soft-clipper
    dynamics_.processLimiter(data, frames);

    // 10. Telemetry tap
    updateMeters(data, frames, outCh, outRate);

    // 11. Either real-time DSD Sigma-Delta Modulation (DoP / Native) OR Dither + PCM Pack
    if (dsdMod_.isActive()) {
        dsdMod_.processAndPack(data, frames, outBytes);
        return;
    }

    const size_t bps = bytesPerSample(outputFormat_.sampleFormat);
    outBytes.resize(frames * outCh * bps);
    dither_.processAndPack(data, outBytes.data(), frames, false);
}

size_t DspPipeline::process(const double* input, size_t inFrames, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    if (!input || inFrames == 0 || !outputFormat_.isValid()) return 0;

    const uint32_t inCh = sourceFormat_.channels > 0 ? sourceFormat_.channels : 2;
    const uint32_t outCh = outputFormat_.channels;
    const size_t bps = bytesPerSample(outputFormat_.sampleFormat);
    if (bps == 0) return 0;

    if (bitPerfectActive_ || (config_.bitPerfectMode && sourceFormat_.sampleRate == outputFormat_.sampleRate
                              && inCh == outCh && !dsdMod_.isActive())) {
        // Bypass all DSP stages when Bit-Perfect is enabled (honest bitPerfectActive_ badge tracks hardware exclusivity).
        updateMeters(input, inFrames, outCh, sourceFormat_.sampleRate);
        outBytes.resize(inFrames * outCh * bps);
        packing::packDoubleToBuffer(input, outBytes.data(), inFrames * outCh, outputFormat_.sampleFormat);
        return inFrames;
    }

    workBuf_.resize(inFrames * std::max(inCh, outCh));
    adaptChannels(input, inFrames, inCh, workBuf_.data(), outCh);

    applyPreStages(workBuf_.data(), inFrames);

    // 6b. Pitch & Tempo (Rubber Band R3/R2)
    double* stagePtr = workBuf_.data();
    size_t stageFrames = inFrames;
    if (timePitch_.isActive()) {
        pitchOut_.clear();
        stageFrames = timePitch_.process(stagePtr, stageFrames, pitchOut_);
        if (stageFrames == 0) return 0;
        stagePtr = pitchOut_.data();
    }

    // 6c. DSD Sigma-Delta Modulation path (bypasses separate PCM resampler)
    if (dsdMod_.isActive()) {
        // Apply digital volume smoothly before SDM
        const double target = targetVolumeLinear_;
        const double coeff = volumeSmoothCoeff_;
        if (std::abs(currentVolumeLinear_ - target) > 1e-7 || std::abs(target - 1.0) > 1e-7) {
            double v = currentVolumeLinear_;
            for (size_t i = 0; i < stageFrames; ++i) {
                v = coeff * v + (1.0 - coeff) * target;
                for (uint32_t c = 0; c < outCh; ++c) stagePtr[i * outCh + c] *= v;
            }
            currentVolumeLinear_ = v;
        }
        updateMeters(stagePtr, stageFrames, outCh, sourceFormat_.sampleRate);
        return dsdMod_.processAndPack(stagePtr, stageFrames, outBytes);
    }

    // 7. libsoxr 64-bit resampling (only active when outputRate != sourceRate)
    if (resampler_.isActive()) {
        resampleOut_.clear();
        const size_t outFrames = resampler_.process(stagePtr, stageFrames, resampleOut_);
        if (outFrames == 0) return 0;
        applyPostStagesAndPack(resampleOut_.data(), outFrames, outBytes);
        return outFrames;
    }

    applyPostStagesAndPack(stagePtr, stageFrames, outBytes);
    return stageFrames;
}

size_t DspPipeline::flush(std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    if (bitPerfectActive_) return 0;

    if (timePitch_.isActive()) {
        pitchOut_.clear();
        const size_t pf = timePitch_.flush(pitchOut_);
        if (pf > 0) {
            if (resampler_.isActive()) {
                resampleOut_.clear();
                resampler_.process(pitchOut_.data(), pf, resampleOut_);
                resampler_.flush(resampleOut_);
                const size_t outFrames = resampleOut_.size() / outputFormat_.channels;
                if (outFrames > 0) {
                    applyPostStagesAndPack(resampleOut_.data(), outFrames, outBytes);
                    return outFrames;
                }
            } else {
                applyPostStagesAndPack(pitchOut_.data(), pf, outBytes);
                return pf;
            }
        }
    }

    if (!resampler_.isActive()) return 0;

    resampleOut_.clear();
    const size_t outFrames = resampler_.flush(resampleOut_);
    if (outFrames == 0) return 0;
    applyPostStagesAndPack(resampleOut_.data(), outFrames, outBytes);
    return outFrames;
}

MeterSnapshot DspPipeline::meterSnapshot() {
    MeterSnapshot snap;
    for (int ch = 0; ch < 2; ++ch) {
        snap.peakDb[ch] = peakDb_[ch].load(std::memory_order_relaxed);
        snap.peakHoldDb[ch] = peakHoldDb_[ch].load(std::memory_order_relaxed);
        snap.rmsDb[ch] = rmsDb_[ch].load(std::memory_order_relaxed);
        snap.clipped[ch] = clipped_[ch].load(std::memory_order_relaxed);
        snap.clipCount[ch] = clipCount_[ch].load(std::memory_order_relaxed);
    }
    snap.stereoCorrelation = stereoCorr_.load(std::memory_order_relaxed);
    snap.compGrDb = compGrDb_.load(std::memory_order_relaxed);
    snap.limiterGrDb = limiterGrDb_.load(std::memory_order_relaxed);
    snap.agcGainDb = agcGainDb_.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(scopeMutex_);
        snap.scopeL = scopeL_;
        snap.scopeR = scopeR_;
    }
    uint32_t sr = meterSampleRate_.load(std::memory_order_relaxed);
    spectrum_.computeSpectrum(snap.spectrumDb, sr);
    spectrum_.fillLoudness(snap);
    snap.sampleRate = sr;
    return snap;
}

SignalPathSnapshot DspPipeline::buildSignalPath(const std::string& backendName,
                                                const std::string& deviceName) const {
    SignalPathSnapshot snap;
    snap.source = sourceFormat_;
    snap.output = outputFormat_;
    snap.bitPerfectActive = bitPerfectActive_;
    snap.outputBackend = backendName;
    snap.outputDevice = deviceName;

    const bool lossy = isLossyCodec(sourceFormat_.codecName);
    std::string srcDetail = sourceFormat_.isValid() ? sourceFormat_.summary() : "No file loaded";
    if (lossy && sourceFormat_.bitrate > 0) {
        char brBuf[48];
        std::snprintf(brBuf, sizeof(brBuf), " · %lld kbps",
                      static_cast<long long>(sourceFormat_.bitrate / 1000));
        srcDetail += brBuf;
    }
    snap.stages.push_back({
        "Source File",
        srcDetail,
        lossy ? SignalQuality::Lossy : SignalQuality::BitPerfect
    });

    snap.stages.push_back({
        "Decoder (FFmpeg)",
        sourceFormat_.isDsd ? "DSD -> 64-bit Float PCM"
            : lossy ? "Lossy Decode -> 64-bit Float" : "Lossless/PCM -> 64-bit Float",
        sourceFormat_.isDsd ? SignalQuality::Enhanced64
            : lossy ? SignalQuality::Lossy : SignalQuality::BitPerfect
    });

    if (sourceFormat_.channels > 0 && outputFormat_.channels > 0
        && sourceFormat_.channels != outputFormat_.channels) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%uch -> %uch (%s)",
                      sourceFormat_.channels, outputFormat_.channels,
                      sourceFormat_.channels == 1 ? "Dual-Mono Upmix" : "ITU-R BS.775-3 Downmix");
        snap.stages.push_back({"Channel Matrix", buf, SignalQuality::Enhanced64});
    }

    if (bitPerfectActive_) {
        snap.stages.push_back({
            "Bit-Perfect Bypass",
            "All DSP, volume scaling, resampling & dithering bypassed",
            SignalQuality::BitPerfect
        });
    } else if (config_.bitPerfectMode) {
        std::string reason = isPipeWire_ ? "Shared PipeWire graph (software mixed)"
            : lossy ? "Lossy source codec"
            : (outputFormat_.effectiveBits() < sourceFormat_.bitsPerSample)
                ? "Output bit depth lower than source"
            : (sourceFormat_.sampleRate != outputFormat_.sampleRate)
                ? "Output sample rate differs from source"
            : "Channel count differs from source";
        snap.stages.push_back({
            "DSP Bypassed (Not Bit-Perfect)",
            reason,
            SignalQuality::Enhanced64
        });
    } else {
        if (config_.replayGain.mode != ReplayGainMode::Off && std::abs(effectiveRgDb_) > 1e-3) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%s Mode (%+.2f dB)",
                          config_.replayGain.mode == ReplayGainMode::Album ? "Album" : "Track",
                          effectiveRgDb_);
            snap.stages.push_back({"ReplayGain (EBU R128)", buf, SignalQuality::Enhanced64});
        }
        if (std::abs(config_.preampDb) > 1e-3) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%+.1f dB (64-bit Float)", config_.preampDb);
            snap.stages.push_back({"Master Preamp", buf, SignalQuality::Enhanced64});
        }
        if (config_.monoMix || config_.swapChannels || config_.invertPhaseL
            || config_.invertPhaseR || std::abs(config_.balance) > 1e-4) {
            std::string ops;
            if (config_.monoMix) ops += "Mono ";
            if (config_.swapChannels) ops += "Swap ";
            if (config_.invertPhaseL) ops += "InvL ";
            if (config_.invertPhaseR) ops += "InvR ";
            if (std::abs(config_.balance) > 1e-4) {
                char bBuf[32];
                std::snprintf(bBuf, sizeof(bBuf), "Bal %+.0f%%", config_.balance * 100.0);
                ops += bBuf;
            }
            snap.stages.push_back({"Channel Ops", ops, SignalQuality::Enhanced64});
        }
        if (config_.filters.subsonicEnabled || config_.filters.ultrasonicEnabled) {
            snap.stages.push_back({"Subsonic / Ultrasonic", "4th-order Butterworth (64-bit)", SignalQuality::Enhanced64});
        }
        if (eq_.isEnabled() && eq_.activeBandCount() > 0) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%zu active band(s) (%s 64-bit)",
                          eq_.activeBandCount(), eq_.isGraphicMode() ? "GEQ 10-band" : "PEQ");
            snap.stages.push_back({"Equalizer", buf, SignalQuality::Enhanced64});
        }
        if (convolver_.isActive()) {
            const auto& ci = convolver_.info();
            const auto slash = ci.path.find_last_of("/\\");
            const std::string fname = (slash == std::string::npos) ? ci.path : ci.path.substr(slash + 1);
            char buf[160];
            std::snprintf(buf, sizeof(buf), "%s · %zu taps (%uch) · %.0f%% wet",
                          fname.c_str(), ci.taps, ci.channels, config_.convolver.wetPercent);
            snap.stages.push_back({"FIR Convolution (64-bit)", buf, SignalQuality::Enhanced64});
        }
        if (config_.ambiophonics.enabled) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "R.A.C.E. (%.1f dB · %.0f µs)",
                          config_.ambiophonics.attenuationDb, config_.ambiophonics.delayUs);
            snap.stages.push_back({"Ambiophonics", buf, SignalQuality::Enhanced64});
        }
        if (config_.crossfeed.enabled) {
            snap.stages.push_back({"Bauer Crossfeed", "64-bit stereo-to-binaural filter", SignalQuality::Enhanced64});
        }
        if (channelDelay_.isActive()) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "L %.2f ms / R %.2f ms",
                          config_.channelDelay.leftMs, config_.channelDelay.rightMs);
            snap.stages.push_back({"Time Delay Alignment", buf, SignalQuality::Enhanced64});
        }
        if (adaptiveLoudness_.isActive()) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "ISO 226 (+%.1f dB bass / +%.1f dB treble)",
                          adaptiveLoudness_.bassBoostDb(), adaptiveLoudness_.trebleBoostDb());
            snap.stages.push_back({"Adaptive Loudness", buf, SignalQuality::Enhanced64});
        }
        if (config_.agc.enabled) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "Target %.1f dBFS (current %+.1f dB)",
                          config_.agc.targetDb, agc_.currentGainDb());
            snap.stages.push_back({"Auto Gain Control (AGC)", buf, SignalQuality::Enhanced64});
        }
        if (config_.dynamics.compEnabled) {
            snap.stages.push_back({"Compressor", "64-bit soft-knee dynamics", SignalQuality::Enhanced64});
        }
        if (dsdMod_.isActive()) {
            const char* m = (config_.dsdOutput.mode == DsdOutputMode::DoP64) ? "DoP DSD64 (2.8 MHz)"
                          : (config_.dsdOutput.mode == DsdOutputMode::DoP128) ? "DoP DSD128 (5.6 MHz)"
                          : (config_.dsdOutput.mode == DsdOutputMode::NativeDsd64) ? "Native DSD64 (2.8 MHz)"
                          : "Native DSD128 (5.6 MHz)";
            snap.stages.push_back({"PCM -> DSD SDM", m, SignalQuality::Enhanced64});
        }
        if (timePitch_.isActive()) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "Tempo %.2fx · Pitch %+.1f st (RubberBand %s)",
                          config_.timePitch.tempoRatio, config_.timePitch.pitchSemitones,
                          config_.timePitch.highQualityR3 ? "R3" : "R2");
            snap.stages.push_back({"Pitch & Tempo", buf, SignalQuality::Enhanced64});
        }
        if (resampler_.isActive()) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%s -> %s (libsoxr 64-bit)",
                          formatRateKhz(sourceFormat_.sampleRate).c_str(),
                          formatRateKhz(outputFormat_.sampleRate).c_str());
            snap.stages.push_back({"Resampler", buf, SignalQuality::Enhanced64});
        }
        if (hardwareVolumeActive_) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), config_.mute ? "Muted (Hardware DAC Mixer)" : "%.1f dB (Hardware DAC Mixer)", config_.volumeDb);
            snap.stages.push_back({"Hardware Volume", buf, SignalQuality::BitPerfect});
        } else if (config_.mute || config_.volumeDb < -0.05) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), config_.mute ? "Muted" : "%.1f dB (smoothed 64-bit)", config_.volumeDb);
            snap.stages.push_back({"Digital Volume", buf, SignalQuality::Enhanced64});
        }
        if (config_.dynamics.limiterEnabled) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "Lookahead Ceiling %.1f dBFS", config_.dynamics.ceilingDb);
            snap.stages.push_back({"Peak Limiter", buf, SignalQuality::Enhanced64});
        }
        if (dither_.effectiveMode() != DitherMode::Off) {
            const char* modeName = "TPDF";
            switch (dither_.effectiveMode()) {
            case DitherMode::RPDF: modeName = "RPDF"; break;
            case DitherMode::TPDF: modeName = "TPDF"; break;
            case DitherMode::HighPassTPDF: modeName = "High-Pass TPDF"; break;
            case DitherMode::NoiseShapedLipshitz: modeName = "Lipshitz Noise Shaping"; break;
            case DitherMode::NoiseShapedShibata: modeName = "Shibata Noise Shaping"; break;
            default: break;
            }
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%s (%u-bit)", modeName, dither_.effectiveBits());
            snap.stages.push_back({"Dither & Quantize", buf, SignalQuality::Enhanced64});
        }
    }

    char outBuf[192];
    std::snprintf(outBuf, sizeof(outBuf), "%s (%s) · %s / %s",
                  backendName.c_str(), deviceName.c_str(),
                  sampleFormatShortName(outputFormat_.sampleFormat),
                  formatRateKhz(outputFormat_.sampleRate).c_str());
    snap.stages.push_back({
        "Audio Output",
        outBuf,
        bitPerfectActive_ ? SignalQuality::BitPerfect : SignalQuality::Enhanced64
    });

    return snap;
}

} // namespace harmonious
