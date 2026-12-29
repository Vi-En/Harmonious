#include "harmonious/dsp/Convolver64.h"
#include "harmonious/decode/AudioDecoder.h"
#include "harmonious/dsp/FftwMutex.h"
#include "harmonious/dsp/SoxrResampler64.h"

#include <fftw3.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace harmonious {

namespace {
size_t nextPow2(size_t n) {
    size_t p = 1;
    while (p < n && p < (1u << 20)) p <<= 1;
    return p;
}
} // namespace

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
    shuttingDown_.store(true, std::memory_order_release);
    loadGen_.fetch_add(1, std::memory_order_release);
    if (loaderThread_.joinable()) loaderThread_.join();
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
    loadGen_.fetch_add(1, std::memory_order_release);
    activeIr_.store(nullptr, std::memory_order_release);
    fdlL_.clear();
    fdlR_.clear();
    fdlPartitions_ = 0;
    {
        std::lock_guard<std::mutex> lock(infoMutex_);
        info_ = {};
        inMemoryIr_ = false;
    }
    reset();
}

void Convolver64::reset() {
    std::fill(inBufL_.begin(), inBufL_.end(), 0.0);
    std::fill(inBufR_.begin(), inBufR_.end(), 0.0);
    std::fill(wetOutL_.begin(), wetOutL_.end(), 0.0);
    std::fill(wetOutR_.begin(), wetOutR_.end(), 0.0);
    std::fill(dryDelayL_.begin(), dryDelayL_.end(), 0.0);
    std::fill(dryDelayR_.begin(), dryDelayR_.end(), 0.0);
    std::fill(fdlL_.begin(), fdlL_.end(), std::complex<double>{0.0, 0.0});
    std::fill(fdlR_.begin(), fdlR_.end(), std::complex<double>{0.0, 0.0});
    fdlPos_ = 0;
    hopPos_ = 0;
}

std::shared_ptr<Convolver64::CompiledIr> Convolver64::buildIrFromPlanar(
    const std::vector<std::vector<double>>& irCh,
    uint32_t irChannels,
    uint32_t targetSampleRate,
    bool normalize) {
    if (irCh.empty() || irCh[0].empty()) return nullptr;

    const size_t taps = irCh[0].size();
    const size_t numFilters = (irChannels >= 4) ? 4 : (irChannels == 2 ? 2 : 1);
    const size_t parts = (taps + kBlockSize - 1) / kBlockSize;

    std::vector<std::vector<double>> work(numFilters);
    double maxEnergy = 0.0;
    for (size_t f = 0; f < numFilters; ++f) {
        work[f] = irCh[f];
        double e = 0.0;
        for (double s : work[f]) e += s * s;
        if (e > maxEnergy) maxEnergy = e;
    }

    // Full-IR spectral peak normalization (handles long room IRs and linear-phase symmetric FIRs).
    if (normalize && maxEnergy > 1e-12) {
        const size_t normN = std::max(kFftSize, nextPow2(taps));
        const size_t normBins = normN / 2 + 1;
        double maxMag = 0.0;
        {
            double* nTime = nullptr;
            fftw_complex* nFreq = nullptr;
            fftw_plan nPlan = nullptr;
            {
                std::lock_guard<std::mutex> lock(fftwPlanMutex());
                nTime = fftw_alloc_real(normN);
                nFreq = fftw_alloc_complex(normBins);
                nPlan = fftw_plan_dft_r2c_1d(static_cast<int>(normN), nTime, nFreq, FFTW_ESTIMATE);
            }
            if (nTime && nFreq && nPlan) {
                for (size_t f = 0; f < numFilters; ++f) {
                    std::memset(nTime, 0, normN * sizeof(double));
                    const size_t nCopy = std::min(work[f].size(), normN);
                    std::memcpy(nTime, work[f].data(), nCopy * sizeof(double));
                    fftw_execute(nPlan);
                    for (size_t k = 0; k < normBins; ++k) {
                        const double re = nFreq[k][0];
                        const double im = nFreq[k][1];
                        const double m = std::sqrt(re * re + im * im);
                        if (m > maxMag) maxMag = m;
                    }
                }
            }
            {
                std::lock_guard<std::mutex> lock(fftwPlanMutex());
                if (nPlan) fftw_destroy_plan(nPlan);
                if (nFreq) fftw_free(nFreq);
                if (nTime) fftw_free(nTime);
            }
        }
        const double scale = (maxMag > 1.0) ? (1.0 / maxMag) : 1.0;
        if (scale < 1.0) {
            for (size_t f = 0; f < numFilters; ++f) {
                for (double& s : work[f]) s *= scale;
            }
        }
    }

    auto compiled = std::make_shared<CompiledIr>();
    compiled->numPartitions = parts;
    compiled->irChannels = static_cast<uint32_t>(numFilters);
    compiled->irSlab.assign(numFilters * parts * kFreqBins, {0.0, 0.0});

    // Thread-safe private scratch buffers for partition FFT compilation
    double* pTime = nullptr;
    fftw_complex* pFreq = nullptr;
    fftw_plan pPlan = nullptr;
    {
        std::lock_guard<std::mutex> lock(fftwPlanMutex());
        pTime = fftw_alloc_real(kFftSize);
        pFreq = fftw_alloc_complex(kFreqBins);
        pPlan = fftw_plan_dft_r2c_1d(static_cast<int>(kFftSize), pTime, pFreq, FFTW_ESTIMATE);
    }
    if (!pTime || !pFreq || !pPlan) {
        std::lock_guard<std::mutex> lock(fftwPlanMutex());
        if (pPlan) fftw_destroy_plan(pPlan);
        if (pFreq) fftw_free(pFreq);
        if (pTime) fftw_free(pTime);
        return nullptr;
    }

    const double invN = 1.0 / static_cast<double>(kFftSize);
    for (size_t f = 0; f < numFilters; ++f) {
        for (size_t p = 0; p < parts; ++p) {
            std::memset(pTime, 0, kFftSize * sizeof(double));
            const size_t offset = p * kBlockSize;
            const size_t copyLen = std::min(kBlockSize, taps - offset);
            std::memcpy(pTime, work[f].data() + offset, copyLen * sizeof(double));
            fftw_execute(pPlan);
            std::complex<double>* dst = compiled->irSlab.data() + (f * parts + p) * kFreqBins;
            for (size_t k = 0; k < kFreqBins; ++k) {
                dst[k] = {pFreq[k][0] * invN, pFreq[k][1] * invN};
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(fftwPlanMutex());
        fftw_destroy_plan(pPlan);
        fftw_free(pFreq);
        fftw_free(pTime);
    }
    compiled->info.workingSampleRate = targetSampleRate;
    return compiled;
}

void Convolver64::installCompiledIr(std::shared_ptr<CompiledIr> ir) {
    if (!ir) return;
    {
        std::lock_guard<std::mutex> lock(infoMutex_);
        info_ = ir->info;
    }
    activeIr_.store(std::shared_ptr<const CompiledIr>(std::move(ir)), std::memory_order_release);
}

bool Convolver64::loadIrSamples(const double* interleaved, size_t frames, uint32_t irChannels,
                                uint32_t irSampleRate, uint32_t targetSampleRate,
                                bool normalize, const std::string& label) {
    clearIr();
    if (!interleaved || frames == 0 || irChannels == 0 || irSampleRate == 0 || targetSampleRate == 0) {
        std::lock_guard<std::mutex> lock(infoMutex_);
        info_.error = "Invalid impulse response parameters.";
        return false;
    }

    const size_t cappedFrames = std::min(frames, kMaxIrFrames);
    const uint32_t useCh = (irChannels >= 4) ? 4 : (irChannels == 2 ? 2 : 1);

    std::vector<double> workingInterleaved(interleaved, interleaved + cappedFrames * irChannels);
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

    auto compiled = buildIrFromPlanar(planar, useCh, targetSampleRate, normalize);
    if (!compiled) {
        std::lock_guard<std::mutex> lock(infoMutex_);
        info_.error = "Failed to build FIR partitions.";
        return false;
    }

    compiled->info.loaded = true;
    compiled->info.path = label;
    compiled->info.channels = useCh;
    compiled->info.taps = finalFrames;
    compiled->info.nativeSampleRate = irSampleRate;
    compiled->info.workingSampleRate = targetSampleRate;
    compiled->info.error.clear();

    fdlL_.assign(compiled->numPartitions * kFreqBins, {0.0, 0.0});
    fdlR_.assign(compiled->numPartitions * kFreqBins, {0.0, 0.0});
    fdlPartitions_ = compiled->numPartitions;
    sampleRate_ = targetSampleRate;
    {
        std::lock_guard<std::mutex> lock(infoMutex_);
        inMemoryIr_ = true;
    }
    reset();
    installCompiledIr(std::move(compiled));
    return true;
}

void Convolver64::configure(const ConvolverConfig& config, uint32_t sampleRate) {
    const uint32_t newRate = sampleRate > 0 ? sampleRate : 48000;
    const bool hadPath = !config_.irPath.empty();
    bool loadedNow = false;
    bool memLoaded = false;
    {
        std::lock_guard<std::mutex> lock(infoMutex_);
        loadedNow = info_.loaded;
        memLoaded = inMemoryIr_;
    }
    const bool needReload = (config.irPath != config_.irPath)
        || (config.normalizeIr != config_.normalizeIr)
        || (newRate != sampleRate_ && loadedNow);

    config_ = config;
    enabled_ = config.enabled;
    sampleRate_ = newRate;

    targetWet_ = std::clamp(config.wetPercent / 100.0, 0.0, 1.0);
    targetPreampLinear_ = std::pow(10.0, std::clamp(config.preampDb, -36.0, 24.0) / 20.0);
    mixSlewCoeff_ = std::exp(-1.0 / (0.008 * static_cast<double>(newRate))); // ~8 ms click-free mix slew

    if (config.irPath.empty()) {
        if (hadPath || (!memLoaded && loadedNow)) {
            clearIr();
        }
        return;
    }

    if (!needReload) return;
    {
        std::lock_guard<std::mutex> lock(infoMutex_);
        inMemoryIr_ = false;
    }

    // Compile IR asynchronously off the audio output thread and swap atomically via shared_ptr.
    if (loaderThread_.joinable()) {
        loadGen_.fetch_add(1, std::memory_order_release);
        loaderThread_.join();
    }
    const uint64_t myGen = loadGen_.fetch_add(1, std::memory_order_release) + 1;
    const std::string pathCopy = config.irPath;
    const bool normCopy = config.normalizeIr;
    const uint32_t srCopy = newRate;

    loaderThread_ = std::thread([this, myGen, pathCopy, normCopy, srCopy]() {
        AudioDecoder dec;
        std::string err;
        if (!dec.open(pathCopy, &err)) {
            if (loadGen_.load(std::memory_order_acquire) == myGen && !shuttingDown_.load()) {
                std::lock_guard<std::mutex> lock(infoMutex_);
                info_.loaded = false;
                info_.path = pathCopy;
                info_.error = err;
            }
            return;
        }
        const auto fmt = dec.format();
        if (!fmt.isValid()) {
            if (loadGen_.load(std::memory_order_acquire) == myGen && !shuttingDown_.load()) {
                std::lock_guard<std::mutex> lock(infoMutex_);
                info_.loaded = false;
                info_.path = pathCopy;
                info_.error = "Invalid IR stream format.";
            }
            return;
        }
        std::vector<double> samples;
        constexpr size_t kChunk = 4096;
        std::vector<double> tmp(kChunk * fmt.channels);
        while (samples.size() / fmt.channels < kMaxIrFrames) {
            if (loadGen_.load(std::memory_order_acquire) != myGen || shuttingDown_.load()) return;
            const size_t n = dec.readFrames(tmp.data(), kChunk);
            if (n == 0) break;
            samples.insert(samples.end(), tmp.begin(), tmp.begin() + n * fmt.channels);
        }
        if (loadGen_.load(std::memory_order_acquire) != myGen || shuttingDown_.load()) return;

        const size_t cappedFrames = std::min(samples.size() / fmt.channels, kMaxIrFrames);
        const uint32_t useCh = (fmt.channels >= 4) ? 4 : (fmt.channels == 2 ? 2 : 1);
        std::vector<double> workingInterleaved(samples.data(), samples.data() + cappedFrames * fmt.channels);
        if (fmt.channels != useCh) {
            std::vector<double> remapped(cappedFrames * useCh, 0.0);
            for (size_t i = 0; i < cappedFrames; ++i) {
                for (uint32_t c = 0; c < useCh; ++c) remapped[i * useCh + c] = workingInterleaved[i * fmt.channels + c];
            }
            workingInterleaved.swap(remapped);
        }
        size_t finalFrames = cappedFrames;
        if (fmt.sampleRate != srCopy) {
            SoxrResampler64 rs;
            ResamplerConfig rcfg;
            rcfg.quality = ResamplerQuality::VeryHigh;
            rcfg.phase = ResamplerPhase::Linear;
            if (rs.configure(fmt.sampleRate, srCopy, useCh, rcfg)) {
                std::vector<double> resampled;
                rs.process(workingInterleaved.data(), cappedFrames, resampled);
                rs.flush(resampled);
                if (!resampled.empty()) {
                    workingInterleaved.swap(resampled);
                    finalFrames = std::min(workingInterleaved.size() / useCh, kMaxIrFrames);
                }
            }
        }
        std::vector<std::vector<double>> planar(useCh, std::vector<double>(finalFrames, 0.0));
        for (size_t i = 0; i < finalFrames; ++i) {
            for (uint32_t c = 0; c < useCh; ++c) planar[c][i] = workingInterleaved[i * useCh + c];
        }
        auto compiled = buildIrFromPlanar(planar, useCh, srCopy, normCopy);
        if (!compiled) return;
        compiled->info.loaded = true;
        compiled->info.path = pathCopy;
        compiled->info.channels = useCh;
        compiled->info.taps = finalFrames;
        compiled->info.nativeSampleRate = fmt.sampleRate;
        compiled->info.workingSampleRate = srCopy;
        compiled->info.error.clear();

        if (loadGen_.load(std::memory_order_acquire) == myGen && !shuttingDown_.load()) {
            {
                std::lock_guard<std::mutex> lock(infoMutex_);
                info_ = compiled->info;
            }
            activeIr_.store(std::shared_ptr<const CompiledIr>(std::move(compiled)), std::memory_order_release);
        }
    });
}

void Convolver64::processBlock(const CompiledIr& ir) {
    const size_t parts = ir.numPartitions;
    if (fdlPartitions_ != parts) {
        fdlL_.assign(parts * kFreqBins, {0.0, 0.0});
        fdlR_.assign(parts * kFreqBins, {0.0, 0.0});
        fdlPartitions_ = parts;
        fdlPos_ = 0;
    }

    auto* freqBuf = static_cast<fftw_complex*>(fftFreq_);

    std::memcpy(fftTime_, inBufL_.data(), kFftSize * sizeof(double));
    fftw_execute(static_cast<fftw_plan>(fwdPlan_));
    std::complex<double>* fdlCurL = fdlL_.data() + fdlPos_ * kFreqBins;
    for (size_t k = 0; k < kFreqBins; ++k) fdlCurL[k] = {freqBuf[k][0], freqBuf[k][1]};

    std::memcpy(fftTime_, inBufR_.data(), kFftSize * sizeof(double));
    fftw_execute(static_cast<fftw_plan>(fwdPlan_));
    std::complex<double>* fdlCurR = fdlR_.data() + fdlPos_ * kFreqBins;
    for (size_t k = 0; k < kFreqBins; ++k) fdlCurR[k] = {freqBuf[k][0], freqBuf[k][1]};

    std::fill(accL_.begin(), accL_.end(), std::complex<double>{0.0, 0.0});
    std::fill(accR_.begin(), accR_.end(), std::complex<double>{0.0, 0.0});

    for (size_t p = 0; p < parts; ++p) {
        const size_t fdlIdx = (fdlPos_ + parts - p) % parts;
        const std::complex<double>* xL = fdlL_.data() + fdlIdx * kFreqBins;
        const std::complex<double>* xR = fdlR_.data() + fdlIdx * kFreqBins;

        if (ir.irChannels == 1) {
            const std::complex<double>* h = ir.irSlab.data() + p * kFreqBins;
            for (size_t k = 0; k < kFreqBins; ++k) {
                accL_[k] += xL[k] * h[k];
                accR_[k] += xR[k] * h[k];
            }
        } else if (ir.irChannels == 2) {
            const std::complex<double>* hL = ir.irSlab.data() + p * kFreqBins;
            const std::complex<double>* hR = ir.irSlab.data() + (parts + p) * kFreqBins;
            for (size_t k = 0; k < kFreqBins; ++k) {
                accL_[k] += xL[k] * hL[k];
                accR_[k] += xR[k] * hR[k];
            }
        } else {
            const std::complex<double>* hLL = ir.irSlab.data() + p * kFreqBins;
            const std::complex<double>* hLR = ir.irSlab.data() + (parts + p) * kFreqBins;
            const std::complex<double>* hRL = ir.irSlab.data() + (2 * parts + p) * kFreqBins;
            const std::complex<double>* hRR = ir.irSlab.data() + (3 * parts + p) * kFreqBins;
            for (size_t k = 0; k < kFreqBins; ++k) {
                accL_[k] += xL[k] * hLL[k] + xR[k] * hRL[k];
                accR_[k] += xL[k] * hLR[k] + xR[k] * hRR[k];
            }
        }
    }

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

    std::memmove(inBufL_.data(), inBufL_.data() + kBlockSize, kBlockSize * sizeof(double));
    std::memmove(inBufR_.data(), inBufR_.data() + kBlockSize, kBlockSize * sizeof(double));
    fdlPos_ = (fdlPos_ + 1) % parts;
}

void Convolver64::process(double* interleaved, size_t frames, uint32_t channels) {
    if (!enabled_ || !interleaved || frames == 0 || channels == 0) return;
    auto ir = activeIr_.load(std::memory_order_acquire);
    if (!ir || !ir->info.loaded || ir->numPartitions == 0) return;

    const double k = (mixSlewCoeff_ > 0.0) ? (1.0 - mixSlewCoeff_) : 1.0;

    for (size_t i = 0; i < frames; ++i) {
        currentWet_ += (targetWet_ - currentWet_) * k;
        preampLinear_ += (targetPreampLinear_ - preampLinear_) * k;
        const double wet = currentWet_ * preampLinear_;
        const double dry = 1.0 - currentWet_;

        double* f = interleaved + i * channels;
        const double inL = f[0];
        const double inR = (channels >= 2) ? f[1] : f[0];

        const double outL = dryDelayL_[hopPos_] * dry + wetOutL_[hopPos_] * wet;
        const double outR = dryDelayR_[hopPos_] * dry + wetOutR_[hopPos_] * wet;

        inBufL_[kBlockSize + hopPos_] = inL;
        inBufR_[kBlockSize + hopPos_] = inR;
        dryDelayL_[hopPos_] = inL;
        dryDelayR_[hopPos_] = inR;

        f[0] = outL;
        if (channels >= 2) f[1] = outR;

        if (++hopPos_ >= kBlockSize) {
            hopPos_ = 0;
            processBlock(*ir);
        }
    }
}

} // namespace harmonious
