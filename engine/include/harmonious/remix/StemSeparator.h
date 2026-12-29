#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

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

struct SeparationOptions {
    bool useDiscreteGpu = false;  // Try CUDA, then ROCm; auto-fallback to CPU cleanly
    int shifts = 0;               // 0 = Standard (1x), 1 = HQ (2x shifts), 2 = Ultra (3x shifts)
    double overlap = 0.25;        // Clamped [0.10, 0.50]
    double transitionPower = 1.0; // Demucs power-triangular overlap-add window exponent
};

struct GpuInfo {
    bool available = false;
    bool hasCudaDevice = false;
    bool hasRocmDevice = false;
    std::string vendor;           // "NVIDIA", "AMD", or ""
    std::string name;             // e.g. "NVIDIA Discrete GPU (CUDA)"
};

// Non-destructive 4-stem separator loading ONNX Runtime dynamically via dlopen (zero compile-time link dep).
// Supports Demucs zero-mean/unit-std normalization, reflection padding + triangular overlap-add,
// optional multi-shift averaging, CUDA/ROCm EP with CPU fallback, warm session caching,
// atomic cache writes, 4-stem & 6-stem fold-down, and dual-input waveform+STFT models.
class StemSeparator {
public:
    static std::string trackCacheHash(const std::string& trackPath);
    static StemSet cachedStemsForTrack(const std::string& trackPath, const std::string& cacheRoot);
    static int64_t cacheSizeBytes(const std::string& cacheRoot);
    static bool clearCache(const std::string& cacheRoot);
    static int64_t enforceCacheLimit(const std::string& cacheRoot, int64_t maxBytes);

    static bool moduleAvailable(const std::string& moduleDir);
    static bool moduleHasCudaEp(const std::string& moduleDir);
    static GpuInfo detectDiscreteGpu();
    static std::string activeExecutionProvider();
    static std::string lastGpuFallbackReason();
    static void releaseSessionCache();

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

    // Pure, deterministic helper executing Demucs zero-mean/unit-std normalization,
    // reflection padding, power-triangular overlap-add, optional multi-shift averaging,
    // and 6-stem -> 4-stem fold-down via a caller-supplied chunk runner:
    // chunkFn(inPlanar2xSeg, segLen, outPlanarSx2xSeg, numStems, chunkIdx, totalChunks) -> bool
    static bool runNormalizedOverlapAdd(
        const std::vector<double>& stereoInterleaved,
        size_t segLen,
        size_t numStems,
        const SeparationOptions& opts,
        const std::function<bool(const float*, size_t, float*, size_t, size_t, size_t)>& chunkFn,
        std::array<std::vector<double>, 4>& outFourStems,
        std::atomic<bool>& cancel,
        std::string* error = nullptr);

    // Runs htdemucs ONNX inference with full options.
    // Original source file is strictly read-only and never modified.
    static bool separateTrack(const std::string& trackPath,
                              const std::string& moduleDir,
                              const std::string& cacheRoot,
                              int64_t maxCacheBytes,
                              const SeparationOptions& opts,
                              StemSet& outStems,
                              const std::function<void(double progress01, const std::string& stage)>& progress,
                              std::atomic<bool>& cancel,
                              std::string* error = nullptr);

    // Runs htdemucs ONNX inference on ONLY [startSec, startSec + durationSec] for fast Playlist Auto-Mix.
    // Reuses outDir immediately if all 4 stems already exist. Source file is strictly read-only.
    static bool separateSegment(const std::string& trackPath,
                                double startSec,
                                double durationSec,
                                const std::string& moduleDir,
                                const std::string& outDir,
                                const SeparationOptions& opts,
                                StemSet& outStems,
                                std::atomic<bool>& cancel,
                                std::string* error = nullptr);

    // Backward-compatible overload using default SeparationOptions{}.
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
