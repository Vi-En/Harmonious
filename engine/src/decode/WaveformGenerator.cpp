#include "harmonious/decode/WaveformGenerator.h"
#include "harmonious/decode/AudioDecoder.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace harmonious {

WaveformData WaveformGenerator::generate(const std::string& path,
                                         double startSec,
                                         double endSec,
                                         size_t numBuckets) {
    WaveformData out;
    if (numBuckets == 0) return out;

    AudioDecoder dec;
    if (!dec.open(path, nullptr, startSec, endSec)) return out;

    const auto fmt = dec.format();
    if (!fmt.isValid()) return out;

    const double dur = dec.durationSeconds();
    const uint64_t estTotalFrames = dur > 0.0
        ? std::max<uint64_t>(numBuckets, static_cast<uint64_t>(dur * fmt.sampleRate))
        : 0;

    std::vector<double> bPeak(numBuckets, 0.0);
    std::vector<double> bSumSq(numBuckets, 0.0);
    std::vector<uint64_t> bCount(numBuckets, 0);

    constexpr size_t kChunk = 4096;
    std::vector<double> buf(kChunk * fmt.channels);
    uint64_t cursor = 0;

    for (;;) {
        const size_t n = dec.readFrames(buf.data(), kChunk);
        if (n == 0) break;

        for (size_t i = 0; i < n; ++i) {
            size_t bucket = 0;
            if (estTotalFrames > 0) {
                bucket = std::min(numBuckets - 1,
                                  static_cast<size_t>(((cursor + i) * numBuckets) / estTotalFrames));
            } else {
                bucket = (cursor + i) % numBuckets;
            }
            double peak = 0.0;
            double monoSq = 0.0;
            for (uint32_t c = 0; c < fmt.channels; ++c) {
                const double s = buf[i * fmt.channels + c];
                peak = std::max(peak, std::abs(s));
                monoSq += s * s;
            }
            monoSq /= static_cast<double>(fmt.channels);
            if (peak > bPeak[bucket]) bPeak[bucket] = peak;
            bSumSq[bucket] += monoSq;
            bCount[bucket]++;
        }
        cursor += n;
    }

    out.peaks.resize(numBuckets, 0);
    out.rms.resize(numBuckets, 0);
    for (size_t i = 0; i < numBuckets; ++i) {
        const double pk = std::clamp(bPeak[i], 0.0, 1.0);
        const double rm = (bCount[i] > 0)
            ? std::clamp(std::sqrt(bSumSq[i] / static_cast<double>(bCount[i])), 0.0, 1.0)
            : 0.0;
        out.peaks[i] = static_cast<uint8_t>(std::lround(pk * 255.0));
        out.rms[i] = static_cast<uint8_t>(std::lround(rm * 255.0));
    }
    return out;
}

} // namespace harmonious
