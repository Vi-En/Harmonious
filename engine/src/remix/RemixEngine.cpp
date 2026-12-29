#include "harmonious/remix/RemixEngine.h"
#include "harmonious/remix/BpmKeyAnalyzer.h"
#include "harmonious/remix/StemSeparator.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace harmonious {

namespace {
constexpr double kPi = 3.14159265358979323846;

double dbToLin(double db) {
    if (db <= -59.9) return 0.0;
    return std::pow(10.0, db / 20.0);
}

double softLimit(double x) {
    constexpr double kKnee = 0.92;
    const double ax = std::abs(x);
    if (ax <= kKnee) return x;
    const double excess = (ax - kKnee) / (1.0 - kKnee);
    const double limited = kKnee + (1.0 - kKnee) * std::tanh(excess);
    return (x >= 0.0) ? limited : -limited;
}
} // namespace

RemixEngine::RemixEngine() = default;

const char* RemixEngine::laneName(int lane) {
    switch (lane) {
    case 0:  return "VOCALS";
    case 1:  return "DRUMS";
    case 2:  return "BASS";
    default: return "OTHER";
    }
}

void RemixEngine::reconfigureLaneDsp(int idx, const StemLaneConfig& lc) {
    auto& rt = runtimes_[idx];
    if (!rt.decoder.isOpen()) return;

    double tempo = std::clamp(lc.manualTempoRatio, 0.5, 2.0);
    double pitchSt = std::clamp(lc.manualPitchSemitones, -12.0, 12.0);
    if (config_.autoSync) {
        if (lc.sourceBpm > 10.0 && config_.masterBpm > 10.0) {
            tempo = std::clamp(config_.masterBpm / lc.sourceBpm, 0.5, 2.0);
        }
        if (lc.sourceKey >= 0 && config_.masterKey >= 0) {
            pitchSt = std::clamp(pitchSt + static_cast<double>(BpmKeyAnalyzer::semitonesBetween(lc.sourceKey, config_.masterKey)), -12.0, 12.0);
        }
    }

    if (std::abs(tempo - rt.lastTempo) > 0.001 || std::abs(pitchSt - rt.lastPitch) > 0.01) {
        TimePitchConfig tpc;
        tpc.enabled = (std::abs(tempo - 1.0) > 0.002 || std::abs(pitchSt) > 0.02);
        tpc.tempoRatio = tempo;
        tpc.pitchSemitones = pitchSt;
        tpc.preserveFormants = (idx == 0); // Natural vocal formants on Vocals lane
        tpc.highQualityR3 = true;
        rt.timePitch.configure(tpc, outRate_, 2);
        rt.lastTempo = tempo;
        rt.lastPitch = pitchSt;
    }
}

bool RemixEngine::configure(const RemixConfig& cfg, std::string* error) {
    std::lock_guard<std::mutex> lk(mutex_);
    config_ = cfg;
    outRate_ = 44100;
    maxDurationSec_ = 0.0;
    cursorSec_ = 0.0;

    for (int i = 0; i < kRemixLanes; ++i) {
        auto& rt = runtimes_[i];
        rt.decoder.close();
        rt.resampler.destroy();
        rt.staging.clear();
        rt.stagingOff = 0;
        rt.delayFramesRemaining = 0;
        rt.lastTempo = -1.0;
        rt.lastPitch = -999.0;
        rt.durationSec = 0.0;
        rt.openedPath.clear();

        const auto& lc = config_.lanes[i];
        if (lc.stemPath.empty()) continue;

        std::string derr;
        if (!rt.decoder.open(lc.stemPath, &derr)) {
            if (error) *error = std::string(laneName(i)) + ": " + derr;
            continue;
        }
        rt.openedPath = lc.stemPath;
        rt.durationSec = rt.decoder.durationSeconds();
        if (rt.durationSec > maxDurationSec_) maxDurationSec_ = rt.durationSec;

        const uint32_t srcRate = rt.decoder.format().sampleRate;
        if (srcRate != outRate_ && srcRate > 0) {
            ResamplerConfig rcfg;
            rcfg.mode = ResamplerMode::FixedRate;
            rcfg.fixedTargetRate = outRate_;
            rcfg.quality = ResamplerQuality::High;
            rt.resampler.configure(srcRate, outRate_, 2, rcfg);
        }

        if (lc.offsetMs > 0.5) {
            rt.delayFramesRemaining = static_cast<size_t>(std::llround((lc.offsetMs / 1000.0) * outRate_));
        } else if (lc.offsetMs < -0.5) {
            rt.decoder.seekSeconds(std::min(rt.durationSec, -lc.offsetMs / 1000.0));
        }
        reconfigureLaneDsp(i, lc);
    }

    return true;
}

void RemixEngine::updateParameters(const RemixConfig& cfg) {
    std::lock_guard<std::mutex> lk(mutex_);
    config_.masterBpm = cfg.masterBpm;
    config_.masterKey = cfg.masterKey;
    config_.autoSync = cfg.autoSync;
    for (int i = 0; i < kRemixLanes; ++i) {
        config_.lanes[i].gainDb = cfg.lanes[i].gainDb;
        config_.lanes[i].pan = cfg.lanes[i].pan;
        config_.lanes[i].muted = cfg.lanes[i].muted;
        config_.lanes[i].solo = cfg.lanes[i].solo;
        config_.lanes[i].offsetMs = cfg.lanes[i].offsetMs;
        config_.lanes[i].sourceBpm = cfg.lanes[i].sourceBpm;
        config_.lanes[i].sourceKey = cfg.lanes[i].sourceKey;
        config_.lanes[i].manualPitchSemitones = cfg.lanes[i].manualPitchSemitones;
        config_.lanes[i].manualTempoRatio = cfg.lanes[i].manualTempoRatio;
        reconfigureLaneDsp(i, config_.lanes[i]);
    }
}

RemixConfig RemixEngine::config() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return config_;
}

void RemixEngine::seekSeconds(double sec) {
    std::lock_guard<std::mutex> lk(mutex_);
    const double clamped = std::clamp(sec, 0.0, maxDurationSec_);
    cursorSec_ = clamped;
    for (int i = 0; i < kRemixLanes; ++i) {
        auto& rt = runtimes_[i];
        if (!rt.decoder.isOpen()) continue;
        rt.staging.clear();
        rt.stagingOff = 0;
        rt.resampler.reset();
        rt.timePitch.reset();

        const double offSec = config_.lanes[i].offsetMs / 1000.0;
        const double trackPos = clamped - offSec;
        if (trackPos < 0.0) {
            rt.delayFramesRemaining = static_cast<size_t>(std::llround(-trackPos * outRate_));
            rt.decoder.seekSeconds(0.0);
        } else {
            rt.delayFramesRemaining = 0;
            rt.decoder.seekSeconds(std::min(rt.durationSec, trackPos));
        }
    }
}

size_t RemixEngine::pullLaneFrames(int idx, double* outStereo, size_t maxFrames) {
    auto& rt = runtimes_[idx];
    if (!rt.decoder.isOpen() || maxFrames == 0) {
        std::memset(outStereo, 0, maxFrames * 2 * sizeof(double));
        return 0;
    }

    size_t written = 0;
    if (rt.delayFramesRemaining > 0) {
        const size_t pad = std::min(maxFrames, rt.delayFramesRemaining);
        std::memset(outStereo, 0, pad * 2 * sizeof(double));
        rt.delayFramesRemaining -= pad;
        written += pad;
    }

    std::vector<double> raw;
    std::vector<double> stereo;
    std::vector<double> rsOut;

    while (written < maxFrames) {
        if (rt.stagingOff < rt.staging.size()) {
            const size_t avail = (rt.staging.size() - rt.stagingOff) / 2;
            const size_t take = std::min(maxFrames - written, avail);
            std::memcpy(outStereo + written * 2,
                        rt.staging.data() + rt.stagingOff,
                        take * 2 * sizeof(double));
            rt.stagingOff += take * 2;
            written += take;
            if (rt.stagingOff >= rt.staging.size()) {
                rt.staging.clear();
                rt.stagingOff = 0;
            }
            continue;
        }

        const uint32_t ch = rt.decoder.format().channels;
        raw.resize(1024 * ch);
        const size_t got = rt.decoder.readFrames(raw.data(), 1024);
        if (got == 0) {
            // Remaining frames filled with silence
            std::memset(outStereo + written * 2, 0, (maxFrames - written) * 2 * sizeof(double));
            return written;
        }

        stereo.resize(got * 2);
        for (size_t i = 0; i < got; ++i) {
            const double l = raw[i * ch];
            const double r = (ch >= 2) ? raw[i * ch + 1] : l;
            stereo[i * 2 + 0] = l;
            stereo[i * 2 + 1] = r;
        }

        const double* postRs = stereo.data();
        size_t postRsFrames = got;
        if (rt.resampler.isActive()) {
            rsOut.clear();
            rt.resampler.process(stereo.data(), got, rsOut);
            postRs = rsOut.data();
            postRsFrames = rsOut.size() / 2;
        }

        rt.staging.clear();
        rt.stagingOff = 0;
        if (rt.timePitch.isActive()) {
            rt.timePitch.process(postRs, postRsFrames, rt.staging);
        } else if (postRsFrames > 0) {
            rt.staging.assign(postRs, postRs + postRsFrames * 2);
        }
    }
    return written;
}

size_t RemixEngine::readMixedFrames(double* dstInterleavedStereo, size_t maxFrames) {
    std::lock_guard<std::mutex> lk(mutex_);
    if (!dstInterleavedStereo || maxFrames == 0) return 0;

    std::memset(dstInterleavedStereo, 0, maxFrames * 2 * sizeof(double));
    bool anySolo = false;
    bool anyOpen = false;
    for (int i = 0; i < kRemixLanes; ++i) {
        if (runtimes_[i].decoder.isOpen()) anyOpen = true;
        if (config_.lanes[i].solo) anySolo = true;
    }
    if (!anyOpen) return 0;

    std::vector<double> laneBuf(maxFrames * 2);
    size_t maxFramesProduced = 0;
    for (int i = 0; i < kRemixLanes; ++i) {
        if (!runtimes_[i].decoder.isOpen()) continue;
        const auto& lc = config_.lanes[i];
        const size_t got = pullLaneFrames(i, laneBuf.data(), maxFrames);
        if (got > maxFramesProduced) maxFramesProduced = got;

        const bool audible = anySolo ? lc.solo : !lc.muted;
        if (!audible) continue;

        const double gain = dbToLin(lc.gainDb);
        const double pan01 = (std::clamp(lc.pan, -1.0, 1.0) + 1.0) * 0.5;
        const double gL = gain * std::cos(pan01 * kPi * 0.5);
        const double gR = gain * std::sin(pan01 * kPi * 0.5);

        for (size_t f = 0; f < maxFrames; ++f) {
            dstInterleavedStereo[f * 2 + 0] += laneBuf[f * 2 + 0] * gL;
            dstInterleavedStereo[f * 2 + 1] += laneBuf[f * 2 + 1] * gR;
        }
    }

    if (maxFramesProduced == 0) return 0;
    for (size_t f = 0; f < maxFramesProduced * 2; ++f) {
        dstInterleavedStereo[f] = softLimit(dstInterleavedStereo[f]);
    }
    cursorSec_ += static_cast<double>(maxFramesProduced) / static_cast<double>(outRate_);
    return maxFramesProduced;
}

bool RemixEngine::exportMixToFile(const std::string& outPath,
                                  bool asFlac,
                                  const std::function<void(double)>& progress,
                                  std::atomic<bool>& cancel,
                                  std::string* error) {
    RemixConfig cfgCopy = config();
    RemixEngine offline;
    if (!offline.configure(cfgCopy, error)) return false;

    const double dur = offline.durationSeconds();
    if (dur <= 0.01) {
        if (error) *error = "No stem audio loaded for export.";
        return false;
    }

    const size_t estFrames = static_cast<size_t>(std::ceil(dur * offline.sampleRate())) + 4096;
    std::vector<double> all;
    all.reserve(estFrames * 2);

    constexpr size_t kBlock = 4096;
    std::vector<double> block(kBlock * 2);
    size_t producedTotal = 0;

    while (!cancel.load()) {
        const size_t got = offline.readMixedFrames(block.data(), kBlock);
        if (got == 0) break;
        all.insert(all.end(), block.begin(), block.begin() + got * 2);
        producedTotal += got;
        if (progress && estFrames > 0) {
            progress(std::clamp(static_cast<double>(producedTotal) / static_cast<double>(estFrames), 0.0, 0.95));
        }
    }

    if (cancel.load()) {
        if (error) *error = "Export cancelled.";
        return false;
    }
    if (all.empty()) {
        if (error) *error = "Rendered mix is empty.";
        return false;
    }

    const bool ok = asFlac
        ? StemSeparator::writeFlacStereo24(outPath, all.data(), producedTotal, offline.sampleRate(), error)
        : StemSeparator::writeWavStereo24(outPath, all.data(), producedTotal, offline.sampleRate(), error);
    if (ok && progress) progress(1.0);
    return ok;
}

} // namespace harmonious
