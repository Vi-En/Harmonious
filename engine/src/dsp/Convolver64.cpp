#include "harmonious/dsp/Convolver64.h"
#include "harmonious/decode/AudioDecoder.h"
#include "harmonious/dsp/FftwMutex.h"
#include "harmonious/dsp/SoxrResampler64.h"

#include <fftw3.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace harmonious {

Convolver64::Convolver64()
    : inBufL_(kFftSize, 0.0),
      inBufR_(kFftSize, 0.0),
      accL_(kFreqBins),
      accR_(kFreqBins),
      wetOutL_(kBlockSize, 0.0),
      wetOutR_(kBlockSize, 0.0),
      dryDelayL_(kBlockSize, 0.0),
      dryDelayR_(kBlockSize, 0.0) {
    initPlans();
}

Convolver64::~Convolver64() {
    destroyPlans();
}

void Convolver64::initPlans() {
    std::lock_guard<std::mutex> lock(fftwPlanMutex());
    fftTime_ = fftw_alloc_real(kFftSize);
    auto* freq = fftw_alloc_complex(kFreqBins);
    fftFreq_ = freq;
    fwdPlan_ = fftw_plan_dft_r2c_1d(static_cast<int>(kFftSize), fftTime_, freq, FFTW_ESTIMATE);
    invPlan_ = fftw_plan_dft_c2r_1d(static_cast<int>(kFftSize), freq, fftTime_, FFTW_ESTIMATE);
}

void Convolver64::destroyPlans() {
    std::lock_guard<std::mutex> lock(fftwPlanMutex());
    if (fwdPlan_) { fftw_destroy_plan(static_cast<fftw_plan>(fwdPlan_)); fwdPlan_ = nullptr; }
    if (invPlan_) { fftw_destroy_plan(static_cast<fftw_plan>(invPlan_)); invPlan_ = nullptr; }
    if (fftTime_) { fftw_free(fftTime_); fftTime_ = nullptr; }
    if (fftFreq_) { fftw_free(static_cast<fftw_complex*>(fftFreq_)); fftFreq_ = nullptr; }
}

void Convolver64::clearIr() {
    irPart_.clear();
    fdlL_.clear();
    fdlR_.clear();
    numPartitions_ = 0;
    irChannels_ = 0;
    info_ = {};
    reset();
}

void Convolver64::reset() {
    std::fill(inBufL_.begin(), inBufL_.end(), 0.0);
    std::fill(inBufR_.begin(), inBufR_.end(), 0.0);
    std::fill(wetOutL_.begin(), wetOutL_.end(), 0.0);
    std::fill(wetOutR_.begin(), wetOutR_.end(), 0.0);
    std::fill(dryDelayL_.begin(), dryDelayL_.end(), 0.0);
    std::fill(dryDelayR_.begin(), dryDelayR_.end(), 0.0);
    for (auto& p : fdlL_) std::fill(p.begin(), p.end(), std::complex<double>{0.0, 0.0});
    for (auto& p : fdlR_) std::fill(p.begin(), p.end(), std::complex<double>{0.0, 0.0});
    fdlPos_ = 0;
    hopPos_ = 0;
}

bool Convolver64::buildPartitionsFromPlanar(const std::vector<std::vector<double>>& irCh,
                                            uint32_t irChannels,
                                            uint32_t targetSampleRate,
                                            bool normalize) {
    if (irCh.empty() || irCh[0].empty() || !fwdPlan_ || !fftTime_ || !fftFreq_) return false;

    const size_t taps = irCh[0].size();
    const size_t numFilters = (irChannels >= 4) ? 4 : (irChannels == 2 ? 2 : 1);
    const size_t parts = (taps + kBlockSize - 1) / kBlockSize;

    // Optional energy/peak normalization to keep IR output safe against clipping
    std::vector<std::vector<double>> work(numFilters);
    double maxEnergy = 0.0;
    for (size_t f = 0; f < numFilters; ++f) {
        work[f] = irCh[f];
        double e = 0.0;
        for (double s : work[f]) e += s * s;
        if (e > maxEnergy) maxEnergy = e;
    }

    if (normalize && maxEnergy > 1e-12) {
        // Compute max spectral magnitude across frequencies for unity peak gain
        double maxMag = 0.0;
        auto* freqOut = static_cast<fftw_complex*>(fftFreq_);
        const size_t n = std::min(taps, kFftSize);
        for (size_t f = 0; f < numFilters; ++f) {
            std::memset(fftTime_, 0, kFftSize * sizeof(double));
            std::memcpy(fftTime_, work[f].data(), n * sizeof(double));
            fftw_execute(static_cast<fftw_plan>(fwdPlan_));
            for (size_t k = 0; k < kFreqBins; ++k) {
                const double re = freqOut[k][0];
                const double im = freqOut[k][1];
                const double m = std::sqrt(re * re + im * im);
                if (m > maxMag) maxMag = m;
            }
        }
        // Only attenuate if IR boosts above unity (keeps Dirac / low-gain IRs accurate)
        // Or if energy is far larger than unity.
        const double scale = (maxMag > 1.0) ? (1.0 / maxMag) : 1.0;
        if (scale < 1.0) {
            for (size_t f = 0; f < numFilters; ++f) {
                for (double& s : work[f]) s *= scale;
            }
        }
    }

    irPart_.assign(numFilters, std::vector<std::vector<std::complex<double>>>(
        parts, std::vector<std::complex<double>>(kFreqBins, {0.0, 0.0})));

    auto* freqOut = static_cast<fftw_complex*>(fftFreq_);
    const double invN = 1.0 / static_cast<double>(kFftSize);

    for (size_t f = 0; f < numFilters; ++f) {
        for (size_t p = 0; p < parts; ++p) {
            std::memset(fftTime_, 0, kFftSize * sizeof(double));
            const size_t offset = p * kBlockSize;
            const size_t copyLen = std::min(kBlockSize, taps - offset);
            std::memcpy(fftTime_, work[f].data() + offset, copyLen * sizeof(double));
            fftw_execute(static_cast<fftw_plan>(fwdPlan_));
            for (size_t k = 0; k < kFreqBins; ++k) {
                irPart_[f][p][k] = {freqOut[k][0] * invN, freqOut[k][1] * invN};
            }
        }
    }

    fdlL_.assign(parts, std::vector<std::complex<double>>(kFreqBins, {0.0, 0.0}));
    fdlR_.assign(parts, std::vector<std::complex<double>>(kFreqBins, {0.0, 0.0}));
    numPartitions_ = parts;
    irChannels_ = static_cast<uint32_t>(numFilters);
    sampleRate_ = targetSampleRate;
    reset();
    return true;
}

bool Convolver64::loadIrSamples(const double* interleaved, size_t frames, uint32_t irChannels,
                                uint32_t irSampleRate, uint32_t targetSampleRate,
                                bool normalize, const std::string& label) {
    clearIr();
    if (!interleaved || frames == 0 || irChannels == 0 || irSampleRate == 0 || targetSampleRate == 0) {
        info_.error = "Invalid impulse response parameters.";
        return false;
    }

    const size_t cappedFrames = std::min(frames, kMaxIrFrames);
    const uint32_t useCh = (irChannels >= 4) ? 4 : (irChannels == 2 ? 2 : 1);

    std::vector<double> workingInterleaved(interleaved, interleaved + cappedFrames * irChannels);
    // Remap to useCh if > 4 channels
    if (irChannels != useCh) {
        std::vector<double> remapped(cappedFrames * useCh, 0.0);
        for (size_t i = 0; i < cappedFrames; ++i) {
            for (uint32_t c = 0; c < useCh; ++c) {
                remapped[i * useCh + c] = workingInterleaved[i * irChannels + c];
            }
        }
        workingInterleaved.swap(remapped);
    }

    size_t finalFrames = cappedFrames;
    if (irSampleRate != targetSampleRate) {
        SoxrResampler64 rs;
        ResamplerConfig rcfg;
        rcfg.quality = ResamplerQuality::VeryHigh;
        rcfg.phase = ResamplerPhase::Linear;
        if (rs.configure(irSampleRate, targetSampleRate, useCh, rcfg)) {
            std::vector<double> resampled;
            rs.process(workingInterleaved.data(), cappedFrames, resampled);
            rs.flush(resampled);
            if (!resampled.empty()) {
                workingInterleaved.swap(resampled);
                finalFrames = workingInterleaved.size() / useCh;
                if (finalFrames > kMaxIrFrames) {
                    finalFrames = kMaxIrFrames;
                    workingInterleaved.resize(finalFrames * useCh);
                }
            }
        }
    }

    std::vector<std::vector<double>> planar(useCh, std::vector<double>(finalFrames, 0.0));
    for (size_t i = 0; i < finalFrames; ++i) {
        for (uint32_t c = 0; c < useCh; ++c) {
            planar[c][i] = workingInterleaved[i * useCh + c];
        }
    }

    if (!buildPartitionsFromPlanar(planar, useCh, targetSampleRate, normalize)) {
        info_.error = "Failed to build FIR partitions.";
        return false;
    }

    info_.loaded = true;
    info_.path = label;
    info_.channels = useCh;
    info_.taps = finalFrames;
    info_.nativeSampleRate = irSampleRate;
    info_.workingSampleRate = targetSampleRate;
    info_.error.clear();
    return true;
}

void Convolver64::configure(const ConvolverConfig& config, uint32_t sampleRate) {
    const bool needReload = (config.irPath != config_.irPath)
        || (config.normalizeIr != config_.normalizeIr)
        || (sampleRate != sampleRate_ && info_.loaded);

    config_ = config;
    enabled_ = config.enabled;
    sampleRate_ = sampleRate > 0 ? sampleRate : 48000;

    const double w = std::clamp(config.wetPercent / 100.0, 0.0, 1.0);
    wet_ = w;
    dry_ = 1.0 - w;
    preampLinear_ = std::pow(10.0, std::clamp(config.preampDb, -36.0, 24.0) / 20.0);

    if (!config.irPath.empty() && needReload) {
        AudioDecoder dec;
        std::string err;
        if (!dec.open(config.irPath, &err)) {
            clearIr();
            info_.path = config.irPath;
            info_.error = err;
            return;
        }
        const auto fmt = dec.format();
        if (!fmt.isValid()) {
            clearIr();
            info_.path = config.irPath;
            info_.error = "Invalid IR stream format.";
            return;
        }
        std::vector<double> samples;
        constexpr size_t kChunk = 4096;
        std::vector<double> tmp(kChunk * fmt.channels);
        while (samples.size() / fmt.channels < kMaxIrFrames) {
            const size_t n = dec.readFrames(tmp.data(), kChunk);
            if (n == 0) break;
            samples.insert(samples.end(), tmp.begin(), tmp.begin() + n * fmt.channels);
        }
        const size_t frames = samples.size() / fmt.channels;
        loadIrSamples(samples.data(), frames, fmt.channels, fmt.sampleRate,
                      sampleRate_, config.normalizeIr, config.irPath);
    } else if (config.irPath.empty() && !config_.irPath.empty() && info_.loaded) {
        clearIr();
    }
}

void Convolver64::processBlock() {
    auto* freqBuf = static_cast<fftw_complex*>(fftFreq_);

    // 1. FFT of current overlap-save input blocks (L and R)
    std::memcpy(fftTime_, inBufL_.data(), kFftSize * sizeof(double));
    fftw_execute(static_cast<fftw_plan>(fwdPlan_));
    for (size_t k = 0; k < kFreqBins; ++k) {
        fdlL_[fdlPos_][k] = {freqBuf[k][0], freqBuf[k][1]};
    }

    std::memcpy(fftTime_, inBufR_.data(), kFftSize * sizeof(double));
    fftw_execute(static_cast<fftw_plan>(fwdPlan_));
    for (size_t k = 0; k < kFreqBins; ++k) {
        fdlR_[fdlPos_][k] = {freqBuf[k][0], freqBuf[k][1]};
    }

    // 2. Spectral multiply-accumulate across partitions
    std::fill(accL_.begin(), accL_.end(), std::complex<double>{0.0, 0.0});
    std::fill(accR_.begin(), accR_.end(), std::complex<double>{0.0, 0.0});

    for (size_t p = 0; p < numPartitions_; ++p) {
        const size_t fdlIdx = (fdlPos_ + numPartitions_ - p) % numPartitions_;
        const auto& xL = fdlL_[fdlIdx];
        const auto& xR = fdlR_[fdlIdx];

        if (irChannels_ == 1) {
            const auto& h = irPart_[0][p];
            for (size_t k = 0; k < kFreqBins; ++k) {
                accL_[k] += xL[k] * h[k];
                accR_[k] += xR[k] * h[k];
            }
        } else if (irChannels_ == 2) {
            const auto& hL = irPart_[0][p];
            const auto& hR = irPart_[1][p];
            for (size_t k = 0; k < kFreqBins; ++k) {
                accL_[k] += xL[k] * hL[k];
                accR_[k] += xR[k] * hR[k];
            }
        } else {
            // True stereo: 4-channel matrix [LL, LR, RL, RR]
            const auto& hLL = irPart_[0][p];
            const auto& hLR = irPart_[1][p];
            const auto& hRL = irPart_[2][p];
            const auto& hRR = irPart_[3][p];
            for (size_t k = 0; k < kFreqBins; ++k) {
                accL_[k] += xL[k] * hLL[k] + xR[k] * hRL[k];
                accR_[k] += xL[k] * hLR[k] + xR[k] * hRR[k];
            }
        }
    }

    // 3. Inverse FFT & keep valid second half (overlap-save)
    for (size_t k = 0; k < kFreqBins; ++k) {
        freqBuf[k][0] = accL_[k].real();
        freqBuf[k][1] = accL_[k].imag();
    }
    fftw_execute(static_cast<fftw_plan>(invPlan_));
    std::memcpy(wetOutL_.data(), fftTime_ + kBlockSize, kBlockSize * sizeof(double));

    for (size_t k = 0; k < kFreqBins; ++k) {
        freqBuf[k][0] = accR_[k].real();
        freqBuf[k][1] = accR_[k].imag();
    }
    fftw_execute(static_cast<fftw_plan>(invPlan_));
    std::memcpy(wetOutR_.data(), fftTime_ + kBlockSize, kBlockSize * sizeof(double));

    // Shift overlap history left by kBlockSize
    std::memmove(inBufL_.data(), inBufL_.data() + kBlockSize, kBlockSize * sizeof(double));
    std::memmove(inBufR_.data(), inBufR_.data() + kBlockSize, kBlockSize * sizeof(double));
    fdlPos_ = (fdlPos_ + 1) % numPartitions_;
}

void Convolver64::process(double* interleaved, size_t frames, uint32_t channels) {
    if (!isActive() || !interleaved || frames == 0 || channels == 0) return;

    const double wet = wet_ * preampLinear_;
    const double dry = dry_;

    for (size_t i = 0; i < frames; ++i) {
        double* f = interleaved + i * channels;
        const double inL = f[0];
        const double inR = (channels >= 2) ? f[1] : f[0];

        // Emit delayed dry + wet from previously computed block
        const double outL = dryDelayL_[hopPos_] * dry + wetOutL_[hopPos_] * wet;
        const double outR = dryDelayR_[hopPos_] * dry + wetOutR_[hopPos_] * wet;

        // Store incoming sample into second half of overlap-save input buffer & dry delay line
        inBufL_[kBlockSize + hopPos_] = inL;
        inBufR_[kBlockSize + hopPos_] = inR;
        dryDelayL_[hopPos_] = inL;
        dryDelayR_[hopPos_] = inR;

        f[0] = outL;
        if (channels >= 2) f[1] = outR;

        if (++hopPos_ >= kBlockSize) {
            hopPos_ = 0;
            processBlock();
        }
    }
}

} // namespace harmonious
