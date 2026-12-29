#include "harmonious/dsp/SpectrumAnalyzer.h"
#include "harmonious/dsp/FftwMutex.h"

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

void SpectrumAnalyzer::pushInterleaved(const double* data, size_t frames,
                                       uint32_t channels, uint32_t sampleRate) {
    if (!data || frames == 0 || channels == 0) return;
    sampleRate_.store(sampleRate > 0 ? sampleRate : 48000, std::memory_order_relaxed);

    double tmp[256];
    size_t idx = 0;
    while (idx < frames) {
        const size_t chunk = std::min<size_t>(256, frames - idx);
        for (size_t i = 0; i < chunk; ++i) {
            double mono = 0.0;
            const double* f = data + (idx + i) * channels;
            for (uint32_t ch = 0; ch < channels; ++ch) {
                mono += f[ch];
            }
            tmp[i] = mono / static_cast<double>(channels);
        }
        tapRing_.push(tmp, chunk);
        idx += chunk;
    }
}

void SpectrumAnalyzer::reset() {
    std::fill(timeBuf_.begin(), timeBuf_.end(), 0.0);
    smoothDb_.fill(-120.0f);
    // Drain ring gently from consumer side on next compute if needed.
}

void SpectrumAnalyzer::computeSpectrum(std::array<float, kSpectrumBins>& outBinsDb,
                                       uint32_t& outSampleRate) {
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

        for (size_t b = 0; b < kSpectrumBins; ++b) {
            const double t0 = static_cast<double>(b) / static_cast<double>(kSpectrumBins);
            const double t1 = static_cast<double>(b + 1) / static_cast<double>(kSpectrumBins);
            const double f0 = std::pow(10.0, logMin + t0 * (logMax - logMin));
            const double f1 = std::pow(10.0, logMin + t1 * (logMax - logMin));

            size_t i0 = std::clamp<size_t>(static_cast<size_t>(std::floor(f0 / binHz)), 1, maxBin);
            size_t i1 = std::clamp<size_t>(static_cast<size_t>(std::ceil(f1 / binHz)), i0, maxBin);

            double maxMag = 0.0;
            for (size_t k = i0; k <= i1; ++k) {
                const double re = out[k][0];
                const double im = out[k][1];
                const double mag = std::sqrt(re * re + im * im);
                if (mag > maxMag) maxMag = mag;
            }
            const float db = std::clamp(
                static_cast<float>(20.0 * std::log10(std::max(maxMag, 1e-6))), -120.0f, 6.0f);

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

} // namespace harmonious
