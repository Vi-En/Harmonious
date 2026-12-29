#include "harmonious/dsp/CalibrationMath.h"
#include "harmonious/dsp/ParametricEq.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace harmonious {

namespace {
constexpr double kPi = 3.14159265358979323846;

double biquadMagSq(double omega, double b0, double b1, double b2, double a1, double a2) {
    const std::complex<double> z1(std::cos(-omega), std::sin(-omega));
    const std::complex<double> z2 = z1 * z1;
    const std::complex<double> num = b0 + b1 * z1 + b2 * z2;
    const std::complex<double> den = 1.0 + a1 * z1 + a2 * z2;
    const double denNorm = std::norm(den);
    return denNorm > 1e-18 ? (std::norm(num) / denNorm) : 0.0;
}

ParametricEqConfig withoutPreamp(const ParametricEqConfig& eq) {
    ParametricEqConfig c = eq;
    c.enabled = true;
    c.graphicMode = false;
    c.preampDb = 0.0;
    return c;
}
} // namespace

double CalibrationMath::kWeightingPower(double freqHz) {
    const double f = std::clamp(freqHz, 1.0, 23999.0);
    const double w = 2.0 * kPi * f / 48000.0;
    // ITU-R BS.1770-4 Stage 1: acoustic head high-shelf pre-filter (+4 dB @ ~1681.97 Hz)
    const double p1 = biquadMagSq(w,
        1.53512485958697, -2.69169618940638, 1.19839281085285,
        -1.69065929318241, 0.73248077421585);
    // ITU-R BS.1770-4 Stage 2: Revised Low-frequency B-weighting (RLB) high-pass (~38.135 Hz)
    const double p2 = biquadMagSq(w,
        1.0, -2.0, 1.0,
        -1.99004745483398, 0.99007225036621);
    return p1 * p2;
}

double CalibrationMath::computeKWeightedLoudnessDeltaDb(const ParametricEqConfig& eq, uint32_t sampleRate) {
    if (sampleRate == 0) sampleRate = 48000;
    ParametricEq filter;
    filter.configure(withoutPreamp(eq), sampleRate, 2);

    constexpr int kPoints = 64;
    constexpr double fMin = 20.0;
    const double fMax = std::min(18000.0, static_cast<double>(sampleRate) * 0.45);
    double sumW = 0.0;
    double sumWeighted = 0.0;
    for (int i = 0; i < kPoints; ++i) {
        const double t = static_cast<double>(i) / (kPoints - 1);
        const double f = fMin * std::pow(fMax / fMin, t);
        const double wk = kWeightingPower(f);
        const double hDb = filter.compositeMagnitudeDb(f, static_cast<double>(sampleRate));
        const double pEq = std::pow(10.0, hDb / 10.0);
        sumW += wk;
        sumWeighted += wk * pEq;
    }
    if (sumW <= 1e-18 || sumWeighted <= 1e-18) return 0.0;
    return 10.0 * std::log10(sumWeighted / sumW);
}

double CalibrationMath::computeCompositePeakDb(const ParametricEqConfig& eq, uint32_t sampleRate) {
    if (sampleRate == 0) sampleRate = 48000;
    ParametricEq filter;
    filter.configure(withoutPreamp(eq), sampleRate, 2);

    constexpr int kPoints = 96;
    constexpr double fMin = 20.0;
    const double fMax = std::min(20000.0, static_cast<double>(sampleRate) * 0.48);
    double peakDb = -120.0;
    for (int i = 0; i < kPoints; ++i) {
        const double t = static_cast<double>(i) / (kPoints - 1);
        const double f = fMin * std::pow(fMax / fMin, t);
        const double mag = filter.compositeMagnitudeDb(f, static_cast<double>(sampleRate));
        if (mag > peakDb) peakDb = mag;
    }
    return peakDb;
}

double CalibrationMath::computeSafeHeadroomPreampDb(const ParametricEqConfig& eq,
                                                    double marginDb,
                                                    uint32_t sampleRate) {
    const double peakDb = computeCompositePeakDb(eq, sampleRate);
    if (peakDb + marginDb <= 0.0) return 0.0;
    return -(peakDb + marginDb);
}

double CalibrationMath::computeSpectralTiltDbPerOct(const ParametricEqConfig& eq, uint32_t sampleRate) {
    if (sampleRate == 0) sampleRate = 48000;
    ParametricEq filter;
    filter.configure(withoutPreamp(eq), sampleRate, 2);

    constexpr int kPoints = 48;
    constexpr double fMin = 40.0;
    const double fMax = std::min(14000.0, static_cast<double>(sampleRate) * 0.45);
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    for (int i = 0; i < kPoints; ++i) {
        const double t = static_cast<double>(i) / (kPoints - 1);
        const double f = fMin * std::pow(fMax / fMin, t);
        const double x = std::log2(f);
        const double y = filter.compositeMagnitudeDb(f, static_cast<double>(sampleRate));
        sx += x;
        sy += y;
        sxx += x * x;
        sxy += x * y;
    }
    const double n = static_cast<double>(kPoints);
    const double denom = n * sxx - sx * sx;
    return std::abs(denom) > 1e-12 ? (n * sxy - sx * sy) / denom : 0.0;
}

CalibrationMetrics CalibrationMath::analyzeCurve(const ParametricEqConfig& eq,
                                                 double marginDb,
                                                 uint32_t sampleRate) {
    CalibrationMetrics m;
    if (sampleRate == 0) sampleRate = 48000;
    ParametricEq filter;
    filter.configure(withoutPreamp(eq), sampleRate, 2);

    constexpr int kPoints = 96;
    constexpr double fMin = 20.0;
    const double fMax = std::min(20000.0, static_cast<double>(sampleRate) * 0.48);
    double maxPos = 0.0;
    double minNeg = 0.0;
    for (int i = 0; i < kPoints; ++i) {
        const double t = static_cast<double>(i) / (kPoints - 1);
        const double f = fMin * std::pow(fMax / fMin, t);
        const double mag = filter.compositeMagnitudeDb(f, static_cast<double>(sampleRate));
        if (mag > maxPos) maxPos = mag;
        if (mag < minNeg) minNeg = mag;
    }
    m.peakBoostDb = maxPos;
    m.maxCutDb = minNeg;
    m.safePreampDb = (maxPos + marginDb > 0.0) ? -(maxPos + marginDb) : 0.0;
    m.spectralTiltDbPerOct = computeSpectralTiltDbPerOct(eq, sampleRate);
    m.kWeightedDeltaDb = computeKWeightedLoudnessDeltaDb(eq, sampleRate);
    return m;
}

std::vector<CalibrationTargetCurve> CalibrationMath::targetCurves() {
    return {
        {
            "flat",
            "Flat Studio Reference",
            "Neutral 0 dB acoustic target for studio monitoring and honest playback.",
            {}
        },
        {
            "harman_oe_2018",
            "Harman Over-Ear (2018)",
            "Warm sub-bass lift with smooth upper-mid presence and relaxed top air.",
            {
                {true, FilterType::LowShelf,   90.0,  3.5, 0.70, EqChannel::Stereo},
                {true, FilterType::Peaking,   220.0, -0.8, 1.00, EqChannel::Stereo},
                {true, FilterType::Peaking,  2800.0,  1.2, 1.20, EqChannel::Stereo},
                {true, FilterType::HighShelf,10000.0,-0.8, 0.70, EqChannel::Stereo}
            }
        },
        {
            "harman_ie_2019",
            "Harman In-Ear (2019)",
            "Deeper sub-bass shelf and focused pinna presence tuned for IEMs.",
            {
                {true, FilterType::LowShelf,   75.0,  4.5, 0.70, EqChannel::Stereo},
                {true, FilterType::Peaking,   280.0, -1.0, 1.10, EqChannel::Stereo},
                {true, FilterType::Peaking,  3200.0,  1.8, 1.30, EqChannel::Stereo},
                {true, FilterType::HighShelf,12000.0,-1.2, 0.70, EqChannel::Stereo}
            }
        },
        {
            "diffuse_field",
            "Diffuse Field (-0.8 dB/oct)",
            "Gentle downward tilt from lows to highs mimicking a treated listening room.",
            {
                {true, FilterType::LowShelf,  180.0,  2.2, 0.55, EqChannel::Stereo},
                {true, FilterType::HighShelf, 4500.0,-2.2, 0.55, EqChannel::Stereo}
            }
        },
        {
            "warm_broadcast",
            "Warm Broadcast",
            "Fuller low-mids and softened sibilance for relaxed long listening sessions.",
            {
                {true, FilterType::LowShelf,  110.0,  2.4, 0.70, EqChannel::Stereo},
                {true, FilterType::Peaking,   300.0,  1.2, 0.90, EqChannel::Stereo},
                {true, FilterType::Peaking,  4200.0, -1.5, 1.40, EqChannel::Stereo},
                {true, FilterType::HighShelf, 9500.0,-1.6, 0.70, EqChannel::Stereo}
            }
        }
    };
}

} // namespace harmonious
