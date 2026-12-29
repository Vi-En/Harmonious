#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace harmonious {

inline constexpr size_t kSpectrumBins = 96;
inline constexpr size_t kScopeSamples = 256;

struct MeterSnapshot {
    float peakDb[2] = {-120.0f, -120.0f};
    float peakHoldDb[2] = {-120.0f, -120.0f};
    float rmsDb[2] = {-120.0f, -120.0f};
    bool clipped[2] = {false, false};
    uint64_t clipCount[2] = {0, 0};
    std::array<float, kSpectrumBins> spectrumDb{};
    std::array<float, kScopeSamples> scopeL{};
    std::array<float, kScopeSamples> scopeR{};
    float stereoCorrelation = 0.0f; // -1.0 (out of phase) .. +1.0 (mono)
    float compGrDb = 0.0f;
    float limiterGrDb = 0.0f;
    float agcGainDb = 0.0f;
    // Live EBU R128 / ITU-R BS.1770-4 loudness metrics (computed lock-free off audio thread)
    float lufsMomentary = -70.0f;
    float lufsShortTerm = -70.0f;
    float lufsIntegrated = -70.0f;
    float lufsRange = 0.0f;
    float truePeakDbtp = -120.0f;
    uint32_t sampleRate = 48000;

    MeterSnapshot() {
        spectrumDb.fill(-120.0f);
        scopeL.fill(0.0f);
        scopeR.fill(0.0f);
    }
};

} // namespace harmonious
