#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace harmonious {

enum class SampleFormat {
    Unknown = 0,
    S16LE,
    S24_3LE,
    S24LE,
    S32LE,
    Float32,
    Float64,
    DsdU32BE,
    DsdU32LE
};

inline const char* sampleFormatName(SampleFormat fmt) {
    switch (fmt) {
    case SampleFormat::S16LE:    return "16-bit PCM";
    case SampleFormat::S24_3LE:  return "24-bit PCM (packed)";
    case SampleFormat::S24LE:    return "24-bit PCM (padded)";
    case SampleFormat::S32LE:    return "32-bit PCM";
    case SampleFormat::Float32:  return "32-bit Float";
    case SampleFormat::Float64:  return "64-bit Float";
    case SampleFormat::DsdU32BE: return "Native DSD (U32 BE)";
    case SampleFormat::DsdU32LE: return "Native DSD (U32 LE)";
    default:                     return "Unknown";
    }
}

inline const char* sampleFormatShortName(SampleFormat fmt) {
    switch (fmt) {
    case SampleFormat::S16LE:    return "S16LE";
    case SampleFormat::S24_3LE:  return "S24_3LE";
    case SampleFormat::S24LE:    return "S24LE";
    case SampleFormat::S32LE:    return "S32LE";
    case SampleFormat::Float32:  return "F32";
    case SampleFormat::Float64:  return "F64";
    case SampleFormat::DsdU32BE: return "DSD32BE";
    case SampleFormat::DsdU32LE: return "DSD32LE";
    default:                     return "?";
    }
}

inline uint32_t sampleFormatBitDepth(SampleFormat fmt) {
    switch (fmt) {
    case SampleFormat::S16LE:    return 16;
    case SampleFormat::S24_3LE:  return 24;
    case SampleFormat::S24LE:    return 24;
    case SampleFormat::S32LE:    return 32;
    case SampleFormat::Float32:  return 32;
    case SampleFormat::Float64:  return 64;
    case SampleFormat::DsdU32BE: return 1;
    case SampleFormat::DsdU32LE: return 1;
    default:                     return 0;
    }
}

inline size_t bytesPerSample(SampleFormat fmt) {
    switch (fmt) {
    case SampleFormat::S16LE:    return 2;
    case SampleFormat::S24_3LE:  return 3;
    case SampleFormat::S24LE:    return 4;
    case SampleFormat::S32LE:    return 4;
    case SampleFormat::Float32:  return 4;
    case SampleFormat::Float64:  return 8;
    case SampleFormat::DsdU32BE: return 4;
    case SampleFormat::DsdU32LE: return 4;
    default:                     return 0;
    }
}

inline std::string formatRateKhz(uint32_t rate) {
    if (rate == 0) return "0 kHz";
    char buf[32];
    if (rate % 1000 == 0) {
        std::snprintf(buf, sizeof(buf), "%u kHz", rate / 1000);
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f kHz", static_cast<double>(rate) / 1000.0);
    }
    return std::string(buf);
}

struct StreamFormat {
    uint32_t sampleRate = 0;
    uint32_t channels = 0;
    uint32_t bitsPerSample = 0;
    SampleFormat sampleFormat = SampleFormat::Unknown;
    std::string codecName;
    int64_t bitrate = 0;
    bool isDsd = false;
    uint32_t significantBits = 0; // Hardware msbits (e.g. 24 on 24-in-32 S32_LE UAC2 DACs); 0 -> bitsPerSample

    uint32_t effectiveBits() const {
        if (significantBits > 0) return significantBits;
        return bitsPerSample > 0 ? bitsPerSample : sampleFormatBitDepth(sampleFormat);
    }
    bool isValid() const { return sampleRate > 0 && channels > 0; }
    bool isHiRes() const { return sampleRate > 48000 || bitsPerSample > 16 || isDsd; }

    std::string summary() const {
        if (!isValid()) return "No stream";
        char buf[128];
        if (isDsd) {
            std::snprintf(buf, sizeof(buf), "DSD (%s) · %s · %uch",
                          codecName.empty() ? "DSD" : codecName.c_str(),
                          formatRateKhz(sampleRate).c_str(), channels);
        } else {
            uint32_t bits = bitsPerSample > 0 ? bitsPerSample : sampleFormatBitDepth(sampleFormat);
            std::snprintf(buf, sizeof(buf), "%s · %u-bit / %s · %uch",
                          codecName.empty() ? "PCM" : codecName.c_str(),
                          bits, formatRateKhz(sampleRate).c_str(), channels);
        }
        return std::string(buf);
    }
};

enum class SignalQuality {
    BitPerfect = 0,
    Enhanced64 = 1,
    Lossy = 2
};

struct SignalPathStage {
    std::string name;
    std::string detail;
    SignalQuality quality = SignalQuality::Enhanced64;
};

struct SignalPathSnapshot {
    StreamFormat source;
    StreamFormat output;
    bool bitPerfectActive = false;
    std::string outputBackend;
    std::string outputDevice;
    std::string dacModel;
    std::string dacChip;
    std::string mixerControlName;
    bool hardwareVolumeActive = false;
    double hardwareVolumeDb = 0.0;
    double latencyMs = 0.0;
    uint64_t xruns = 0;
    std::vector<SignalPathStage> stages;
};

} // namespace harmonious
