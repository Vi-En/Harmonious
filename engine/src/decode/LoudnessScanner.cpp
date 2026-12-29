#include "harmonious/decode/LoudnessScanner.h"
#include "harmonious/decode/AudioDecoder.h"

#include <ebur128.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace harmonious {

namespace {

struct DrAccumulator {
    uint32_t channels = 2;
    size_t blockFrames = 144000; // 3 sec default
    size_t curFrames = 0;
    std::vector<double> sumSq;
    std::vector<double> peak1;
    std::vector<double> peak2;
    std::vector<std::vector<double>> blockRms;
    std::vector<double> maxPeak1;
    std::vector<double> maxPeak2;

    void init(uint32_t ch, uint32_t sampleRate) {
        channels = ch > 0 ? ch : 2;
        blockFrames = std::max<size_t>(1, static_cast<size_t>(sampleRate) * 3);
        curFrames = 0;
        sumSq.assign(channels, 0.0);
        peak1.assign(channels, 0.0);
        peak2.assign(channels, 0.0);
        blockRms.assign(channels, {});
        maxPeak1.assign(channels, 0.0);
        maxPeak2.assign(channels, 0.0);
    }

    void push(const double* data, size_t frames) {
        for (size_t i = 0; i < frames; ++i) {
            for (uint32_t c = 0; c < channels; ++c) {
                const double s = data[i * channels + c];
                const double a = std::abs(s);
                sumSq[c] += s * s;
                if (a > peak1[c]) {
                    peak2[c] = peak1[c];
                    peak1[c] = a;
                } else if (a > peak2[c]) {
                    peak2[c] = a;
                }
            }
            if (++curFrames >= blockFrames) {
                flushBlock();
            }
        }
    }

    void flushBlock() {
        if (curFrames == 0) return;
        for (uint32_t c = 0; c < channels; ++c) {
            const double rms = std::sqrt(2.0 * sumSq[c] / static_cast<double>(curFrames));
            blockRms[c].push_back(rms);
            if (peak1[c] > maxPeak1[c]) {
                maxPeak2[c] = std::max(maxPeak1[c], peak2[c]);
                maxPeak1[c] = peak1[c];
            } else if (peak1[c] > maxPeak2[c]) {
                maxPeak2[c] = peak1[c];
            }
            sumSq[c] = 0.0;
            peak1[c] = 0.0;
            peak2[c] = 0.0;
        }
        curFrames = 0;
    }

    double finalize() {
        flushBlock();
        double drSum = 0.0;
        uint32_t validCh = 0;
        for (uint32_t c = 0; c < channels; ++c) {
            auto& rms = blockRms[c];
            if (rms.empty()) continue;
            std::sort(rms.begin(), rms.end(), std::greater<double>());
            const size_t topN = std::max<size_t>(1, rms.size() / 5); // top 20% loudest blocks
            double sqSum = 0.0;
            for (size_t i = 0; i < topN; ++i) sqSum += rms[i] * rms[i];
            const double top20Rms = std::sqrt(sqSum / static_cast<double>(topN));
            const double pk = maxPeak2[c] > 0.0 ? maxPeak2[c] : maxPeak1[c];
            if (pk > 1e-9 && top20Rms > 1e-9) {
                const double dr = 20.0 * std::log10(pk / top20Rms);
                drSum += std::max(0.0, dr);
                ++validCh;
            }
        }
        return validCh > 0 ? (drSum / static_cast<double>(validCh)) : 0.0;
    }
};

} // namespace

LoudnessResult LoudnessScanner::scanFile(const std::string& path, double targetLufs,
                                         double startSec, double endSec) {
    LoudnessResult res;
    AudioDecoder dec;
    if (!dec.open(path, &res.error, startSec, endSec)) {
        return res;
    }

    const auto fmt = dec.format();
    if (!fmt.isValid()) {
        res.error = "Invalid audio format.";
        return res;
    }

    ebur128_state* st = ebur128_init(
        fmt.channels,
        fmt.sampleRate,
        EBUR128_MODE_I | EBUR128_MODE_LRA | EBUR128_MODE_TRUE_PEAK);
    if (!st) {
        res.error = "Failed to initialize libebur128 state.";
        return res;
    }

    DrAccumulator dr;
    dr.init(fmt.channels, fmt.sampleRate);

    constexpr size_t kBlockFrames = 4096;
    std::vector<double> buf(kBlockFrames * fmt.channels);
    for (;;) {
        const size_t n = dec.readFrames(buf.data(), kBlockFrames);
        if (n == 0) break;
        ebur128_add_frames_double(st, buf.data(), n);
        dr.push(buf.data(), n);
    }

    double integrated = -70.0;
    double lra = 0.0;
    ebur128_loudness_global(st, &integrated);
    ebur128_loudness_range(st, &lra);

    double maxPeak = 0.0;
    for (uint32_t ch = 0; ch < fmt.channels; ++ch) {
        double p = 0.0;
        if (ebur128_true_peak(st, ch, &p) == EBUR128_SUCCESS) {
            maxPeak = std::max(maxPeak, p);
        }
    }

    ebur128_destroy(&st);

    res.ok = std::isfinite(integrated) && integrated > -70.0;
    if (!res.ok) integrated = -70.0;
    res.integratedLufs = integrated;
    res.loudnessRangeLu = std::isfinite(lra) ? lra : 0.0;
    res.truePeakLinear = maxPeak;
    res.truePeakDbtp = 20.0 * std::log10(std::max(maxPeak, 1e-12));
    res.replayGainDb = res.ok ? (targetLufs - integrated) : 0.0;
    res.dynamicRangeDb = dr.finalize();
    return res;
}

LoudnessResult LoudnessScanner::scanAlbum(const std::vector<std::string>& paths, double targetLufs) {
    std::vector<AlbumTrackSpec> specs;
    specs.reserve(paths.size());
    for (const auto& p : paths) specs.push_back({p, 0.0, 0.0});
    return scanAlbumSegments(specs, targetLufs);
}

LoudnessResult LoudnessScanner::scanAlbumSegments(const std::vector<AlbumTrackSpec>& tracks, double targetLufs) {
    LoudnessResult res;
    if (tracks.empty()) {
        res.error = "Empty album track list.";
        return res;
    }

    std::vector<ebur128_state*> states;
    states.reserve(tracks.size());
    double maxPeak = 0.0;
    double drSum = 0.0;
    int drCount = 0;

    for (const auto& t : tracks) {
        AudioDecoder dec;
        if (!dec.open(t.path, nullptr, t.startSec, t.endSec)) continue;
        const auto fmt = dec.format();
        if (!fmt.isValid()) continue;

        ebur128_state* st = ebur128_init(
            fmt.channels, fmt.sampleRate,
            EBUR128_MODE_I | EBUR128_MODE_LRA | EBUR128_MODE_TRUE_PEAK);
        if (!st) continue;

        DrAccumulator dr;
        dr.init(fmt.channels, fmt.sampleRate);

        constexpr size_t kBlockFrames = 4096;
        std::vector<double> buf(kBlockFrames * fmt.channels);
        for (;;) {
            const size_t n = dec.readFrames(buf.data(), kBlockFrames);
            if (n == 0) break;
            ebur128_add_frames_double(st, buf.data(), n);
            dr.push(buf.data(), n);
        }

        for (uint32_t ch = 0; ch < fmt.channels; ++ch) {
            double p = 0.0;
            if (ebur128_true_peak(st, ch, &p) == EBUR128_SUCCESS) {
                maxPeak = std::max(maxPeak, p);
            }
        }
        drSum += dr.finalize();
        ++drCount;
        states.push_back(st);
    }

    if (states.empty()) {
        res.error = "No tracks could be decoded for album loudness scan.";
        return res;
    }

    double integrated = -70.0;
    double lra = 0.0;
    ebur128_loudness_global_multiple(states.data(), states.size(), &integrated);
    ebur128_loudness_range_multiple(states.data(), states.size(), &lra);

    for (auto* st : states) {
        ebur128_destroy(&st);
    }

    res.ok = std::isfinite(integrated) && integrated > -70.0;
    res.integratedLufs = res.ok ? integrated : -70.0;
    res.loudnessRangeLu = std::isfinite(lra) ? lra : 0.0;
    res.truePeakLinear = maxPeak;
    res.truePeakDbtp = 20.0 * std::log10(std::max(maxPeak, 1e-12));
    res.replayGainDb = res.ok ? (targetLufs - integrated) : 0.0;
    res.dynamicRangeDb = drCount > 0 ? (drSum / static_cast<double>(drCount)) : 0.0;
    return res;
}

} // namespace harmonious
