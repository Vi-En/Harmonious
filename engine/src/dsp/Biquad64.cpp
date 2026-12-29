#include "harmonious/dsp/Biquad64.h"

#include <algorithm>
#include <cmath>

namespace harmonious {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kDenormal = 1.0e-25;
}

void Biquad64::setIdentity() {
    tb0_ = 1.0; tb1_ = 0.0; tb2_ = 0.0;
    ta1_ = 0.0; ta2_ = 0.0;
    if (!initialized_) {
        b0_ = tb0_; b1_ = tb1_; b2_ = tb2_;
        a1_ = ta1_; a2_ = ta2_;
        active_ = false;
        initialized_ = true;
    } else {
        // Keep active briefly if slewing back to unity from non-unity to avoid clicks
        if (std::abs(b0_ - 1.0) < 1e-9 && std::abs(b1_) < 1e-9 && std::abs(b2_) < 1e-9
            && std::abs(a1_) < 1e-9 && std::abs(a2_) < 1e-9) {
            active_ = false;
        }
    }
}

void Biquad64::setChannels(uint32_t channels) {
    if (z1_.size() != channels) {
        z1_.assign(channels, 0.0);
        z2_.assign(channels, 0.0);
    }
}

void Biquad64::reset() {
    std::fill(z1_.begin(), z1_.end(), 0.0);
    std::fill(z2_.begin(), z2_.end(), 0.0);
    b0_ = tb0_; b1_ = tb1_; b2_ = tb2_;
    a1_ = ta1_; a2_ = ta2_;
    if (std::abs(tb0_ - 1.0) < 1e-9 && std::abs(tb1_) < 1e-9 && std::abs(tb2_) < 1e-9
        && std::abs(ta1_) < 1e-9 && std::abs(ta2_) < 1e-9) {
        active_ = false;
    }
}

void Biquad64::configure(FilterType type, double freqHz, double gainDb, double q, double sampleRate) {
    if (sampleRate <= 0.0) {
        setIdentity();
        return;
    }

    const double nyquist = sampleRate * 0.495;
    const double fc = std::clamp(freqHz, 1.0, nyquist);
    const double Q = std::clamp(q, 0.05, 40.0);

    // Zero-gain peaking/shelving filters are exact unity.
    if ((type == FilterType::Peaking || type == FilterType::LowShelf || type == FilterType::HighShelf)
        && std::abs(gainDb) < 1e-6) {
        setIdentity();
        return;
    }

    const double w0 = 2.0 * kPi * fc / sampleRate;
    const double cosW0 = std::cos(w0);
    const double sinW0 = std::sin(w0);
    const double alpha = sinW0 / (2.0 * Q);
    const double A = std::pow(10.0, gainDb / 40.0);

    double b0 = 1.0, b1 = 0.0, b2 = 0.0;
    double a0 = 1.0, a1 = 0.0, a2 = 0.0;

    switch (type) {
    case FilterType::Peaking:
        b0 = 1.0 + alpha * A;
        b1 = -2.0 * cosW0;
        b2 = 1.0 - alpha * A;
        a0 = 1.0 + alpha / A;
        a1 = -2.0 * cosW0;
        a2 = 1.0 - alpha / A;
        break;

    case FilterType::LowShelf: {
        const double twoSqrtAAlpha = 2.0 * std::sqrt(A) * alpha;
        b0 = A * ((A + 1.0) - (A - 1.0) * cosW0 + twoSqrtAAlpha);
        b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cosW0);
        b2 = A * ((A + 1.0) - (A - 1.0) * cosW0 - twoSqrtAAlpha);
        a0 = (A + 1.0) + (A - 1.0) * cosW0 + twoSqrtAAlpha;
        a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cosW0);
        a2 = (A + 1.0) + (A - 1.0) * cosW0 - twoSqrtAAlpha;
        break;
    }

    case FilterType::HighShelf: {
        const double twoSqrtAAlpha = 2.0 * std::sqrt(A) * alpha;
        b0 = A * ((A + 1.0) + (A - 1.0) * cosW0 + twoSqrtAAlpha);
        b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cosW0);
        b2 = A * ((A + 1.0) + (A - 1.0) * cosW0 - twoSqrtAAlpha);
        a0 = (A + 1.0) - (A - 1.0) * cosW0 + twoSqrtAAlpha;
        a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cosW0);
        a2 = (A + 1.0) - (A - 1.0) * cosW0 - twoSqrtAAlpha;
        break;
    }

    case FilterType::LowPass:
        b0 = (1.0 - cosW0) * 0.5;
        b1 = 1.0 - cosW0;
        b2 = (1.0 - cosW0) * 0.5;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosW0;
        a2 = 1.0 - alpha;
        break;

    case FilterType::HighPass:
        b0 = (1.0 + cosW0) * 0.5;
        b1 = -(1.0 + cosW0);
        b2 = (1.0 + cosW0) * 0.5;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosW0;
        a2 = 1.0 - alpha;
        break;

    case FilterType::BandPass:
        b0 = alpha;
        b1 = 0.0;
        b2 = -alpha;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosW0;
        a2 = 1.0 - alpha;
        break;

    case FilterType::Notch:
        b0 = 1.0;
        b1 = -2.0 * cosW0;
        b2 = 1.0;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosW0;
        a2 = 1.0 - alpha;
        break;

    case FilterType::AllPass:
        b0 = 1.0 - alpha;
        b1 = -2.0 * cosW0;
        b2 = 1.0 + alpha;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosW0;
        a2 = 1.0 - alpha;
        break;
    }

    const double invA0 = 1.0 / a0;
    tb0_ = b0 * invA0;
    tb1_ = b1 * invA0;
    tb2_ = b2 * invA0;
    ta1_ = a1 * invA0;
    ta2_ = a2 * invA0;
    coeffSlew_ = std::exp(-1.0 / (0.008 * sampleRate)); // ~8 ms click-free slew
    if (!initialized_) {
        b0_ = tb0_; b1_ = tb1_; b2_ = tb2_;
        a1_ = ta1_; a2_ = ta2_;
        initialized_ = true;
    }
    active_ = true;
}

double Biquad64::processSample(double x, uint32_t ch) {
    if (!active_ || ch >= z1_.size()) return x;
    const double s = coeffSlew_;
    if (s > 0.0 && (std::abs(b0_ - tb0_) > 1e-9 || std::abs(b1_ - tb1_) > 1e-9
                    || std::abs(b2_ - tb2_) > 1e-9 || std::abs(a1_ - ta1_) > 1e-9
                    || std::abs(a2_ - ta2_) > 1e-9)) {
        const double k = 1.0 - s;
        b0_ += (tb0_ - b0_) * k;
        b1_ += (tb1_ - b1_) * k;
        b2_ += (tb2_ - b2_) * k;
        a1_ += (ta1_ - a1_) * k;
        a2_ += (ta2_ - a2_) * k;
    }
    double z1 = z1_[ch];
    double z2 = z2_[ch];
    const double y = b0_ * x + z1;
    z1 = b1_ * x - a1_ * y + z2;
    z2 = b2_ * x - a2_ * y;
    if (std::abs(z1) < kDenormal) z1 = 0.0;
    if (std::abs(z2) < kDenormal) z2 = 0.0;
    z1_[ch] = z1;
    z2_[ch] = z2;
    return y;
}

void Biquad64::process(double* interleaved, size_t frames, uint32_t channels) {
    if (!active_ || frames == 0 || channels == 0) return;
    if (z1_.size() != channels) setChannels(channels);

    const bool slewing = (coeffSlew_ > 0.0)
        && (std::abs(b0_ - tb0_) > 1e-9 || std::abs(b1_ - tb1_) > 1e-9
            || std::abs(b2_ - tb2_) > 1e-9 || std::abs(a1_ - ta1_) > 1e-9
            || std::abs(a2_ - ta2_) > 1e-9);

    if (!slewing) {
        b0_ = tb0_; b1_ = tb1_; b2_ = tb2_;
        a1_ = ta1_; a2_ = ta2_;
        const double b0 = b0_, b1 = b1_, b2 = b2_;
        const double a1 = a1_, a2 = a2_;
        for (uint32_t ch = 0; ch < channels; ++ch) {
            double z1 = z1_[ch];
            double z2 = z2_[ch];
            for (size_t i = 0; i < frames; ++i) {
                double& s = interleaved[i * channels + ch];
                const double x = s;
                const double y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                s = y;
            }
            if (std::abs(z1) < kDenormal) z1 = 0.0;
            if (std::abs(z2) < kDenormal) z2 = 0.0;
            z1_[ch] = z1;
            z2_[ch] = z2;
        }
        return;
    }

    const double k = 1.0 - coeffSlew_;
    double b0 = b0_, b1 = b1_, b2 = b2_, a1 = a1_, a2 = a2_;
    for (size_t i = 0; i < frames; ++i) {
        b0 += (tb0_ - b0) * k;
        b1 += (tb1_ - b1) * k;
        b2 += (tb2_ - b2) * k;
        a1 += (ta1_ - a1) * k;
        a2 += (ta2_ - a2) * k;
        for (uint32_t ch = 0; ch < channels; ++ch) {
            double& s = interleaved[i * channels + ch];
            const double x = s;
            double z1 = z1_[ch];
            double z2 = z2_[ch];
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            z1_[ch] = z1;
            z2_[ch] = z2;
            s = y;
        }
    }
    b0_ = b0; b1_ = b1; b2_ = b2; a1_ = a1; a2_ = a2;
    if (std::abs(b0_ - tb0_) < 1e-8 && std::abs(b1_ - tb1_) < 1e-8
        && std::abs(b2_ - tb2_) < 1e-8 && std::abs(a1_ - ta1_) < 1e-8
        && std::abs(a2_ - ta2_) < 1e-8) {
        b0_ = tb0_; b1_ = tb1_; b2_ = tb2_; a1_ = ta1_; a2_ = ta2_;
        if (std::abs(tb0_ - 1.0) < 1e-9 && std::abs(tb1_) < 1e-9 && std::abs(tb2_) < 1e-9
            && std::abs(ta1_) < 1e-9 && std::abs(ta2_) < 1e-9) {
            active_ = false;
        }
    }
    for (uint32_t ch = 0; ch < channels; ++ch) {
        if (std::abs(z1_[ch]) < kDenormal) z1_[ch] = 0.0;
        if (std::abs(z2_[ch]) < kDenormal) z2_[ch] = 0.0;
    }
}

void Biquad64::processSingleChannel(double* interleaved, size_t frames,
                                    uint32_t channels, uint32_t targetCh) {
    if (!active_ || frames == 0 || targetCh >= channels) return;
    if (z1_.size() != channels) setChannels(channels);

    const bool slewing = (coeffSlew_ > 0.0)
        && (std::abs(b0_ - tb0_) > 1e-9 || std::abs(b1_ - tb1_) > 1e-9
            || std::abs(b2_ - tb2_) > 1e-9 || std::abs(a1_ - ta1_) > 1e-9
            || std::abs(a2_ - ta2_) > 1e-9);
    const double k = slewing ? (1.0 - coeffSlew_) : 0.0;
    double b0 = b0_, b1 = b1_, b2 = b2_, a1 = a1_, a2 = a2_;
    double z1 = z1_[targetCh];
    double z2 = z2_[targetCh];
    for (size_t i = 0; i < frames; ++i) {
        if (slewing) {
            b0 += (tb0_ - b0) * k;
            b1 += (tb1_ - b1) * k;
            b2 += (tb2_ - b2) * k;
            a1 += (ta1_ - a1) * k;
            a2 += (ta2_ - a2) * k;
        }
        double& s = interleaved[i * channels + targetCh];
        const double x = s;
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        s = y;
    }
    b0_ = b0; b1_ = b1; b2_ = b2; a1_ = a1; a2_ = a2;
    if (slewing && std::abs(b0_ - tb0_) < 1e-8 && std::abs(b1_ - tb1_) < 1e-8
        && std::abs(b2_ - tb2_) < 1e-8 && std::abs(a1_ - ta1_) < 1e-8
        && std::abs(a2_ - ta2_) < 1e-8) {
        b0_ = tb0_; b1_ = tb1_; b2_ = tb2_; a1_ = ta1_; a2_ = ta2_;
    }
    if (std::abs(z1) < kDenormal) z1 = 0.0;
    if (std::abs(z2) < kDenormal) z2 = 0.0;
    z1_[targetCh] = z1;
    z2_[targetCh] = z2;
}

std::complex<double> Biquad64::complexResponse(double freqHz, double sampleRate) const {
    if (sampleRate <= 0.0) return {1.0, 0.0};
    if (!active_ && std::abs(tb0_ - 1.0) < 1e-9) return {1.0, 0.0};
    const double w = 2.0 * kPi * freqHz / sampleRate;
    const std::complex<double> z1 = std::polar(1.0, -w);
    const std::complex<double> z2 = std::polar(1.0, -2.0 * w);
    const std::complex<double> num = tb0_ + tb1_ * z1 + tb2_ * z2;
    const std::complex<double> den = 1.0 + ta1_ * z1 + ta2_ * z2;
    return num / den;
}

double Biquad64::magnitudeDb(double freqHz, double sampleRate) const {
    const double mag = std::abs(complexResponse(freqHz, sampleRate));
    return 20.0 * std::log10(std::max(mag, 1e-12));
}

double Biquad64::phaseRad(double freqHz, double sampleRate) const {
    return std::arg(complexResponse(freqHz, sampleRate));
}

void Biquad64::makeButterworth4th(bool highPass, double cutoffHz, double sampleRate,
                                  Biquad64& stage1, Biquad64& stage2) {
    // 4th-order Butterworth Q factors: 1/(2*cos(pi/8)) and 1/(2*cos(3*pi/8))
    constexpr double q1 = 0.541196100146197;
    constexpr double q2 = 1.3065629648763766;
    const FilterType type = highPass ? FilterType::HighPass : FilterType::LowPass;
    stage1.configure(type, cutoffHz, 0.0, q1, sampleRate);
    stage2.configure(type, cutoffHz, 0.0, q2, sampleRate);
}

} // namespace harmonious
