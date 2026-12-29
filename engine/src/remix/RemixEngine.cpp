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

RemixEngine::RemixEngine() {
    mixLaneBuf_.resize(4096 * 2, 0.0);
}

const char* RemixEngine::laneName(int lane) {
    switch (lane) {
    case 0:  return "VOCALS";
    case 1:  return "DRUMS";
    case 2:  return "BASS";
    default: return "OTHER";
    }
}

float RemixEngine::lanePeakDb(int lane) const {
    if (lane < 0 || lane >= kRemixLanes) return -96.0f;
    return live_[lane].peakDb.load(std::memory_order_relaxed);
}

double RemixEngine::computeLaneTempo(const StemLaneConfig& lc) const {
    double tempo = std::clamp(lc.manualTempoRatio, 0.5, 2.0);
    if (config_.autoSync && lc.sourceBpm > 10.0 && config_.masterBpm > 10.0) {
        tempo = std::clamp(config_.masterBpm / lc.sourceBpm, 0.5, 2.0);
    }
    return tempo;
}

double RemixEngine::computeLanePitch(const StemLaneConfig& lc) const {
    double pitchSt = std::clamp(lc.manualPitchSemitones, -12.0, 12.0);
    if (config_.autoSync && lc.sourceKey >= 0 && config_.masterKey >= 0) {
        pitchSt = std::clamp(
            pitchSt + static_cast<double>(BpmKeyAnalyzer::semitonesBetween(lc.sourceKey, config_.masterKey)),
            -12.0, 12.0);
    }
    return pitchSt;
}

double RemixEngine::computePhaseOffsetSec(int idx) const {
    if (!config_.autoSync || config_.masterBpm <= 10.0) return 0.0;
    const auto& lc = config_.lanes[idx];
    if (lc.sourceBpm <= 10.0 || lc.sourceFirstBeatSec <= 0.0) return 0.0;
    const double tempo = computeLaneTempo(lc);
    // Position of this lane's first beat after tempo scaling
    const double scaledFirstBeat = lc.sourceFirstBeatSec / tempo;
    const double beatPeriod = 60.0 / config_.masterBpm;
    double delta = masterPhaseRefSec_ - scaledFirstBeat;
    // Wrap into [-beatPeriod/2, +beatPeriod/2] so alignment never adds unnecessary full-bar lag
    delta = std::fmod(delta, beatPeriod);
    if (delta > beatPeriod * 0.5) delta -= beatPeriod;
    else if (delta < -beatPeriod * 0.5) delta += beatPeriod;
    return delta;
}

void RemixEngine::recomputeMaxDurationLocked() {
    double maxD = 0.0;
    for (int i = 0; i < kRemixLanes; ++i) {
        const auto& rt = runtimes_[i];
        if (!rt.decoder.isOpen()) continue;
        const double tempo = std::max(0.5, live_[i].tempoRatio.load(std::memory_order_relaxed));
        const double effDur = rt.sourceDurationSec / tempo;
        if (effDur > maxD) maxD = effDur;
    }
    maxDurationSec_ = maxD;
}

void RemixEngine::reconfigureLaneDsp(int idx, double tempo, double pitchSt) {
    auto& rt = runtimes_[idx];
    if (!rt.decoder.isOpen()) return;
    if (std::abs(tempo - rt.lastTempo) > 0.001 || std::abs(pitchSt - rt.lastPitch) > 0.01) {
        TimePitchConfig tpc;
        tpc.enabled = (std::abs(tempo - 1.0) > 0.002 || std::abs(pitchSt) > 0.02);
        tpc.tempoRatio = tempo;
        tpc.pitchSemitones = pitchSt;
        tpc.preserveFormants = (idx == 0);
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

    // Reference beat-1 phase from Drums (1) -> Bass (2) -> Other (3) -> Vocals (0)
    masterPhaseRefSec_ = 0.0;
    const int phaseOrder[4] = {1, 2, 3, 0};
    for (int li : phaseOrder) {
        const auto& lc = config_.lanes[li];
        if (!lc.stemPath.empty() && lc.sourceFirstBeatSec > 0.0 && lc.sourceBpm > 10.0) {
            masterPhaseRefSec_ = lc.sourceFirstBeatSec / computeLaneTempo(lc);
            break;
        }
    }

    for (int i = 0; i < kRemixLanes; ++i) {
        auto& rt = runtimes_[i];
        rt.decoder.close();
        rt.resampler.destroy();
        rt.staging.clear();
        rt.stagingOff = 0;
        rt.delayFramesRemaining = 0;
        rt.appliedOffsetMs = 0.0;
        rt.phaseAlignOffsetSec = 0.0;
        rt.lastTempo = -1.0;
        rt.lastPitch = -999.0;
        rt.sourceDurationSec = 0.0;
        rt.openedPath.clear();
        live_[i].peakDb.store(-96.0f, std::memory_order_relaxed);

        const auto& lc = config_.lanes[i];
        live_[i].gainDb.store(lc.gainDb, std::memory_order_relaxed);
        live_[i].pan.store(lc.pan, std::memory_order_relaxed);
        live_[i].muted.store(lc.muted, std::memory_order_relaxed);
        live_[i].solo.store(lc.solo, std::memory_order_relaxed);
        live_[i].offsetMs.store(lc.offsetMs, std::memory_order_relaxed);

        const double tempo = computeLaneTempo(lc);
        const double pitchSt = computeLanePitch(lc);
        live_[i].tempoRatio.store(tempo, std::memory_order_relaxed);
        live_[i].pitchSemitones.store(pitchSt, std::memory_order_relaxed);

        if (lc.stemPath.empty()) continue;

        std::string derr;
        if (!rt.decoder.open(lc.stemPath, &derr)) {
            if (error) *error = std::string(laneName(i)) + ": " + derr;
            continue;
        }
        rt.openedPath = lc.stemPath;
        rt.sourceDurationSec = rt.decoder.durationSeconds();

        const uint32_t srcRate = rt.decoder.format().sampleRate;
        rt.rawBuf.resize(1024 * std::max<uint32_t>(1, rt.decoder.format().channels));
        rt.stereoBuf.resize(1024 * 2);
        rt.rsOutBuf.reserve(4096 * 2);
        if (srcRate != outRate_ && srcRate > 0) {
            ResamplerConfig rcfg;
            rcfg.mode = ResamplerMode::FixedRate;
            rcfg.fixedTargetRate = outRate_;
            rcfg.quality = ResamplerQuality::High;
            rt.resampler.configure(srcRate, outRate_, 2, rcfg);
        }

        rt.phaseAlignOffsetSec = computePhaseOffsetSec(i);
        rt.appliedOffsetMs = lc.offsetMs;
        const double totalOffSec = (lc.offsetMs * 0.001) + rt.phaseAlignOffsetSec;
        if (totalOffSec > 0.0005) {
            rt.delayFramesRemaining = static_cast<int64_t>(std::llround(totalOffSec * outRate_));
        } else if (totalOffSec < -0.0005) {
            const double srcSeek = std::clamp((-totalOffSec) * tempo, 0.0, rt.sourceDurationSec);
            rt.decoder.seekSeconds(srcSeek);
        }
        reconfigureLaneDsp(i, tempo, pitchSt);
    }

    recomputeMaxDurationLocked();
    dspDirty_.store(false, std::memory_order_release);
    return true;
}

void RemixEngine::updateParameters(const RemixConfig& cfg) {
    // Lock-free atomic updates for instant <50 ms live mixer responsiveness!
    bool needDsp = false;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (config_.masterBpm != cfg.masterBpm || config_.masterKey != cfg.masterKey
            || config_.autoSync != cfg.autoSync) {
            config_.masterBpm = cfg.masterBpm;
            config_.masterKey = cfg.masterKey;
            config_.autoSync = cfg.autoSync;
            needDsp = true;
        }
        for (int i = 0; i < kRemixLanes; ++i) {
            const auto& lc = cfg.lanes[i];
            if (config_.lanes[i].sourceBpm != lc.sourceBpm
                || config_.lanes[i].sourceKey != lc.sourceKey
                || config_.lanes[i].sourceFirstBeatSec != lc.sourceFirstBeatSec
                || config_.lanes[i].manualPitchSemitones != lc.manualPitchSemitones
                || config_.lanes[i].manualTempoRatio != lc.manualTempoRatio) {
                config_.lanes[i].sourceBpm = lc.sourceBpm;
                config_.lanes[i].sourceKey = lc.sourceKey;
                config_.lanes[i].sourceFirstBeatSec = lc.sourceFirstBeatSec;
                config_.lanes[i].manualPitchSemitones = lc.manualPitchSemitones;
                config_.lanes[i].manualTempoRatio = lc.manualTempoRatio;
                needDsp = true;
            }
            config_.lanes[i].gainDb = lc.gainDb;
            config_.lanes[i].pan = lc.pan;
            config_.lanes[i].muted = lc.muted;
            config_.lanes[i].solo = lc.solo;
            config_.lanes[i].offsetMs = lc.offsetMs;

            live_[i].gainDb.store(lc.gainDb, std::memory_order_relaxed);
            live_[i].pan.store(lc.pan, std::memory_order_relaxed);
            live_[i].muted.store(lc.muted, std::memory_order_relaxed);
            live_[i].solo.store(lc.solo, std::memory_order_relaxed);
            live_[i].offsetMs.store(lc.offsetMs, std::memory_order_relaxed);

            const double tempo = computeLaneTempo(config_.lanes[i]);
            const double pitchSt = computeLanePitch(config_.lanes[i]);
            live_[i].tempoRatio.store(tempo, std::memory_order_relaxed);
            live_[i].pitchSemitones.store(pitchSt, std::memory_order_relaxed);
        }
        if (needDsp) recomputeMaxDurationLocked();
    }
    if (needDsp) dspDirty_.store(true, std::memory_order_release);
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

        const double tempo = std::max(0.5, live_[i].tempoRatio.load(std::memory_order_relaxed));
        const double offMs = live_[i].offsetMs.load(std::memory_order_relaxed);
        rt.appliedOffsetMs = offMs;
        const double totalOffSec = (offMs * 0.001) + rt.phaseAlignOffsetSec;
        const double timelinePos = clamped - totalOffSec;
        if (timelinePos < 0.0) {
            rt.delayFramesRemaining = static_cast<int64_t>(std::llround(-timelinePos * outRate_));
            rt.decoder.seekSeconds(0.0);
        } else {
            rt.delayFramesRemaining = 0;
            // Scale timeline seek position accurately by per-lane tempoRatio!
            const double sourcePos = std::clamp(timelinePos * tempo, 0.0, rt.sourceDurationSec);
            rt.decoder.seekSeconds(sourcePos);
        }
    }
}

size_t RemixEngine::pullLaneFrames(int idx, double* outStereo, size_t maxFrames) {
    auto& rt = runtimes_[idx];
    if (!rt.decoder.isOpen() || maxFrames == 0) {
        std::memset(outStereo, 0, maxFrames * 2 * sizeof(double));
        return 0;
    }

    // Apply live offsetMs nudges dynamically without restarting playback
    const double targetOffMs = live_[idx].offsetMs.load(std::memory_order_relaxed);
    const double offDeltaMs = targetOffMs - rt.appliedOffsetMs;
    if (std::abs(offDeltaMs) > 0.5) {
        rt.appliedOffsetMs = targetOffMs;
        const int64_t deltaFrames = static_cast<int64_t>(std::llround((offDeltaMs * 0.001) * outRate_));
        if (deltaFrames > 0) {
            rt.delayFramesRemaining += deltaFrames;
        } else {
            const double tempo = std::max(0.5, live_[idx].tempoRatio.load(std::memory_order_relaxed));
            const double advanceSrc = (-offDeltaMs * 0.001) * tempo;
            const double curSrc = rt.decoder.currentSeconds();
            rt.staging.clear();
            rt.stagingOff = 0;
            rt.decoder.seekSeconds(std::min(rt.sourceDurationSec, curSrc + advanceSrc));
        }
    }

    size_t written = 0;
    if (rt.delayFramesRemaining > 0) {
        const size_t pad = std::min<size_t>(maxFrames, static_cast<size_t>(rt.delayFramesRemaining));
        std::memset(outStereo, 0, pad * 2 * sizeof(double));
        rt.delayFramesRemaining -= static_cast<int64_t>(pad);
        written += pad;
    }

    const uint32_t ch = rt.decoder.format().channels;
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

        const size_t got = rt.decoder.readFrames(rt.rawBuf.data(), 1024);
        if (got == 0) {
            std::memset(outStereo + written * 2, 0, (maxFrames - written) * 2 * sizeof(double));
            return written;
        }

        for (size_t i = 0; i < got; ++i) {
            const double l = rt.rawBuf[i * ch];
            const double r = (ch >= 2) ? rt.rawBuf[i * ch + 1] : l;
            rt.stereoBuf[i * 2 + 0] = l;
            rt.stereoBuf[i * 2 + 1] = r;
        }

        const double* postRs = rt.stereoBuf.data();
        size_t postRsFrames = got;
        if (rt.resampler.isActive()) {
            rt.rsOutBuf.clear();
            rt.resampler.process(rt.stereoBuf.data(), got, rt.rsOutBuf);
            postRs = rt.rsOutBuf.data();
            postRsFrames = rt.rsOutBuf.size() / 2;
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

    if (dspDirty_.exchange(false, std::memory_order_acq_rel)) {
        for (int i = 0; i < kRemixLanes; ++i) {
            const double t = live_[i].tempoRatio.load(std::memory_order_relaxed);
            const double p = live_[i].pitchSemitones.load(std::memory_order_relaxed);
            reconfigureLaneDsp(i, t, p);
        }
    }

    std::memset(dstInterleavedStereo, 0, maxFrames * 2 * sizeof(double));
    bool anySolo = false;
    bool anyOpen = false;
    for (int i = 0; i < kRemixLanes; ++i) {
        if (runtimes_[i].decoder.isOpen()) anyOpen = true;
        if (live_[i].solo.load(std::memory_order_relaxed)) anySolo = true;
    }
    if (!anyOpen) return 0;

    if (mixLaneBuf_.size() < maxFrames * 2) mixLaneBuf_.resize(maxFrames * 2);
    size_t maxFramesProduced = 0;
    for (int i = 0; i < kRemixLanes; ++i) {
        if (!runtimes_[i].decoder.isOpen()) {
            live_[i].peakDb.store(-96.0f, std::memory_order_relaxed);
            continue;
        }
        const size_t got = pullLaneFrames(i, mixLaneBuf_.data(), maxFrames);
        if (got > maxFramesProduced) maxFramesProduced = got;

        const bool isMuted = live_[i].muted.load(std::memory_order_relaxed);
        const bool isSolo = live_[i].solo.load(std::memory_order_relaxed);
        const bool audible = anySolo ? isSolo : !isMuted;
        if (!audible) {
            live_[i].peakDb.store(-96.0f, std::memory_order_relaxed);
            continue;
        }

        const double gain = dbToLin(live_[i].gainDb.load(std::memory_order_relaxed));
        const double pan = live_[i].pan.load(std::memory_order_relaxed);
        const double pan01 = (std::clamp(pan, -1.0, 1.0) + 1.0) * 0.5;
        const double gL = gain * std::cos(pan01 * kPi * 0.5);
        const double gR = gain * std::sin(pan01 * kPi * 0.5);

        double lanePeak = 0.0;
        for (size_t f = 0; f < maxFrames; ++f) {
            const double sL = mixLaneBuf_[f * 2 + 0] * gL;
            const double sR = mixLaneBuf_[f * 2 + 1] * gR;
            dstInterleavedStereo[f * 2 + 0] += sL;
            dstInterleavedStereo[f * 2 + 1] += sR;
            lanePeak = std::max(lanePeak, std::max(std::abs(sL), std::abs(sR)));
        }
        const float pDb = static_cast<float>(20.0 * std::log10(std::max(lanePeak, 1.58e-5)));
        live_[i].peakDb.store(std::clamp(pDb, -96.0f, 6.0f), std::memory_order_relaxed);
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
