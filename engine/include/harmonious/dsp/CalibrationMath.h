#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <cstdint>
#include <string>
#include <vector>

namespace harmonious {

struct CalibrationTargetCurve {
    std::string id;
    std::string name;
    std::string description;
    std::vector<EqBandConfig> bands;
};

struct CalibrationMetrics {
    double peakBoostDb = 0.0;
    double maxCutDb = 0.0;
    double safePreampDb = 0.0;
    double spectralTiltDbPerOct = 0.0;
    double kWeightedDeltaDb = 0.0;
};

// Pure acoustic/analytical math helpers for personalized EQ calibration.
class CalibrationMath {
public:
    // Exact ITU-R BS.1770 K-weighting filter power |W_K(f)|^2 (48 kHz coefficients).
    // Stage 1: +4 dB high-shelf pre-filter (~1681.97 Hz, Q=0.707175).
    // Stage 2: RLB high-pass (~38.135 Hz, Q=0.500327).
    static double kWeightingPower(double freqHz);

    // Perceptual K-weighted loudness shift (dB) introduced by `eq` relative to flat.
    // Integrates W_K(f) * 10^(H(f)/10) across 64 log-spaced points (20 Hz .. 18 kHz).
    static double computeKWeightedLoudnessDeltaDb(const ParametricEqConfig& eq, uint32_t sampleRate = 48000);

    // Composite peak magnitude (dB) of `eq` (excluding preamp) across 96 log points (20 Hz .. 20 kHz).
    static double computeCompositePeakDb(const ParametricEqConfig& eq, uint32_t sampleRate = 48000);

    // Returns negative preamp (dB) keeping composite peak <= -marginDb (0.0 if peak <= -marginDb).
    static double computeSafeHeadroomPreampDb(const ParametricEqConfig& eq,
                                              double marginDb = 0.5,
                                              uint32_t sampleRate = 48000);

    // Ordinary least-squares spectral tilt slope (dB/octave) across 40 Hz .. 14 kHz.
    static double computeSpectralTiltDbPerOct(const ParametricEqConfig& eq, uint32_t sampleRate = 48000);

    // Computes all summary telemetry metrics in one call.
    static CalibrationMetrics analyzeCurve(const ParametricEqConfig& eq,
                                           double marginDb = 0.5,
                                           uint32_t sampleRate = 48000);

    // Five reference target curves with real parametric EQ bands.
    static std::vector<CalibrationTargetCurve> targetCurves();
};

} // namespace harmonious
