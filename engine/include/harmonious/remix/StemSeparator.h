#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace harmonious {

struct StemSet {
    std::string vocalsPath;
    std::string drumsPath;
    std::string bassPath;
    std::string otherPath;

    bool complete() const;
    const std::string& pathForLane(int lane) const {
        switch (lane) {
        case 0:  return vocalsPath;
        case 1:  return drumsPath;
        case 2:  return bassPath;
        default: return otherPath;
        }
    }
};

// Non-destructive 4-stem separator loading ONNX Runtime dynamically via dlopen (zero compile-time link dep).
// Caches separated stems as lossless 24-bit FLAC inside cacheRoot/<track-hash>/.
class StemSeparator {
public:
    static std::string trackCacheHash(const std::string& trackPath);
    static StemSet cachedStemsForTrack(const std::string& trackPath, const std::string& cacheRoot);
    static int64_t cacheSizeBytes(const std::string& cacheRoot);
    static bool clearCache(const std::string& cacheRoot);
    static int64_t enforceCacheLimit(const std::string& cacheRoot, int64_t maxBytes);

    static bool moduleAvailable(const std::string& moduleDir);

    // Lossless 24-bit stereo FLAC encoder helper (reused by RemixEngine export & unit tests).
    static bool writeFlacStereo24(const std::string& outPath,
                                  const double* interleaved,
                                  size_t frames,
                                  uint32_t sampleRate,
                                  std::string* error = nullptr);

    // Lossless 24-bit stereo WAV encoder helper (reused by RemixEngine export).
    static bool writeWavStereo24(const std::string& outPath,
                                 const double* interleaved,
                                 size_t frames,
                                 uint32_t sampleRate,
                                 std::string* error = nullptr);

    // Runs htdemucs 4-stem ONNX inference with 25% overlap-add Hann chunking.
    // Original source file is strictly read-only and never modified.
    static bool separateTrack(const std::string& trackPath,
                              const std::string& moduleDir,
                              const std::string& cacheRoot,
                              int64_t maxCacheBytes,
                              StemSet& outStems,
                              const std::function<void(double progress01, const std::string& stage)>& progress,
                              std::atomic<bool>& cancel,
                              std::string* error = nullptr);
};

} // namespace harmonious
