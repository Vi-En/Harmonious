#include "harmonious/remix/BpmKeyAnalyzer.h"
#include "harmonious/decode/AudioDecoder.h"
#include "harmonious/dsp/FftwMutex.h"
#include "harmonious/dsp/SoxrResampler64.h"

#include <fftw3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace harmonious {

namespace {
constexpr double kPi = 3.14159265358979323846;

// Krumhansl-Schmuckler major & minor key profiles (pitch classes C..B).
constexpr std::array<double, 12> kMajorProfile = {
    6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88
};
constexpr std::array<double, 12> kMinorProfile = {
    6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17
};

constexpr const char* kPitchNames[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};
constexpr const char* kCamelotMajor[12] = {
    "8B", "3B", "10B", "5B", "12B", "7B", "2B", "9B", "4B", "11B", "6B", "1B"
};
constexpr const char* kCamelotMinor[12] = {
    "5A", "12A", "7A", "2A", "9A", "4A", "11A", "6A", "1A", "8A", "3A", "10A"
};

double pearsonCorr(const std::array<double, 12>& a, const std::array<double, 12>& b, int shift) {
    double ma = 0.0, mb = 0.0;
    for (int i = 0; i < 12; ++i) {
        ma += a[i];
        mb += b[i];
    }
    ma /= 12.0;
    mb /= 12.0;
    double num = 0.0, da = 0.0, db = 0.0;
    for (int i = 0; i < 12; ++i) {
        const double xa = a[(i + shift) % 12] - ma;
        const double xb = b[i] - mb;
        num += xa * xb;
        da += xa * xa;
        db += xb * xb;
    }
    const double den = std::sqrt(da * db);
    return den > 1e-12 ? (num / den) : 0.0;
}
} // namespace

std::string BpmKeyAnalyzer::keyName(int keyIndex) {
    if (keyIndex < 0 || keyIndex >= 24) return "Unknown";
    if (keyIndex < 12) {
        return std::string(kPitchNames[keyIndex]) + " Major (" + kCamelotMajor[keyIndex] + ")";
    }
    const int pc = keyIndex - 12;
    return std::string(kPitchNames[pc]) + " Minor (" + kCamelotMinor[pc] + ")";
}

std::string BpmKeyAnalyzer::keyShortName(int keyIndex) {
    if (keyIndex < 0 || keyIndex >= 24) return "—";
    if (keyIndex < 12) {
        return std::string(kPitchNames[keyIndex]) + " (" + kCamelotMajor[keyIndex] + ")";
    }
    const int pc = keyIndex - 12;
    return std::string(kPitchNames[pc]) + "m (" + kCamelotMinor[pc] + ")";
}

int BpmKeyAnalyzer::semitonesBetween(int fromKey, int toKey) {
    if (fromKey < 0 || fromKey >= 24 || toKey < 0 || toKey >= 24) return 0;
    // Map Minor keys (12..23) to their relative Major pitch class (+3 semitones) so
    // relative Camelot pairs (e.g. C Major 8B and A Minor 8A) require 0 semitones shift!
    const int fromRelMajorPc = (fromKey < 12) ? fromKey : ((fromKey - 12 + 3) % 12);
    const int toRelMajorPc = (toKey < 12) ? toKey : ((toKey - 12 + 3) % 12);
    int diff = (toRelMajorPc - fromRelMajorPc + 12) % 12;
    if (diff > 6) diff -= 12;
    return diff;
}

TrackAnalysis BpmKeyAnalyzer::analyzeFile(const std::string& path, double startSec, double endSec) {
    AudioDecoder dec;
    if (!dec.open(path, nullptr, startSec, endSec)) return {};

    const uint32_t srcRate = dec.format().sampleRate;
    const uint32_t ch = dec.format().channels;
    if (srcRate == 0 || ch == 0) return {};

    constexpr uint32_t kTargetRate = 22050;
    constexpr size_t kMaxSrcSec = 120;
    const size_t maxSrcFrames = static_cast<size_t>(srcRate) * kMaxSrcSec;

    std::vector<double> monoSrc;
    monoSrc.reserve(std::min<size_t>(maxSrcFrames, static_cast<size_t>(dec.durationSeconds() * srcRate) + 1024));

    std::vector<double> chunk(4096 * ch);
    while (monoSrc.size() < maxSrcFrames) {
        const size_t toRead = std::min<size_t>(4096, maxSrcFrames - monoSrc.size());
        const size_t got = dec.readFrames(chunk.data(), toRead);
        if (got == 0) break;
        const double invCh = 1.0 / static_cast<double>(ch);
        for (size_t i = 0; i < got; ++i) {
            double s = 0.0;
            for (uint32_t c = 0; c < ch; ++c) s += chunk[i * ch + c];
            monoSrc.push_back(s * invCh);
        }
    }
    dec.close();

    if (monoSrc.size() < srcRate / 4) return {};

    if (srcRate == kTargetRate) {
        return analyzeMono(monoSrc.data(), monoSrc.size(), kTargetRate);
    }

    SoxrResampler64 rs;
    ResamplerConfig rcfg;
    rcfg.mode = ResamplerMode::FixedRate;
    rcfg.fixedTargetRate = kTargetRate;
    rcfg.quality = ResamplerQuality::High;
    if (!rs.configure(srcRate, kTargetRate, 1, rcfg)) {
        return analyzeMono(monoSrc.data(), monoSrc.size(), srcRate);
    }
    std::vector<double> mono22;
    mono22.reserve(static_cast<size_t>(static_cast<double>(monoSrc.size()) * kTargetRate / srcRate) + 64);
    rs.process(monoSrc.data(), monoSrc.size(), mono22);
    rs.flush(mono22);
    return analyzeMono(mono22.data(), mono22.size(), kTargetRate);
}

TrackAnalysis BpmKeyAnalyzer::analyzeMono(const double* samples, size_t numSamples, uint32_t sampleRate) {
    TrackAnalysis res;
    if (!samples || numSamples < 2048 || sampleRate == 0) return res;

    constexpr int kFftSize = 1024;
    constexpr int kHop = 256;
    constexpr int kBins = kFftSize / 2 + 1;

    std::vector<double> window(kFftSize);
    for (int i = 0; i < kFftSize; ++i) {
        window[i] = 0.5 * (1.0 - std::cos(2.0 * kPi * i / (kFftSize - 1)));
    }

    double* inBuf = nullptr;
    fftw_complex* outBuf = nullptr;
    fftw_plan plan = nullptr;
    {
        std::lock_guard<std::mutex> lk(fftwPlanMutex());
        inBuf = fftw_alloc_real(kFftSize);
        outBuf = fftw_alloc_complex(kBins);
        plan = fftw_plan_dft_r2c_1d(kFftSize, inBuf, outBuf, FFTW_ESTIMATE);
    }
    if (!inBuf || !outBuf || !plan) {
        std::lock_guard<std::mutex> lk(fftwPlanMutex());
        if (plan) fftw_destroy_plan(plan);
        if (inBuf) fftw_free(inBuf);
        if (outBuf) fftw_free(outBuf);
        return res;
    }

    std::vector<double> prevMag(kBins, 0.0);
    std::vector<double> onsetFlux;
    onsetFlux.reserve((numSamples / kHop) + 2);
    std::array<double, 12> chroma{};

    for (size_t pos = 0; pos + kFftSize <= numSamples; pos += kHop) {
        for (int i = 0; i < kFftSize; ++i) {
            inBuf[i] = samples[pos + i] * window[i];
        }
        fftw_execute(plan);

        double flux = 0.0;
        for (int k = 1; k < kBins; ++k) {
            const double re = outBuf[k][0];
            const double im = outBuf[k][1];
            const double mag = std::sqrt(re * re + im * im);
            const double diff = mag - prevMag[k];
            if (diff > 0.0) flux += diff;
            prevMag[k] = mag;

            // Accumulate chromagram energy between 65 Hz (C2) and 2100 Hz (C7)
            const double freq = (static_cast<double>(k) * sampleRate) / kFftSize;
            if (freq >= 65.0 && freq <= 2100.0 && mag > 1e-6) {
                const double midi = 69.0 + 12.0 * std::log2(freq / 440.0);
                int pc = static_cast<int>(std::llround(midi)) % 12;
                if (pc < 0) pc += 12;
                chroma[pc] += mag;
            }
        }
        onsetFlux.push_back(flux);
    }

    {
        std::lock_guard<std::mutex> lk(fftwPlanMutex());
        fftw_destroy_plan(plan);
        fftw_free(inBuf);
        fftw_free(outBuf);
    }

    // 1. Key estimation via Krumhansl-Schmuckler correlation
    double chromaSum = 0.0;
    for (double v : chroma) chromaSum += v;
    if (chromaSum > 1e-9) {
        double bestCorr = -2.0;
        int bestKey = -1;
        for (int shift = 0; shift < 12; ++shift) {
            const double cm = pearsonCorr(chroma, kMajorProfile, shift);
            if (cm > bestCorr) { bestCorr = cm; bestKey = shift; }
            const double cn = pearsonCorr(chroma, kMinorProfile, shift);
            if (cn > bestCorr) { bestCorr = cn; bestKey = 12 + shift; }
        }
        res.musicalKey = bestKey;
        res.confidence = std::clamp((bestCorr + 1.0) * 0.5, 0.0, 1.0);
    }

    // 2. BPM estimation via spectral-flux onset envelope autocorrelation (60..180 BPM)
    if (onsetFlux.size() > 32) {
        // Subtract local mean (adaptive half-wave rectification)
        const size_t n = onsetFlux.size();
        double meanFlux = 0.0;
        for (double v : onsetFlux) meanFlux += v;
        meanFlux /= static_cast<double>(n);
        for (double& v : onsetFlux) v = std::max(0.0, v - meanFlux * 0.85);

        // 3-tap smoothing prevents sharp impulse attenuation at fractional lags.
        std::vector<double> smoothed(n, 0.0);
        for (size_t i = 0; i < n; ++i) {
            const double prev = (i > 0) ? onsetFlux[i - 1] : onsetFlux[i];
            const double next = (i + 1 < n) ? onsetFlux[i + 1] : onsetFlux[i];
            smoothed[i] = 0.25 * prev + 0.5 * onsetFlux[i] + 0.25 * next;
        }
        onsetFlux.swap(smoothed);

        const double hopSec = static_cast<double>(kHop) / static_cast<double>(sampleRate);
        const double fps = 1.0 / hopSec;

        const int minLag = std::max(2, static_cast<int>(std::floor(fps * 60.0 / 180.0)));
        const int maxLag = std::min(static_cast<int>(n / 2), static_cast<int>(std::ceil(fps * 60.0 / 60.0)));

        constexpr int kMinBpm = 60;
        constexpr int kMaxBpm = 180;
        std::array<double, kMaxBpm - kMinBpm + 1> bpmScores{};
        bpmScores.fill(-1.0);
        double bestScore = -1.0;
        int bestIdx = 60;
        auto sampleFlux = [&](double idx) -> double {
            const size_t i0 = static_cast<size_t>(idx);
            if (i0 + 1 >= n) return 0.0;
            const double frac = idx - static_cast<double>(i0);
            return onsetFlux[i0] * (1.0 - frac) + onsetFlux[i0 + 1] * frac;
        };

        for (int bpmInt = kMinBpm; bpmInt <= kMaxBpm; ++bpmInt) {
            const double lagF = fps * 60.0 / static_cast<double>(bpmInt);
            if (lagF < static_cast<double>(minLag) || lagF > static_cast<double>(maxLag)) continue;
            const size_t maxStart = (static_cast<double>(n) > lagF + 2.0)
                ? static_cast<size_t>(std::floor(static_cast<double>(n) - lagF - 2.0)) : 0;
            if (maxStart == 0) continue;

            double sum = 0.0;
            for (size_t i = 0; i < maxStart; ++i) {
                const double f0 = onsetFlux[i];
                double prod = f0 * sampleFlux(static_cast<double>(i) + lagF);
                const double pos2 = static_cast<double>(i) + lagF * 2.0;
                if (pos2 + 1.0 < static_cast<double>(n)) {
                    prod += 0.35 * f0 * sampleFlux(pos2);
                }
                sum += prod;
            }
            const double prior = 0.75 + 0.25 * std::exp(-0.5 * std::pow(std::log2(bpmInt / 120.0) / 0.55, 2.0));
            const double score = (sum / static_cast<double>(maxStart)) * prior;
            bpmScores[bpmInt - kMinBpm] = score;
            if (score > bestScore) {
                bestScore = score;
                bestIdx = bpmInt - kMinBpm;
            }
        }

        // 3-point parabolic refinement for sub-BPM precision (±0.05 BPM)
        double refinedBpm = static_cast<double>(kMinBpm + bestIdx);
        if (bestIdx > 0 && bestIdx + 1 < static_cast<int>(bpmScores.size())
            && bpmScores[bestIdx - 1] >= 0.0 && bpmScores[bestIdx + 1] >= 0.0) {
            const double y0 = bpmScores[bestIdx - 1];
            const double y1 = bpmScores[bestIdx];
            const double y2 = bpmScores[bestIdx + 1];
            const double denom = (y0 - 2.0 * y1 + y2);
            if (std::abs(denom) > 1e-12) {
                const double delta = std::clamp(0.5 * (y0 - y2) / denom, -0.5, 0.5);
                refinedBpm += delta;
            }
        }
        // Extra fine local search around refinedBpm (±0.4 BPM in 0.05 steps)
        double fineBestScore = bestScore;
        double fineBestBpm = refinedBpm;
        const double searchLo = std::max(60.0, refinedBpm - 0.5);
        const double searchHi = std::min(180.0, refinedBpm + 0.5);
        for (double b = searchLo; b <= searchHi; b += 0.05) {
            const double lagF = fps * 60.0 / b;
            const size_t maxStart = (static_cast<double>(n) > lagF + 2.0)
                ? static_cast<size_t>(std::floor(static_cast<double>(n) - lagF - 2.0)) : 0;
            if (maxStart == 0) continue;
            double sum = 0.0;
            for (size_t i = 0; i < maxStart; ++i) {
                const double f0 = onsetFlux[i];
                double prod = f0 * sampleFlux(static_cast<double>(i) + lagF);
                const double pos2 = static_cast<double>(i) + lagF * 2.0;
                if (pos2 + 1.0 < static_cast<double>(n)) prod += 0.35 * f0 * sampleFlux(pos2);
                sum += prod;
            }
            const double prior = 0.75 + 0.25 * std::exp(-0.5 * std::pow(std::log2(b / 120.0) / 0.55, 2.0));
            const double score = (sum / static_cast<double>(maxStart)) * prior;
            if (score > fineBestScore) {
                fineBestScore = score;
                fineBestBpm = b;
            }
        }
        res.bpm = fineBestBpm;

        // Detect firstBeatSec (downbeat phase offset in [0, beatPeriodSec)) maximizing onset energy on the grid
        const double beatPeriodFrames = fps * 60.0 / fineBestBpm;
        if (beatPeriodFrames >= 2.0) {
            double bestPhaseEnergy = -1.0;
            double bestPhaseFrame = 0.0;
            const double step = 0.5;
            for (double p = 0.0; p < beatPeriodFrames; p += step) {
                double energy = 0.0;
                int hits = 0;
                for (double pos = p; pos + 1.0 < static_cast<double>(n); pos += beatPeriodFrames) {
                    energy += sampleFlux(pos);
                    ++hits;
                }
                if (hits > 0) energy /= static_cast<double>(hits);
                if (energy > bestPhaseEnergy) {
                    bestPhaseEnergy = energy;
                    bestPhaseFrame = p;
                }
            }
            res.firstBeatSec = bestPhaseFrame * hopSec;
        }
    }

    return res;
}

} // namespace harmonious
