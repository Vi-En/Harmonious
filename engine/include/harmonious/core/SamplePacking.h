#pragma once

#include "harmonious/core/AudioFormat.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace harmonious::packing {

inline constexpr double kScale16 = 32768.0;       // 2^15
inline constexpr double kScale24 = 8388608.0;     // 2^23
inline constexpr double kScale32 = 2147483648.0;  // 2^31

inline constexpr int64_t kMin16 = -32768;
inline constexpr int64_t kMax16 = 32767;
inline constexpr int64_t kMin24 = -8388608;
inline constexpr int64_t kMax24 = 8388607;
inline constexpr int64_t kMin32 = -2147483648LL;
inline constexpr int64_t kMax32 = 2147483647LL;

inline double unpackS16(int16_t s) {
    return static_cast<double>(s) / kScale16;
}

inline int16_t packS16(double x) {
    const int64_t q = std::clamp<int64_t>(std::llround(x * kScale16), kMin16, kMax16);
    return static_cast<int16_t>(q);
}

inline double unpackS24(int32_t s) {
    return static_cast<double>(s) / kScale24;
}

inline int32_t packS24(double x) {
    const int64_t q = std::clamp<int64_t>(std::llround(x * kScale24), kMin24, kMax24);
    return static_cast<int32_t>(q);
}

inline double unpackS24_3LE(const uint8_t* p) {
    int32_t v = static_cast<int32_t>(p[0])
              | (static_cast<int32_t>(p[1]) << 8)
              | (static_cast<int32_t>(p[2]) << 16);
    if (v & 0x00800000) v |= static_cast<int32_t>(0xFF000000u);
    return static_cast<double>(v) / kScale24;
}

inline void packS24_3LE(int32_t q, uint8_t* p) {
    q = std::clamp<int32_t>(q, static_cast<int32_t>(kMin24), static_cast<int32_t>(kMax24));
    p[0] = static_cast<uint8_t>(q & 0xFF);
    p[1] = static_cast<uint8_t>((q >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((q >> 16) & 0xFF);
}

inline double unpackS32(int32_t s) {
    return static_cast<double>(s) / kScale32;
}

inline int32_t packS32(double x) {
    const int64_t q = std::clamp<int64_t>(std::llround(x * kScale32), kMin32, kMax32);
    return static_cast<int32_t>(q);
}

inline void unpackBufferToDouble(const void* src, double* dst, size_t samples, SampleFormat fmt) {
    switch (fmt) {
    case SampleFormat::S16LE: {
        const auto* p = static_cast<const int16_t*>(src);
        for (size_t i = 0; i < samples; ++i) dst[i] = unpackS16(p[i]);
        break;
    }
    case SampleFormat::S24_3LE: {
        const auto* p = static_cast<const uint8_t*>(src);
        for (size_t i = 0; i < samples; ++i) dst[i] = unpackS24_3LE(p + i * 3);
        break;
    }
    case SampleFormat::S24LE: {
        const auto* p = static_cast<const int32_t*>(src);
        for (size_t i = 0; i < samples; ++i) {
            int32_t v = p[i] & 0x00FFFFFF;
            if (v & 0x00800000) v |= static_cast<int32_t>(0xFF000000u);
            dst[i] = unpackS24(v);
        }
        break;
    }
    case SampleFormat::S32LE: {
        const auto* p = static_cast<const int32_t*>(src);
        for (size_t i = 0; i < samples; ++i) dst[i] = unpackS32(p[i]);
        break;
    }
    case SampleFormat::Float32: {
        const auto* p = static_cast<const float*>(src);
        for (size_t i = 0; i < samples; ++i) dst[i] = static_cast<double>(p[i]);
        break;
    }
    case SampleFormat::Float64: {
        std::memcpy(dst, src, samples * sizeof(double));
        break;
    }
    default:
        std::memset(dst, 0, samples * sizeof(double));
        break;
    }
}

inline void packDoubleToBuffer(const double* src, void* dst, size_t samples, SampleFormat fmt) {
    switch (fmt) {
    case SampleFormat::S16LE: {
        auto* p = static_cast<int16_t*>(dst);
        for (size_t i = 0; i < samples; ++i) p[i] = packS16(src[i]);
        break;
    }
    case SampleFormat::S24_3LE: {
        auto* p = static_cast<uint8_t*>(dst);
        for (size_t i = 0; i < samples; ++i) packS24_3LE(packS24(src[i]), p + i * 3);
        break;
    }
    case SampleFormat::S24LE: {
        auto* p = static_cast<uint32_t*>(dst);
        for (size_t i = 0; i < samples; ++i) {
            // ALSA SND_PCM_FORMAT_S24_LE / SPA S24_32_LE require bits 24..31 strictly zero-padded.
            p[i] = static_cast<uint32_t>(packS24(src[i])) & 0x00FFFFFFu;
        }
        break;
    }
    case SampleFormat::S32LE: {
        auto* p = static_cast<int32_t*>(dst);
        for (size_t i = 0; i < samples; ++i) p[i] = packS32(src[i]);
        break;
    }
    case SampleFormat::Float32: {
        auto* p = static_cast<float*>(dst);
        for (size_t i = 0; i < samples; ++i) p[i] = static_cast<float>(src[i]);
        break;
    }
    case SampleFormat::Float64: {
        std::memcpy(dst, src, samples * sizeof(double));
        break;
    }
    default:
        break;
    }
}

} // namespace harmonious::packing
