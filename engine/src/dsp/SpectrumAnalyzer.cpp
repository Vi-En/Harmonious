#include "harmonious/dsp/SpectrumAnalyzer.h"
#include "harmonious/dsp/FftwMutex.h"

#include <ebur128.h>
#include <fftw3.h>

#include <algorithm>
#include <cmath>

namespace harmonious {

namespace {
constexpr double kPi = 3.14159265358979323846;
} // namespace

SpectrumAnalyzer::SpectrumAnalyzer()
    : timeBuf_(kFftSize, 0.0),
      window_(kFftSize, 0.0),
      fftIn_(kFftSize, 0.0) {
    smoothDb_.fill(-120.0f);

    double winSum = 0.0;
    for (size_t i = 0; i < kFftSize; ++i) {
        window_[i] = 0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(kFftSize - 1)));
        winSum += window_[i];
    }
    const double norm = 2.0 / std::max(winSum, 1.0);
    for (size_t i = 0; i < kFftSize; ++i) {
        window_[i] *= norm;
    }

    std::lock_guard<std::mutex> lock(fftwPlanMutex());
    auto* out = fftw_alloc_complex(kFftSize / 2 + 1);
    fftOut_ = out;
    plan_ = fftw_plan_dft_r2c_1d(static_cast<int>(kFftSize), fftIn_.data(), out, FFTW_ESTIMATE);
}

SpectrumAnalyzer::~SpectrumAnalyzer() {
    if (eburState_) {
        auto* st = static_cast<ebur128_state*>(eburState_);
        ebur128_destroy(&st);
        eburState_ = nullptr;
    }
    std::lock_guard<std::mutex> lock(fftwPlanMutex());
    if (plan_) {
        fftw_destroy_plan(static_cast<fftw_plan>(plan_));
        plan_ = nullptr;
    }
    if (fftOut_) {
        fftw_free(static_cast<fftw_complex*>(fftOut_));
        fftOut_ = nullptr;
    }
}

void SpectrumAnalyzer::recreateEbur128(uint32_t sr) {
    if (eburState_) {
        auto* st = static_cast<ebur128_state*>(eburState_);
        ebur128_destroy(&st);
        eburState_ = nullptr;
    }
    const uint32_t useSr = sr > 0 ? sr : 48000;
    eburState_ = ebur128_init(2, useSr,
                              EBUR128_MODE_M | EBUR128_MODE_S | EBUR128_MODE_I |
                              EBUR128_MODE_LRA | EBUR128_MODE_TRUE_PEAK);
    eburRate_ = useSr;
    lastMomentary_ = -70.0f;
    lastShortTerm_ = -70.0f;
    lastIntegrated_ = -70.0f;
    lastLra_ = 0.0f;
    lastTruePeakDbtp_ = -120.0f;
}

void SpectrumAnalyzer::pushInterleaved(const double* data, size_t frames,
                                       uint32_t channels, uint32_t sampleRate) {
    if (!data || frames == 0 || channels == 0) return;
    sampleRate_.store(sampleRate > 0 ? sampleRate : 48000, std::memory_order_relaxed);

    double tmp[256];
    double stereoTmp[512];
    size_t idx = 0;
    while (idx < frames) {
        const size_t chunk = std::min<size_t>(256, frames - idx);
        for (size_t i = 0; i < chunk; ++i) {
            double mono = 0.0;
            const double* f = data + (idx + i) * channels;
            for (uint32_t ch = 0; ch < channels; ++ch) mono += f[ch];
            tmp[i] = mono / static_cast<double>(channels);
            stereoTmp[i * 2 + 0] = f[0];
            stereoTmp[i * 2 + 1] = (channels >= 2) ? f[1] : f[0];
        }
        tapRing_.push(tmp, chunk);
        lufsRing_.push(stereoTmp, chunk * 2);
        idx += chunk;
    }
}

void SpectrumAnalyzer::reset() {
    resetPending_.store(true, std::memory_order_release);
}

void SpectrumAnalyzer::computeSpectrum(std::array<float, kSpectrumBins>& outBinsDb,
                                       uint32_t& outSampleRate) {
    if (resetPending_.exchange(false, std::memory_order_acq_rel)) {
        std::fill(timeBuf_.begin(), timeBuf_.end(), 0.0);
        smoothDb_.fill(-120.0f);
        double drain[1024];
        while (tapRing_.pop(drain, 1024) > 0) {}
        while (lufsRing_.pop(drain, 1024) > 0) {}
        recreateEbur128(sampleRate_.load(std::memory_order_relaxed));
    }

    const uint32_t sr = sampleRate_.load(std::memory_order_relaxed);
    outSampleRate = sr;

    double pull[1024];
    size_t totalPulled = 0;
    for (int iter = 0; iter < 16; ++iter) {
        const size_t got = tapRing_.pop(pull, 1024);
        if (got == 0) break;
        if (got >= kFftSize) {
            std::copy(pull + (got - kFftSize), pull + got, timeBuf_.begin());
        } else {
            std::copy(timeBuf_.begin() + got, timeBuf_.end(), timeBuf_.begin());
            std::copy(pull, pull + got, timeBuf_.end() - got);
        }
        totalPulled += got;
    }

    if (totalPulled > 0 && plan_ && fftOut_) {
        for (size_t i = 0; i < kFftSize; ++i) {
            fftIn_[i] = timeBuf_[i] * window_[i];
        }
        fftw_execute(static_cast<fftw_plan>(plan_));

        const auto* out = static_cast<const fftw_complex*>(fftOut_);
        const double nyquist = std::max(200.0, static_cast<double>(sr) * 0.5);
        const double fMin = 20.0;
        const double fMax = std::min(22000.0, nyquist);
        const double logMin = std::log10(fMin);
        const double logMax = std::log10(fMax);
        const double binHz = static_cast<double>(sr) / static_cast<double>(kFftSize);
        const size_t maxBin = kFftSize / 2;

        auto binMag = [&](size_t k) -> double {
            k = std::clamp<size_t>(k, 0, maxBin);
            const double re = out[k][0];
            const double im = out[k][1];
            return std::sqrt(re * re + im * im);
        };

        for (size_t b = 0; b < kSpectrumBins; ++b) {
            const double t0 = static_cast<double>(b) / static_cast<double>(kSpectrumBins);
            const double t1 = static_cast<double>(b + 1) / static_cast<double>(kSpectrumBins);
            const double f0 = std::pow(10.0, logMin + t0 * (logMax - logMin));
            const double f1 = std::pow(10.0, logMin + t1 * (logMax - logMin));

            const double fracIdx = (0.5 * (f0 + f1)) / binHz;
            size_t i0 = std::clamp<size_t>(static_cast<size_t>(std::floor(f0 / binHz)), 1, maxBin);
            size_t i1 = std::clamp<size_t>(static_cast<size_t>(std::ceil(f1 / binHz)), i0, maxBin);

            double mag = 0.0;
            if (i1 - i0 <= 1) {
                // Sub-bass / low-mid: log-parabolic linear interpolation avoids staircase bins
                const size_t k0 = std::clamp<size_t>(static_cast<size_t>(std::floor(fracIdx)), 1, maxBin - 1);
                const double frac = std::clamp(fracIdx - static_cast<double>(k0), 0.0, 1.0);
                const double m0 = binMag(k0);
                const double m1 = binMag(k0 + 1);
                mag = m0 * (1.0 - frac) + m1 * frac;
            } else {
                for (size_t k = i0; k <= i1; ++k) {
                    const double m = binMag(k);
                    if (m > mag) mag = m;
                }
            }
            const float db = std::clamp(
                static_cast<float>(20.0 * std::log10(std::max(mag, 1e-6))), -120.0f, 6.0f);

            const float prev = smoothDb_[b];
            smoothDb_[b] = (db > prev) ? (prev + (db - prev) * 0.55f)
                                       : (prev + (db - prev) * 0.16f);
        }
    } else {
        for (size_t b = 0; b < kSpectrumBins; ++b) {
            smoothDb_[b] = std::max(-120.0f, smoothDb_[b] - 1.5f);
        }
    }

    outBinsDb = smoothDb_;
}

void SpectrumAnalyzer::fillLoudness(MeterSnapshot& snap) {
    const uint32_t sr = sampleRate_.load(std::memory_order_relaxed);
    if (!eburState_ || eburRate_ != sr) {
        recreateEbur128(sr);
    }
    auto* st = static_cast<ebur128_state*>(eburState_);
    if (!st) return;

    double pull[1024];
    bool fedAny = false;
    for (int iter = 0; iter < 32; ++iter) {
        const size_t got = lufsRing_.pop(pull, 1024);
        const size_t frames = got / 2;
        if (frames == 0) break;
        ebur128_add_frames_double(st, pull, frames);
        fedAny = true;
    }

    if (fedAny) {
        double v = -70.0;
        if (ebur128_loudness_momentary(st, &v) == EBUR128_SUCCESS && std::isfinite(v))
            lastMomentary_ = static_cast<float>(std::clamp(v, -70.0, 12.0));
        if (ebur128_loudness_shortterm(st, &v) == EBUR128_SUCCESS && std::isfinite(v))
            lastShortTerm_ = static_cast<float>(std::clamp(v, -70.0, 12.0));
        if (ebur128_loudness_global(st, &v) == EBUR128_SUCCESS && std::isfinite(v))
            lastIntegrated_ = static_cast<float>(std::clamp(v, -70.0, 12.0));
        if (ebur128_loudness_range(st, &v) == EBUR128_SUCCESS && std::isfinite(v))
            lastLra_ = static_cast<float>(std::clamp(v, 0.0, 40.0));
        double tp0 = 0.0, tp1 = 0.0;
        ebur128_true_peak(st, 0, &tp0);
        ebur128_true_peak(st, 1, &tp1);
        const double tp = std::max(tp0, tp1);
        lastTruePeakDbtp_ = static_cast<float>(std::clamp(20.0 * std::log10(std::max(tp, 1e-6)), -120.0, 12.0));
    }

    snap.lufsMomentary = lastMomentary_;
    snap.lufsShortTerm = lastShortTerm_;
    snap.lufsIntegrated = lastIntegrated_;
    snap.lufsRange = lastLra_;
    snap.truePeakDbtp = lastTruePeakDbtp_;
}

} // namespace harmonious
