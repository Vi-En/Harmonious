#include "harmonious/dsp/Dither64.h"
#include "harmonious/core/SamplePacking.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace harmonious {

namespace {

inline uint64_t rotl(uint64_t x, int k) {
    return (x << k) | (x >> (64 - k));
}

uint64_t splitmix64(uint64_t& x) {
    uint64_t z = (x += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

} // namespace

Dither64::Dither64() {
    const auto now = static_cast<uint64_t>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count());
    seed(now ^ 0xA37E2A0D10B1C2D3ULL);
}

void Dither64::seed(uint64_t s) {
    uint64_t x = s;
    for (int i = 0; i < 4; ++i) {
        rngState_[i] = splitmix64(x);
    }
}

void Dither64::configure(const DitherConfig& config, SampleFormat outputFormat,
                         uint32_t sampleRate, uint32_t channels, uint32_t significantBits) {
    requestedMode_ = config.mode;
    outputFormat_ = outputFormat;
    channels_ = channels > 0 ? channels : 2;

    const uint32_t fmtBits = sampleFormatBitDepth(outputFormat);
    const uint32_t outBits = (significantBits > 0 && significantBits <= fmtBits) ? significantBits : fmtBits;
    if (config.targetBits == 16 || config.targetBits == 24) {
        effectiveBits_ = (outBits > 0 && outBits < config.targetBits) ? outBits : config.targetBits;
    } else if (outBits == 16 || outBits == 24 || outBits == 32) {
        effectiveBits_ = outBits;
    } else {
        effectiveBits_ = 24;
    }

    if (effectiveBits_ == 16) {
        scale_ = packing::kScale16;
        qMin_ = packing::kMin16;
        qMax_ = packing::kMax16;
    } else if (effectiveBits_ == 24) {
        scale_ = packing::kScale24;
        qMin_ = packing::kMin24;
        qMax_ = packing::kMax24;
    } else {
        scale_ = packing::kScale32;
        qMin_ = packing::kMin32;
        qMax_ = packing::kMax32;
    }

    // Float outputs don't need quantization dither unless user explicitly targets 16/24 bits.
    effectiveMode_ = requestedMode_;
    if ((outputFormat == SampleFormat::Float32 || outputFormat == SampleFormat::Float64)
        && config.targetBits == 0) {
        effectiveMode_ = DitherMode::Off;
    }

    shapeCoeffs_.fill(0.0);
    shapeOrder_ = 0;

    if (effectiveMode_ == DitherMode::NoiseShapedLipshitz) {
        if (sampleRate <= 48000) {
            // Lipshitz / Vanderkooy / Wannamaker 3rd-order psychoacoustic error feedback
            shapeCoeffs_[0] = 2.033;
            shapeCoeffs_[1] = -2.165;
            shapeCoeffs_[2] = 1.959;
            shapeCoeffs_[3] = -1.590;
            shapeCoeffs_[4] = 0.6149;
            shapeOrder_ = 5;
        } else {
            effectiveMode_ = DitherMode::TPDF; // safe fallback above 48 kHz
        }
    } else if (effectiveMode_ == DitherMode::NoiseShapedShibata) {
        if (sampleRate <= 48000) {
            // Shibata-style psychoacoustic FIR error feedback coefficients (44.1 / 48 kHz)
            shapeCoeffs_[0] = 2.412;
            shapeCoeffs_[1] = -3.370;
            shapeCoeffs_[2] = 3.937;
            shapeCoeffs_[3] = -4.174;
            shapeCoeffs_[4] = 3.353;
            shapeCoeffs_[5] = -2.205;
            shapeCoeffs_[6] = 1.281;
            shapeCoeffs_[7] = -0.569;
            shapeCoeffs_[8] = 0.0847;
            shapeOrder_ = 9;
        } else {
            effectiveMode_ = DitherMode::TPDF; // safe fallback above 48 kHz
        }
    }

    if (prevRand_.size() != channels_) {
        prevRand_.assign(channels_, 0.0);
        errHist_.assign(channels_, {});
    }
}

void Dither64::reset() {
    std::fill(prevRand_.begin(), prevRand_.end(), 0.0);
    for (auto& h : errHist_) h.fill(0.0);
}

double Dither64::nextUniform01() {
    // xoshiro256**
    const uint64_t result = rotl(rngState_[1] * 5, 7) * 9;
    const uint64_t t = rngState_[1] << 17;
    rngState_[2] ^= rngState_[0];
    rngState_[3] ^= rngState_[1];
    rngState_[1] ^= rngState_[2];
    rngState_[0] ^= rngState_[3];
    rngState_[2] ^= t;
    rngState_[3] = rotl(rngState_[3], 45);
    return static_cast<double>(result >> 11) * (1.0 / 9007199254740992.0);
}

double Dither64::nextDither(uint32_t ch) {
    switch (effectiveMode_) {
    case DitherMode::RPDF:
        return nextUniform01() - 0.5;
    case DitherMode::TPDF:
    case DitherMode::NoiseShapedLipshitz:
    case DitherMode::NoiseShapedShibata:
        return (nextUniform01() + nextUniform01()) - 1.0;
    case DitherMode::HighPassTPDF: {
        const double r = nextUniform01() - 0.5;
        const double prev = prevRand_[ch];
        prevRand_[ch] = r;
        return r - prev;
    }
    case DitherMode::Off:
    default:
        return 0.0;
    }
}

double Dither64::applyNoiseShape(double xScaled, uint32_t ch, int64_t& quantizedOut) {
    double shaped = xScaled;
    if (shapeOrder_ > 0) {
        const auto& h = errHist_[ch];
        double fb = 0.0;
        for (size_t k = 0; k < shapeOrder_; ++k) {
            fb += shapeCoeffs_[k] * h[k];
        }
        shaped += fb;
    }

    const double dithered = shaped + nextDither(ch);
    const int64_t q = std::clamp<int64_t>(std::llround(dithered), qMin_, qMax_);
    quantizedOut = q;

    if (shapeOrder_ > 0) {
        double err = shaped - static_cast<double>(q);
        // Clamp feedback error for guaranteed stability under clipping/extreme signals.
        err = std::clamp(err, -2.0, 2.0);
        auto& h = errHist_[ch];
        for (size_t k = shapeOrder_ - 1; k > 0; --k) {
            h[k] = h[k - 1];
        }
        h[0] = err;
    }

    return static_cast<double>(q) / scale_;
}

void Dither64::processAndPack(const double* src, void* dst, size_t frames, bool bypassDither) {
    if (!src || !dst || frames == 0) return;

    const size_t totalSamples = frames * channels_;
    if (bypassDither || effectiveMode_ == DitherMode::Off) {
        packing::packDoubleToBuffer(src, dst, totalSamples, outputFormat_);
        return;
    }

    if (prevRand_.size() != channels_) {
        prevRand_.assign(channels_, 0.0);
        errHist_.assign(channels_, {});
    }

    const double scale = scale_;

    for (size_t i = 0; i < frames; ++i) {
        for (uint32_t ch = 0; ch < channels_; ++ch) {
            const size_t idx = i * channels_ + ch;
            int64_t q = 0;
            const double dq = applyNoiseShape(src[idx] * scale, ch, q);

            switch (outputFormat_) {
            case SampleFormat::S16LE: {
                int16_t s = (effectiveBits_ == 16) ? static_cast<int16_t>(q) : packing::packS16(dq);
                static_cast<int16_t*>(dst)[idx] = s;
                break;
            }
            case SampleFormat::S24_3LE: {
                int32_t s = (effectiveBits_ == 24) ? static_cast<int32_t>(q) : packing::packS24(dq);
                packing::packS24_3LE(s, static_cast<uint8_t*>(dst) + idx * 3);
                break;
            }
            case SampleFormat::S24LE: {
                int32_t s = (effectiveBits_ == 24) ? static_cast<int32_t>(q) : packing::packS24(dq);
                static_cast<uint32_t*>(dst)[idx] = static_cast<uint32_t>(s) & 0x00FFFFFFu;
                break;
            }
            case SampleFormat::S32LE: {
                int32_t s = (effectiveBits_ == 32)
                    ? static_cast<int32_t>(q)
                    : (effectiveBits_ == 24 ? (static_cast<int32_t>(q) << 8) : packing::packS32(dq));
                static_cast<int32_t*>(dst)[idx] = s;
                break;
            }
            case SampleFormat::Float32:
                static_cast<float*>(dst)[idx] = static_cast<float>(dq);
                break;
            case SampleFormat::Float64:
                static_cast<double*>(dst)[idx] = dq;
                break;
            default:
                break;
            }
        }
    }
}

} // namespace harmonious
