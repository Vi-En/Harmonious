#include "harmonious/engine/PlaybackEngine.h"
#include "harmonious/decode/AudioDecoder.h"
#include "harmonious/output/AlsaOutput.h"
#include "harmonious/output/DacProfiles.h"
#include "harmonious/output/NullOutput.h"
#include "harmonious/output/PipeWireOutput.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace harmonious {

namespace {
int parseAlsaCardFromDeviceId(const std::string& deviceId) {
    if (deviceId.rfind("hw:", 0) == 0 && deviceId.size() > 3) {
        const char* start = deviceId.c_str() + 3;
        char* end = nullptr;
        const long card = std::strtol(start, &end, 10);
        if (end != start && card >= 0 && card < 64) {
            return static_cast<int>(card);
        }
    }
    return -1;
}
} // namespace

PlaybackEngine::PlaybackEngine() = default;

PlaybackEngine::~PlaybackEngine() {
    stop();
}

std::vector<AudioDeviceInfo> PlaybackEngine::enumerateAllDevices() {
    std::vector<AudioDeviceInfo> all;
    {
        PipeWireOutput pw;
        auto list = pw.enumerateDevices();
        all.insert(all.end(), list.begin(), list.end());
    }
    {
        AlsaOutput alsa;
        auto list = alsa.enumerateDevices();
        all.insert(all.end(), list.begin(), list.end());
    }
    {
        NullOutput nullOut;
        auto list = nullOut.enumerateDevices();
        all.insert(all.end(), list.begin(), list.end());
    }
    return all;
}

std::unique_ptr<AudioOutput> PlaybackEngine::createOutput(const std::string& backendName) {
    if (backendName == "ALSA") return std::make_unique<AlsaOutput>();
    if (backendName == "Null") return std::make_unique<NullOutput>(false);
    return std::make_unique<PipeWireOutput>();
}

void PlaybackEngine::setOutputBackend(const std::string& backendName,
                                      const std::string& deviceId,
                                      uint32_t bufferMs) {
    {
        std::lock_guard<std::mutex> lock(controlMutex_);
        backendName_ = backendName;
        deviceId_ = deviceId.empty() ? "default" : deviceId;
        bufferMs_ = std::clamp(bufferMs, 20u, 1000u);
        usingCustomOutput_ = false;
        customOutput_.reset();
    }
    outputReopenRequested_.store(true, std::memory_order_release);
}

void PlaybackEngine::setCustomOutput(std::unique_ptr<AudioOutput> output, const std::string& deviceId) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    customOutput_ = std::move(output);
    usingCustomOutput_ = (customOutput_ != nullptr);
    if (usingCustomOutput_) {
        backendName_ = customOutput_->backendName();
        deviceId_ = deviceId;
    }
    outputReopenRequested_.store(true, std::memory_order_release);
}

void PlaybackEngine::setDspConfig(const DspConfig& config) {
    bool resamplerChanged = false;
    bool bitPerfectChanged = false;
    {
        std::lock_guard<std::mutex> lock(controlMutex_);
        resamplerChanged = (dspConfig_.resampler != config.resampler)
            || (dspConfig_.dsdOutput != config.dsdOutput);
        bitPerfectChanged = (dspConfig_.bitPerfectMode != config.bitPerfectMode);
        dspConfig_ = config;
    }
    dspGen_.fetch_add(1, std::memory_order_release);
    if (resamplerChanged || bitPerfectChanged) {
        outputReopenRequested_.store(true, std::memory_order_release);
    }
}

DspConfig PlaybackEngine::dspConfig() const {
    std::lock_guard<std::mutex> lock(controlMutex_);
    return dspConfig_;
}

void PlaybackEngine::resetClipIndicators() {
    std::lock_guard<std::mutex> lock(dspCfgMutex_);
    dsp_.resetClipIndicators();
}

void PlaybackEngine::setHardwareVolume(double db, bool muted) {
    std::lock_guard<std::mutex> lock(hwVolMutex_);
    hwVolDb_ = std::clamp(db, -60.0, 0.0);
    hwMuted_ = muted;
    hwVolDirty_ = true;
}

void PlaybackEngine::notifyState(PlaybackState st) {
    state_.store(st, std::memory_order_release);
    if (onStateChanged) onStateChanged(st);
}

void PlaybackEngine::stopWorkers() {
    stopRequested_.store(true, std::memory_order_release);
    controlCv_.notify_all();
    if (decodeThread_.joinable()) decodeThread_.join();
    if (outputThread_.joinable()) outputThread_.join();
    if (output_) {
        output_->close();
        if (usingCustomOutput_) {
            std::lock_guard<std::mutex> lock(controlMutex_);
            customOutput_ = std::move(output_);
        } else {
            output_.reset();
        }
    }
    if (reservedCardIndex_ >= 0) {
        const int card = reservedCardIndex_;
        reservedCardIndex_ = -1;
        if (onReleaseAlsaCard) onReleaseAlsaCard(card);
    }
}

bool PlaybackEngine::playFile(const std::string& path,
                              const TrackReplayGainInfo& rg,
                              double startSec,
                              double endSec) {
    stop();

    {
        std::lock_guard<std::mutex> lock(nextMutex_);
        hasPendingNext_ = false;
        pendingNextPath_.clear();
        pendingAutoMix_ = {};
        usingCustomSource_ = false;
        customReadFn_ = nullptr;
        customSeekFn_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(segMutex_);
        segments_.clear();
        activeSegId_ = 0;
        activeSegMeta_ = {};
        decodeFrameCursor_ = 0;
        outputSrcFrameCursor_ = 0;
        activeSegStartFrame_ = 0;
        seekBaseSec_ = 0.0;
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentPath_ = path;
        currentSegStartSec_ = startSec;
        currentSegEndSec_ = endSec;
        currentDurationSec_ = (endSec > startSec) ? (endSec - startSec) : 0.0;
    }

    pcmRing_.clear();
    stopRequested_.store(false, std::memory_order_release);
    paused_.store(false, std::memory_order_release);
    pauseCmdPending_.store(false, std::memory_order_release);
    seekRequestEpoch_.store(0, std::memory_order_release);
    seekAckDecodeEpoch_.store(0, std::memory_order_release);
    seekAckOutputEpoch_.store(0, std::memory_order_release);
    abLastTriggerEpoch_.store(UINT64_MAX, std::memory_order_release);
    needNextFiredForSegId_.store(0, std::memory_order_release);
    decodeEof_.store(false, std::memory_order_release);
    outputReopenRequested_.store(false, std::memory_order_release);
    currentPosSec_.store(0.0, std::memory_order_relaxed);
    totalOutputFrames_.store(0, std::memory_order_relaxed);
    autoMixActive_.store(false, std::memory_order_relaxed);
    autoMixProgress_.store(0.0, std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> lock(nextMutex_);
        pendingNextPath_ = path;
        pendingNextRg_ = rg;
        pendingNextStartSec_ = startSec;
        pendingNextEndSec_ = endSec;
        hasPendingNext_ = true;
    }

    notifyState(PlaybackState::Playing);
    decodeThread_ = std::thread(&PlaybackEngine::decodeLoop, this);
    outputThread_ = std::thread(&PlaybackEngine::outputLoop, this);
    return true;
}

bool PlaybackEngine::playCustomSource(const std::string& label,
                                      const StreamFormat& fmt,
                                      double durationSec,
                                      std::function<size_t(double* dst, size_t maxFrames)> readFn,
                                      std::function<void(double seconds)> seekFn) {
    if (!readFn || !fmt.isValid()) return false;
    stop();

    {
        std::lock_guard<std::mutex> lock(nextMutex_);
        hasPendingNext_ = false;
        pendingNextPath_.clear();
        usingCustomSource_ = true;
        customSrcLabel_ = label;
        customSrcFmt_ = fmt;
        customSrcDurSec_ = durationSec;
        customReadFn_ = std::move(readFn);
        customSeekFn_ = std::move(seekFn);
    }
    {
        std::lock_guard<std::mutex> lock(segMutex_);
        segments_.clear();
        activeSegId_ = 0;
        activeSegMeta_ = {};
        decodeFrameCursor_ = 0;
        outputSrcFrameCursor_ = 0;
        activeSegStartFrame_ = 0;
        seekBaseSec_ = 0.0;
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentPath_ = label;
        currentSegStartSec_ = 0.0;
        currentSegEndSec_ = durationSec;
        currentDurationSec_ = durationSec;
    }

    pcmRing_.clear();
    stopRequested_.store(false, std::memory_order_release);
    paused_.store(false, std::memory_order_release);
    pauseCmdPending_.store(false, std::memory_order_release);
    seekRequestEpoch_.store(0, std::memory_order_release);
    seekAckDecodeEpoch_.store(0, std::memory_order_release);
    seekAckOutputEpoch_.store(0, std::memory_order_release);
    abLastTriggerEpoch_.store(UINT64_MAX, std::memory_order_release);
    needNextFiredForSegId_.store(UINT64_MAX, std::memory_order_release); // never auto-advance a live remix
    decodeEof_.store(false, std::memory_order_release);
    outputReopenRequested_.store(false, std::memory_order_release);
    currentPosSec_.store(0.0, std::memory_order_relaxed);
    totalOutputFrames_.store(0, std::memory_order_relaxed);

    notifyState(PlaybackState::Playing);
    decodeThread_ = std::thread(&PlaybackEngine::decodeLoop, this);
    outputThread_ = std::thread(&PlaybackEngine::outputLoop, this);
    return true;
}

bool PlaybackEngine::queueNextGapless(const std::string& path,
                                      const TrackReplayGainInfo& rg,
                                      double startSec,
                                      double endSec) {
    return queueNextAutoMix(path, rg, startSec, endSec, AutoMixSpec{});
}

bool PlaybackEngine::queueNextAutoMix(const std::string& path,
                                      const TrackReplayGainInfo& rg,
                                      double startSec,
                                      double endSec,
                                      const AutoMixSpec& spec) {
    if (path.empty()) return false;
    std::lock_guard<std::mutex> lock(nextMutex_);
    pendingNextPath_ = path;
    pendingNextRg_ = rg;
    pendingNextStartSec_ = startSec;
    pendingNextEndSec_ = endSec;
    pendingAutoMix_ = spec;
    hasPendingNext_ = true;
    controlCv_.notify_all();
    return true;
}

void PlaybackEngine::play() {
    if (state_.load(std::memory_order_acquire) == PlaybackState::Paused) {
        paused_.store(false, std::memory_order_release);
        pauseCmdTarget_.store(false, std::memory_order_relaxed);
        pauseCmdPending_.store(true, std::memory_order_release);
        controlCv_.notify_all();
        notifyState(PlaybackState::Playing);
    }
}

void PlaybackEngine::pause() {
    if (state_.load(std::memory_order_acquire) == PlaybackState::Playing) {
        paused_.store(true, std::memory_order_release);
        pauseCmdTarget_.store(true, std::memory_order_relaxed);
        pauseCmdPending_.store(true, std::memory_order_release);
        controlCv_.notify_all();
        notifyState(PlaybackState::Paused);
    }
}

void PlaybackEngine::togglePlayPause() {
    const auto st = state_.load(std::memory_order_acquire);
    if (st == PlaybackState::Playing) pause();
    else if (st == PlaybackState::Paused) play();
}

void PlaybackEngine::stop() {
    const auto prev = state_.load(std::memory_order_acquire);
    stopWorkers();
    currentPosSec_.store(0.0, std::memory_order_relaxed);
    if (prev != PlaybackState::Stopped) {
        notifyState(PlaybackState::Stopped);
    }
}

void PlaybackEngine::seek(double seconds) {
    if (state_.load(std::memory_order_acquire) == PlaybackState::Stopped) return;
    seekTargetSec_.store(std::max(0.0, seconds), std::memory_order_release);
    seekRequestEpoch_.fetch_add(1, std::memory_order_release);
    controlCv_.notify_all();
}

void PlaybackEngine::setAbLoop(double aSec, double bSec) {
    if (bSec > aSec + 0.05) {
        abA_.store(std::max(0.0, aSec), std::memory_order_relaxed);
        abB_.store(bSec, std::memory_order_relaxed);
        abLastTriggerEpoch_.store(UINT64_MAX, std::memory_order_release);
        abActive_.store(true, std::memory_order_release);
    } else {
        clearAbLoop();
    }
}

void PlaybackEngine::clearAbLoop() {
    abActive_.store(false, std::memory_order_release);
    abA_.store(0.0, std::memory_order_relaxed);
    abB_.store(0.0, std::memory_order_relaxed);
    abLastTriggerEpoch_.store(UINT64_MAX, std::memory_order_release);
}

void PlaybackEngine::abLoopState(bool& active, double& aSec, double& bSec) const {
    active = abActive_.load(std::memory_order_acquire);
    aSec = abA_.load(std::memory_order_relaxed);
    bSec = abB_.load(std::memory_order_relaxed);
}

PlaybackStateSnapshot PlaybackEngine::stateSnapshot() const {
    PlaybackStateSnapshot snap;
    snap.state = state_.load(std::memory_order_acquire);
    snap.positionSec = currentPosSec_.load(std::memory_order_relaxed);
    snap.bitPerfectActive = bitPerfectActive_.load(std::memory_order_relaxed);
    snap.latencyMs = latencyMs_.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        snap.currentPath = currentPath_;
        snap.durationSec = currentDurationSec_;
        snap.sourceFormat = currentSrcFmt_;
        snap.outputFormat = currentOutFmt_;
    }
    {
        std::lock_guard<std::mutex> lock(controlMutex_);
        snap.outputBackend = backendName_;
        snap.outputDevice = deviceId_;
    }
    snap.autoMixActive = autoMixActive_.load(std::memory_order_relaxed);
    snap.autoMixProgress = autoMixProgress_.load(std::memory_order_relaxed);
    return snap;
}

MeterSnapshot PlaybackEngine::meterSnapshot() {
    return dsp_.meterSnapshot();
}

SignalPathSnapshot PlaybackEngine::signalPathSnapshot() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return lastSignalPath_;
}

ConvolverInfo PlaybackEngine::convolverInfo() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return lastConvolverInfo_;
}

void PlaybackEngine::populateSignalPathTelemetry(SignalPathSnapshot& snap) const {
    if (!output_) return;
    snap.latencyMs = output_->latencyMs();
    snap.xruns = output_->xrunCount();
    snap.mixerControlName = output_->activeMixerName();
    snap.hardwareVolumeActive = hwVolumeActive_.load(std::memory_order_relaxed);
    if (snap.hardwareVolumeActive) {
        double db = 0.0;
        bool muted = false;
        if (output_->getHardwareVolumeDb(db, muted)) {
            snap.hardwareVolumeDb = db;
        }
    }
    const int cardIdx = output_->activeCardIndex();
    if (cardIdx >= 0) {
        const DacProfile profile = dac::detectAlsaCardProfile(cardIdx);
        snap.dacModel = profile.modelName;
        snap.dacChip = profile.dacChip;
    }
}

bool PlaybackEngine::reopenOutputForFormat(const StreamFormat& srcFmt, const DspConfig& dspCfg) {
    std::string backend, devId;
    uint32_t bufMs = 100;
    bool useCustom = false;
    {
        std::lock_guard<std::mutex> lock(controlMutex_);
        backend = backendName_;
        devId = deviceId_;
        bufMs = bufferMs_;
        useCustom = usingCustomOutput_;
        if (useCustom && !output_ && customOutput_) {
            output_ = std::move(customOutput_);
        }
    }

    // Reserve ALSA hardware card via D-Bus ReserveDevice1 before opening hw: so PipeWire yields cleanly.
    const bool isExclusiveAlsaHw = (backend == "ALSA" && devId.rfind("hw:", 0) == 0);
    const int targetCard = isExclusiveAlsaHw ? parseAlsaCardFromDeviceId(devId) : -1;
    if (reservedCardIndex_ >= 0 && reservedCardIndex_ != targetCard) {
        const int oldCard = reservedCardIndex_;
        reservedCardIndex_ = -1;
        if (onReleaseAlsaCard) onReleaseAlsaCard(oldCard);
    }

    if (useCustom && output_) {
        output_->close();
    } else {
        if (output_) output_->close();
        output_ = createOutput(backend);
    }

    if (targetCard >= 0 && reservedCardIndex_ != targetCard) {
        if (onReserveAlsaCard && onReserveAlsaCard(targetCard)) {
            reservedCardIndex_ = targetCard;
        }
    }

    StreamFormat desired = srcFmt;
    DspConfig effectiveCfg = dspCfg;
    bool dsdFallbackNotice = false;
    const bool isPipeWire = (backend == "PipeWire");

    if (!dspCfg.bitPerfectMode && dspCfg.dsdOutput.mode != DsdOutputMode::Off) {
        if (!isExclusiveAlsaHw) {
            effectiveCfg.dsdOutput.mode = DsdOutputMode::Off;
            dsdFallbackNotice = true;
            desired.sampleRate = SoxrResampler64::computeTargetRate(srcFmt.sampleRate, dspCfg.resampler, 384000);
            desired.sampleFormat = isPipeWire ? SampleFormat::Float32 : SampleFormat::S32LE;
        } else {
            desired.sampleRate = DsdModulator64::outputRateForMode(dspCfg.dsdOutput.mode);
            desired.sampleFormat = DsdModulator64::isNativeMode(dspCfg.dsdOutput.mode)
                ? SampleFormat::DsdU32BE
                : SampleFormat::S32LE;
        }
    } else if (!dspCfg.bitPerfectMode) {
        desired.sampleRate = SoxrResampler64::computeTargetRate(
            srcFmt.sampleRate, dspCfg.resampler, isExclusiveAlsaHw ? 768000 : 384000);
        if (isPipeWire) {
            desired.sampleFormat = SampleFormat::Float32;
        } else if (desired.sampleFormat == SampleFormat::Float64 || desired.sampleFormat == SampleFormat::Unknown) {
            desired.sampleFormat = SampleFormat::S32LE;
        }
    } else {
        if (desired.sampleFormat == SampleFormat::Float64 || desired.sampleFormat == SampleFormat::Unknown) {
            desired.sampleFormat = SampleFormat::S32LE;
        }
    }

    StreamFormat actual{};
    std::string err;
    if (!output_->open(devId, desired, actual, bufMs, &err)) {
        if (!dspCfg.bitPerfectMode && effectiveCfg.dsdOutput.mode != DsdOutputMode::Off) {
            effectiveCfg.dsdOutput.mode = DsdOutputMode::Off;
            desired = srcFmt;
            desired.sampleFormat = isPipeWire ? SampleFormat::Float32 : SampleFormat::S32LE;
            if (!output_->open(devId, desired, actual, bufMs, &err)) {
                if (onError) onError(err.empty() ? "Failed to open audio output device." : err);
                return false;
            }
            if (onError) onError("Selected device rejected DSD mode — fell back to 64-bit PCM.");
        } else {
            if (onError) onError(err.empty() ? "Failed to open audio output device." : err);
            return false;
        }
    } else if (dsdFallbackNotice && onError) {
        onError("DSD/DoP requires direct ALSA hw: DAC output — playing 64-bit PCM safely.");
    }

    const bool hwVol = output_->hasHardwareVolume() && isExclusiveAlsaHw;
    hwVolumeActive_.store(hwVol, std::memory_order_relaxed);
    if (hwVol) {
        output_->setHardwareVolumeDb(dspCfg.volumeDb, dspCfg.mute);
    }

    TrackReplayGainInfo activeRg{};
    {
        std::lock_guard<std::mutex> lock(segMutex_);
        if (!segments_.empty()) activeRg = segments_.front().rg;
    }

    {
        std::lock_guard<std::mutex> lock(dspCfgMutex_);
        dsp_.configure(effectiveCfg, srcFmt, actual, activeRg, hwVol, isPipeWire);
        dsp_.resetState();
    }
    appliedDspGen_ = dspGen_.load(std::memory_order_acquire);
    bitPerfectActive_.store(dsp_.isBitPerfectActive(), std::memory_order_relaxed);
    latencyMs_.store(output_->latencyMs(), std::memory_order_relaxed);

    SignalPathSnapshot pathSnap = dsp_.buildSignalPath(output_->backendName(), devId);
    populateSignalPathTelemetry(pathSnap);
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentSrcFmt_ = srcFmt;
        currentOutFmt_ = actual;
        lastSignalPath_ = std::move(pathSnap);
        lastConvolverInfo_ = dsp_.convolverInfo();
    }
    return true;
}

void PlaybackEngine::decodeLoop() {
    // Live custom source fast path (e.g. 4-stem RemixEngine with <50 ms ring cap)
    {
        bool isCustom = false;
        StreamFormat cFmt;
        double cDur = 0.0;
        std::string cLabel;
        std::function<size_t(double*, size_t)> rFn;
        std::function<void(double)> sFn;
        {
            std::lock_guard<std::mutex> lock(nextMutex_);
            isCustom = usingCustomSource_;
            if (isCustom) {
                cFmt = customSrcFmt_;
                cDur = customSrcDurSec_;
                cLabel = customSrcLabel_;
                rFn = customReadFn_;
                sFn = customSeekFn_;
            }
        }
        if (isCustom && rFn) {
            constexpr size_t kChunk = 512;
            constexpr size_t kMaxRingFrames = 2048; // ~46 ms @ 44.1/48 kHz for live remix responsiveness
            std::vector<double> buf(kChunk * cFmt.channels);
            {
                std::lock_guard<std::mutex> lock(segMutex_);
                TrackSegment seg;
                seg.segmentId = nextSegmentId_++;
                seg.path = cLabel;
                seg.format = cFmt;
                seg.durationSec = cDur;
                seg.startSampleFrame = 0;
                seg.endSampleFrame = 0;
                segments_.push_back(std::move(seg));
            }
            uint64_t seenEpoch = 0;
            bool atEof = false;
            decodeEof_.store(false, std::memory_order_release);

            while (!stopRequested_.load(std::memory_order_acquire)) {
                const uint64_t reqEpoch = seekRequestEpoch_.load(std::memory_order_acquire);
                if (reqEpoch != seenEpoch) {
                    const double target = seekTargetSec_.load(std::memory_order_acquire);
                    if (sFn) sFn(target);
                    atEof = false;
                    decodeEof_.store(false, std::memory_order_release);
                    seenEpoch = reqEpoch;
                    // Park and let outputThread_ clear ring, flush output, and reset DSP safely.
                    seekAckDecodeEpoch_.store(reqEpoch, std::memory_order_release);
                    controlCv_.notify_all();
                    std::unique_lock<std::mutex> lk(controlMutex_);
                    controlCv_.wait_for(lk, std::chrono::milliseconds(50), [&] {
                        return stopRequested_.load(std::memory_order_acquire)
                            || seekAckOutputEpoch_.load(std::memory_order_acquire) >= reqEpoch
                            || seekRequestEpoch_.load(std::memory_order_acquire) != reqEpoch;
                    });
                    if (seekAckOutputEpoch_.load(std::memory_order_acquire) >= reqEpoch) {
                        std::lock_guard<std::mutex> lock(segMutex_);
                        decodeFrameCursor_ = 0;
                    }
                    continue;
                }

                if (atEof) {
                    std::unique_lock<std::mutex> lk(controlMutex_);
                    controlCv_.wait_for(lk, std::chrono::milliseconds(250), [&] {
                        return stopRequested_.load(std::memory_order_acquire)
                            || seekRequestEpoch_.load(std::memory_order_acquire) != seenEpoch;
                    });
                    continue;
                }

                const size_t curFrames = pcmRing_.availableRead() / cFmt.channels;
                if (curFrames >= kMaxRingFrames || pcmRing_.availableWrite() < kChunk * cFmt.channels) {
                    std::unique_lock<std::mutex> lk(controlMutex_);
                    controlCv_.wait_for(lk, std::chrono::milliseconds(4), [&] {
                        return stopRequested_.load(std::memory_order_acquire)
                            || seekRequestEpoch_.load(std::memory_order_acquire) != seenEpoch;
                    });
                    continue;
                }

                const size_t got = rFn(buf.data(), kChunk);
                if (got == 0) {
                    {
                        std::lock_guard<std::mutex> lock(segMutex_);
                        if (!segments_.empty()) segments_.back().endSampleFrame = decodeFrameCursor_;
                    }
                    decodeEof_.store(true, std::memory_order_release);
                    atEof = true;
                    continue;
                }
                pcmRing_.push(buf.data(), got * cFmt.channels);
                {
                    std::lock_guard<std::mutex> lock(segMutex_);
                    decodeFrameCursor_ += got;
                }
            }
            return;
        }
    }

    std::unique_ptr<AudioDecoder> decA;
    std::unique_ptr<AudioDecoder> decB;
    uint64_t decASegId = 0;
    TrackSegment decBMeta{};
    std::string decAPath;
    double decAStartSec = 0.0, decAEndSec = 0.0;
    bool xfadeActive = false;
    uint64_t xfadePos = 0;
    uint64_t xfadeTotal = 0;
    AutoMixTransition autoMix;
    double autoMixEntryB = 0.0;
    TrackSegment autoMixBMeta{};
    std::string autoMixBPath;
    double autoMixBStartSec = 0.0, autoMixBEndSec = 0.0;

    constexpr size_t kChunkFrames = 2048;
    std::vector<double> bufA;
    std::vector<double> bufB;
    uint64_t seenEpoch = 0;

    auto openDecoder = [&](std::unique_ptr<AudioDecoder>& dstDec,
                           const std::string& path,
                           const TrackReplayGainInfo& rg,
                           double startSec,
                           double endSec,
                           TrackSegment& outSeg) -> bool {
        auto dec = std::make_unique<AudioDecoder>();
        std::string err;
        if (!dec->open(path, &err, startSec, endSec)) {
            if (onError) onError(err);
            return false;
        }
        TrackReplayGainInfo mergedRg = rg;
        if (!mergedRg.hasTrackGain && dec->replayGain().hasTrackGain) {
            mergedRg.hasTrackGain = true;
            mergedRg.trackGainDb = dec->replayGain().trackGainDb;
            mergedRg.trackPeak = dec->replayGain().trackPeak;
        }
        if (!mergedRg.hasAlbumGain && dec->replayGain().hasAlbumGain) {
            mergedRg.hasAlbumGain = true;
            mergedRg.albumGainDb = dec->replayGain().albumGainDb;
            mergedRg.albumPeak = dec->replayGain().albumPeak;
        }

        outSeg = {};
        outSeg.path = path;
        outSeg.format = dec->format();
        outSeg.rg = mergedRg;
        outSeg.startSec = startSec;
        outSeg.endSec = endSec;
        outSeg.durationSec = dec->durationSeconds();
        dstDec = std::move(dec);
        return true;
    };

    auto pushSegmentMeta = [&](TrackSegment seg) -> uint64_t {
        std::lock_guard<std::mutex> lock(segMutex_);
        seg.segmentId = nextSegmentId_++;
        seg.startSampleFrame = decodeFrameCursor_;
        seg.endSampleFrame = 0;
        const uint64_t id = seg.segmentId;
        segments_.push_back(std::move(seg));
        return id;
    };

    while (!stopRequested_.load(std::memory_order_acquire)) {
        // Coordinated seek handshake (outputThread_ exclusively clears pcmRing_ and flushes output)
        const uint64_t reqEpoch = seekRequestEpoch_.load(std::memory_order_acquire);
        if (reqEpoch != seenEpoch) {
            const double target = seekTargetSec_.load(std::memory_order_acquire);
            seenEpoch = reqEpoch;

            // Cancel any in-flight crossfade or AutoMix transition
            decB.reset();
            xfadeActive = false;
            xfadePos = 0;
            xfadeTotal = 0;
            autoMix.reset();
            autoMixActive_.store(false, std::memory_order_relaxed);
            autoMixProgress_.store(0.0, std::memory_order_relaxed);

            TrackSegment activeMeta{};
            uint64_t activeId = 0;
            {
                std::lock_guard<std::mutex> lock(segMutex_);
                activeId = activeSegId_;
                activeMeta = activeSegMeta_;
            }

            // If we already prebuffered Track 2 while Track 1 is still active, reopen Track 1!
            if (activeId != 0 && decASegId != activeId && !activeMeta.path.empty()) {
                TrackSegment reopened;
                if (openDecoder(decA, activeMeta.path, activeMeta.rg,
                                activeMeta.startSec, activeMeta.endSec, reopened)) {
                    decASegId = activeId;
                    bufA.resize(kChunkFrames * decA->format().channels);
                }
            }

            if (decA && decA->isOpen()) {
                decA->seekSeconds(target);
            }

            decodeEof_.store(false, std::memory_order_release);
            needNextFiredForSegId_.store(0, std::memory_order_release);

            // Signal outputThread_ that decodeThread_ is parked and wait for outputThread_ to clear/flush
            seekAckDecodeEpoch_.store(reqEpoch, std::memory_order_release);
            controlCv_.notify_all();
            std::unique_lock<std::mutex> lk(controlMutex_);
            controlCv_.wait_for(lk, std::chrono::milliseconds(100), [&] {
                return stopRequested_.load(std::memory_order_acquire)
                    || seekAckOutputEpoch_.load(std::memory_order_acquire) >= reqEpoch
                    || seekRequestEpoch_.load(std::memory_order_acquire) != reqEpoch;
            });
            if (seekAckOutputEpoch_.load(std::memory_order_acquire) >= reqEpoch) {
                std::lock_guard<std::mutex> lock(segMutex_);
                decodeFrameCursor_ = 0;
            }
            continue;
        }

        // Open next track if Deck A is empty
        if (!decA || !decA->isOpen()) {
            if (decB && decB->isOpen()) {
                decA = std::move(decB);
                decB.reset();
                decBMeta.startSampleFrame = 0;
                decASegId = pushSegmentMeta(std::move(decBMeta));
                bufA.resize(kChunkFrames * decA->format().channels);
                decodeEof_.store(false, std::memory_order_release);
            } else {
                std::string nextPath;
                TrackReplayGainInfo nextRg;
                double nextStart = 0.0, nextEnd = 0.0;
                {
                    std::lock_guard<std::mutex> lock(nextMutex_);
                    if (hasPendingNext_) {
                        nextPath = std::move(pendingNextPath_);
                        nextRg = pendingNextRg_;
                        nextStart = pendingNextStartSec_;
                        nextEnd = pendingNextEndSec_;
                        hasPendingNext_ = false;
                    }
                }
                if (!nextPath.empty()) {
                    TrackSegment newSeg;
                    if (openDecoder(decA, nextPath, nextRg, nextStart, nextEnd, newSeg)) {
                        decAPath = newSeg.path;
                        decAStartSec = newSeg.startSec;
                        decAEndSec = newSeg.endSec;
                        decASegId = pushSegmentMeta(std::move(newSeg));
                        bufA.resize(kChunkFrames * decA->format().channels);
                        decodeEof_.store(false, std::memory_order_release);
                    } else {
                        decodeEof_.store(true, std::memory_order_release);
                        break;
                    }
                } else {
                    decodeEof_.store(true, std::memory_order_release);
                    std::unique_lock<std::mutex> lk(controlMutex_);
                    controlCv_.wait_for(lk, std::chrono::milliseconds(20), [&] {
                        return stopRequested_.load(std::memory_order_acquire)
                            || seekRequestEpoch_.load(std::memory_order_acquire) != seenEpoch;
                    });
                    continue;
                }
            }
        }

        const uint32_t ch = decA->format().channels;
        if (pcmRing_.availableWrite() < kChunkFrames * ch) {
            std::unique_lock<std::mutex> lk(controlMutex_);
            controlCv_.wait_for(lk, std::chrono::milliseconds(4), [&] {
                return stopRequested_.load(std::memory_order_acquire)
                    || seekRequestEpoch_.load(std::memory_order_acquire) != seenEpoch;
            });
            continue;
        }

        // Active Playlist Stem/DSP Auto-Mix transition streaming into pcmRing_
        if (autoMix.isActive()) {
            double prog = 0.0;
            const size_t mixFrames = autoMix.process(bufA.data(), kChunkFrames, prog);
            autoMixProgress_.store(prog, std::memory_order_relaxed);
            if (mixFrames > 0) {
                pcmRing_.push(bufA.data(), mixFrames * ch);
                std::lock_guard<std::mutex> lock(segMutex_);
                decodeFrameCursor_ += mixFrames;
            }
            if (mixFrames == 0 || prog >= 1.0) {
                const double resumeB = autoMixEntryB + autoMix.consumedBSeconds();
                autoMix.reset();
                autoMixActive_.store(false, std::memory_order_relaxed);
                autoMixProgress_.store(0.0, std::memory_order_relaxed);
                {
                    std::lock_guard<std::mutex> lock(segMutex_);
                    if (!segments_.empty()) segments_.back().endSampleFrame = decodeFrameCursor_;
                }
                decA->close();
                decA.reset();
                TrackSegment handoff;
                if (openDecoder(decA, autoMixBPath, autoMixBMeta.rg, autoMixBStartSec, autoMixBEndSec, handoff)) {
                    if (resumeB > 0.05 && resumeB < decA->durationSeconds()) {
                        decA->seekSeconds(resumeB);
                    }
                    decAPath = handoff.path;
                    decAStartSec = handoff.startSec;
                    decAEndSec = handoff.endSec;
                    decASegId = pushSegmentMeta(std::move(handoff));
                    bufA.resize(kChunkFrames * decA->format().channels);
                }
            }
            continue;
        }

        const DspConfig liveCfg = dspConfig();
        const double xfadeSec = (!bitPerfectActive_.load(std::memory_order_relaxed) && liveCfg.crossfadeSec > 0.01)
            ? liveCfg.crossfadeSec : 0.0;

        double pendingAmDur = 0.0;
        {
            std::lock_guard<std::mutex> lock(nextMutex_);
            if (hasPendingNext_ && pendingAutoMix_.enabled) pendingAmDur = pendingAutoMix_.durationSec;
        }

        // Preload request: fire once per segmentId (~4s, xfade+2s, or automix+4s before EOF)
        const double dur = decA->durationSeconds();
        const double preloadLead = std::max({4.0, xfadeSec + 2.0, pendingAmDur > 0.0 ? (pendingAmDur + 4.0) : 0.0});
        if (dur > 0.0 && needNextFiredForSegId_.load(std::memory_order_relaxed) != decASegId) {
            const double remain = dur - decA->currentSeconds();
            if (remain <= preloadLead) {
                needNextFiredForSegId_.store(decASegId, std::memory_order_release);
                if (onNeedNextTrack) onNeedNextTrack();
            }
        }

        // Trigger Playlist Stem/DSP Auto-Mix when queued and not in Bit-Perfect mode
        if (!bitPerfectActive_.load(std::memory_order_relaxed) && !xfadeActive && pendingAmDur > 0.0 && dur > 1.5) {
            std::string nextPath;
            TrackReplayGainInfo nextRg;
            double nextStart = 0.0, nextEnd = 0.0;
            AutoMixSpec spec;
            bool haveAm = false;
            {
                std::lock_guard<std::mutex> lock(nextMutex_);
                if (hasPendingNext_ && pendingAutoMix_.enabled) {
                    nextPath = pendingNextPath_;
                    nextRg = pendingNextRg_;
                    nextStart = pendingNextStartSec_;
                    nextEnd = pendingNextEndSec_;
                    spec = pendingAutoMix_;
                    haveAm = true;
                }
            }
            if (haveAm) {
                const double startA = (spec.transitionStartA >= 0.0)
                    ? spec.transitionStartA
                    : AutoMixTransition::computeTransitionStartA(dur, spec.firstBeatA, spec.bpmA, spec.durationSec);
                if (decA->currentSeconds() >= startA) {
                    {
                        std::lock_guard<std::mutex> lock(nextMutex_);
                        hasPendingNext_ = false;
                        pendingNextPath_.clear();
                        pendingAutoMix_ = {};
                    }
                    autoMixEntryB = std::max(0.0, spec.entryOffsetB);
                    autoMixBPath = nextPath;
                    autoMixBStartSec = nextStart;
                    autoMixBEndSec = nextEnd;
                    autoMixBMeta = {};
                    autoMixBMeta.rg = nextRg;
                    if (autoMix.begin(spec, decA->format().sampleRate, ch,
                                      decAPath, decAStartSec, decAEndSec, decA->currentSeconds(),
                                      nextPath, nextStart, nextEnd)) {
                        autoMixActive_.store(true, std::memory_order_relaxed);
                        autoMixProgress_.store(0.0, std::memory_order_relaxed);
                        continue;
                    }
                }
            }
        }

        // Start true equal-power overlapping crossfade into Deck B when matching format & within xfadeSec of EOF
        if (!xfadeActive && xfadeSec > 0.01 && dur > xfadeSec * 1.5
            && (dur - decA->currentSeconds()) <= xfadeSec) {
            std::string nextPath;
            TrackReplayGainInfo nextRg;
            double nextStart = 0.0, nextEnd = 0.0;
            bool haveNext = false;
            {
                std::lock_guard<std::mutex> lock(nextMutex_);
                if (hasPendingNext_) {
                    nextPath = pendingNextPath_;
                    nextRg = pendingNextRg_;
                    nextStart = pendingNextStartSec_;
                    nextEnd = pendingNextEndSec_;
                    haveNext = true;
                }
            }
            if (haveNext && !decB) {
                TrackSegment candidate;
                if (openDecoder(decB, nextPath, nextRg, nextStart, nextEnd, candidate)) {
                    {
                        std::lock_guard<std::mutex> lock(nextMutex_);
                        hasPendingNext_ = false;
                        pendingNextPath_.clear();
                    }
                    decBMeta = std::move(candidate);
                    if (decB->format().sampleRate == decA->format().sampleRate
                        && decB->format().channels == decA->format().channels
                        && decB->format().bitsPerSample == decA->format().bitsPerSample) {
                        bufB.resize(kChunkFrames * ch);
                        xfadeActive = true;
                        xfadePos = 0;
                        xfadeTotal = std::max<uint64_t>(
                            1, static_cast<uint64_t>(xfadeSec * decA->format().sampleRate));
                    }
                }
            }
        }

        const size_t framesA = decA->readFrames(bufA.data(), kChunkFrames);
        if (xfadeActive && decB && decB->isOpen()) {
            const size_t pullB = (framesA > 0) ? framesA : kChunkFrames;
            const size_t framesB = decB->readFrames(bufB.data(), pullB);
            const size_t mixFrames = std::max(framesA, framesB);
            if (mixFrames == 0) {
                xfadeActive = false;
                decA->close();
                decA.reset();
                decB->close();
                decB.reset();
                continue;
            }
            for (size_t i = 0; i < mixFrames; ++i) {
                const double t = std::clamp(
                    static_cast<double>(xfadePos + i) / static_cast<double>(xfadeTotal), 0.0, 1.0);
                constexpr double kHalfPi = 1.5707963267948966;
                const double gOut = std::cos(t * kHalfPi);
                const double gIn = std::sin(t * kHalfPi);
                for (uint32_t c = 0; c < ch; ++c) {
                    const double sA = (i < framesA) ? bufA[i * ch + c] : 0.0;
                    const double sB = (i < framesB) ? bufB[i * ch + c] : 0.0;
                    bufA[i * ch + c] = sA * gOut + sB * gIn;
                }
            }
            xfadePos += mixFrames;
            pcmRing_.push(bufA.data(), mixFrames * ch);
            {
                std::lock_guard<std::mutex> lock(segMutex_);
                decodeFrameCursor_ += mixFrames;
            }
            if (framesA == 0 || xfadePos >= xfadeTotal) {
                // Hand off seamlessly to Deck B as the active segment
                {
                    std::lock_guard<std::mutex> lock(segMutex_);
                    if (!segments_.empty()) segments_.back().endSampleFrame = decodeFrameCursor_;
                }
                decA->close();
                decA = std::move(decB);
                decB.reset();
                decASegId = pushSegmentMeta(std::move(decBMeta));
                bufA.resize(kChunkFrames * decA->format().channels);
                xfadeActive = false;
                xfadePos = 0;
                xfadeTotal = 0;
            }
            continue;
        }

        if (framesA == 0) {
            {
                std::lock_guard<std::mutex> lock(segMutex_);
                if (!segments_.empty()) segments_.back().endSampleFrame = decodeFrameCursor_;
            }
            decA->close();
            decA.reset();
            if (needNextFiredForSegId_.load(std::memory_order_relaxed) != decASegId) {
                needNextFiredForSegId_.store(decASegId, std::memory_order_release);
                if (onNeedNextTrack) onNeedNextTrack();
            }
            continue;
        }

        pcmRing_.push(bufA.data(), framesA * ch);
        {
            std::lock_guard<std::mutex> lock(segMutex_);
            decodeFrameCursor_ += framesA;
        }
    }

    if (decA) decA->close();
    if (decB) decB->close();
    autoMix.reset();
    autoMixActive_.store(false, std::memory_order_relaxed);
    autoMixProgress_.store(0.0, std::memory_order_relaxed);
}

void PlaybackEngine::outputLoop() {
    constexpr size_t kBlockFrames = 1024;
    std::vector<double> inBuf;
    std::vector<uint8_t> outBytes;
    bool outputReady = false;
    StreamFormat activeFmt{};
    uint64_t activeSegId = 0;
    TrackReplayGainInfo activeRg{};
    uint64_t activeEndFrame = 0;
    uint64_t silenceRunFrames = 0;
    uint64_t handledSeekEpoch = 0;

    while (!stopRequested_.load(std::memory_order_acquire)) {
        // Apply serialized pause/play commands exclusively on outputThread_
        if (pauseCmdPending_.exchange(false, std::memory_order_acq_rel)) {
            if (output_) output_->pause(pauseCmdTarget_.load(std::memory_order_relaxed));
        }

        // Handle coordinated seek handshake even while paused so decodeThread_ never stalls
        const uint64_t decAck = seekAckDecodeEpoch_.load(std::memory_order_acquire);
        if (decAck > handledSeekEpoch) {
            const double target = seekTargetSec_.load(std::memory_order_acquire);
            pcmRing_.clear();
            {
                std::lock_guard<std::mutex> lock(dspCfgMutex_);
                dsp_.resetState();
            }
            if (output_) output_->flush();
            {
                std::lock_guard<std::mutex> lock(segMutex_);
                if (!segments_.empty()) {
                    TrackSegment active = segments_.front();
                    segments_.clear();
                    active.startSampleFrame = 0;
                    active.endSampleFrame = 0;
                    segments_.push_back(std::move(active));
                }
                outputSrcFrameCursor_ = 0;
                activeSegStartFrame_ = 0;
                seekBaseSec_ = target;
            }
            silenceRunFrames = 0;
            currentPosSec_.store(target, std::memory_order_relaxed);
            handledSeekEpoch = decAck;
            seekAckOutputEpoch_.store(decAck, std::memory_order_release);
            controlCv_.notify_all();
        }

        if (paused_.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        TrackSegment frontSeg{};
        bool haveSeg = false;
        {
            std::lock_guard<std::mutex> lock(segMutex_);
            if (!segments_.empty()) {
                frontSeg = segments_.front();
                haveSeg = true;
            }
        }
        if (!haveSeg) {
            if (decodeEof_.load(std::memory_order_acquire)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
            continue;
        }

        const bool trackChanged = (activeSegId != frontSeg.segmentId);
        const bool formatChanged = (!activeFmt.isValid()
                                    || activeFmt.sampleRate != frontSeg.format.sampleRate
                                    || activeFmt.channels != frontSeg.format.channels
                                    || activeFmt.bitsPerSample != frontSeg.format.bitsPerSample
                                    || activeFmt.sampleFormat != frontSeg.format.sampleFormat);

        activeEndFrame = frontSeg.endSampleFrame;

        if (trackChanged || !outputReady || outputReopenRequested_.exchange(false, std::memory_order_acq_rel)) {
            const DspConfig cfg = dspConfig();
            const bool needReopen = !outputReady || formatChanged || !trackChanged;
            if (needReopen) {
                if (outputReady && output_) {
                    std::lock_guard<std::mutex> lock(dspCfgMutex_);
                    if (dsp_.flush(outBytes) > 0) {
                        const size_t bps = bytesPerSample(output_->actualFormat().sampleFormat);
                        if (bps > 0 && activeFmt.channels > 0) {
                            output_->write(outBytes.data(), outBytes.size() / (activeFmt.channels * bps));
                        }
                    }
                    output_->drain();
                }
                if (!reopenOutputForFormat(frontSeg.format, cfg)) {
                    stopRequested_.store(true, std::memory_order_release);
                    break;
                }
                outputReady = true;
            } else {
                const bool isPw = (output_->backendName() == "PipeWire");
                const bool hwVol = hwVolumeActive_.load(std::memory_order_relaxed);
                {
                    std::lock_guard<std::mutex> lock(dspCfgMutex_);
                    dsp_.configure(cfg, frontSeg.format, output_->actualFormat(), frontSeg.rg, hwVol, isPw);
                }
                appliedDspGen_ = dspGen_.load(std::memory_order_acquire);
                bitPerfectActive_.store(dsp_.isBitPerfectActive(), std::memory_order_relaxed);
                SignalPathSnapshot pathSnap = dsp_.buildSignalPath(output_->backendName(), deviceId_);
                populateSignalPathTelemetry(pathSnap);
                std::lock_guard<std::mutex> slock(stateMutex_);
                lastSignalPath_ = std::move(pathSnap);
                lastConvolverInfo_ = dsp_.convolverInfo();
            }

            if (trackChanged) {
                activeSegId = frontSeg.segmentId;
                activeFmt = frontSeg.format;
                activeRg = frontSeg.rg;
                {
                    std::lock_guard<std::mutex> lock(segMutex_);
                    activeSegId_ = frontSeg.segmentId;
                    activeSegMeta_ = frontSeg;
                    activeSegStartFrame_ = frontSeg.startSampleFrame;
                }
                inBuf.resize(kBlockFrames * activeFmt.channels);

                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    currentPath_ = frontSeg.path;
                    currentSegStartSec_ = frontSeg.startSec;
                    currentSegEndSec_ = frontSeg.endSec;
                    currentSrcFmt_ = frontSeg.format;
                    currentDurationSec_ = frontSeg.durationSec;
                }
                if (onTrackStarted) onTrackStarted(frontSeg.path);
            }
        }

        // Apply pending hardware DAC mixer volume update (zero PCM alteration!)
        {
            bool dirty = false;
            double vDb = 0.0;
            bool vMuted = false;
            {
                std::lock_guard<std::mutex> hlock(hwVolMutex_);
                if (hwVolDirty_) {
                    dirty = true;
                    vDb = hwVolDb_;
                    vMuted = hwMuted_;
                    hwVolDirty_ = false;
                }
            }
            if (dirty && output_ && output_->hasHardwareVolume()) {
                output_->setHardwareVolumeDb(vDb, vMuted);
            }
        }

        // Apply live DSP updates without reopening output
        const uint64_t gen = dspGen_.load(std::memory_order_acquire);
        if (gen != appliedDspGen_) {
            const DspConfig cfg = dspConfig();
            const bool isPw = (output_->backendName() == "PipeWire");
            const bool hwVol = hwVolumeActive_.load(std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lock(dspCfgMutex_);
                dsp_.configure(cfg, activeFmt, output_->actualFormat(), activeRg, hwVol, isPw);
            }
            appliedDspGen_ = gen;
            bitPerfectActive_.store(dsp_.isBitPerfectActive(), std::memory_order_relaxed);
            SignalPathSnapshot pathSnap = dsp_.buildSignalPath(output_->backendName(), deviceId_);
            populateSignalPathTelemetry(pathSnap);
            std::lock_guard<std::mutex> lock(stateMutex_);
            lastSignalPath_ = std::move(pathSnap);
            lastConvolverInfo_ = dsp_.convolverInfo();
        }

        // Compute how many frames belong to the current track segment
        size_t framesToRead = kBlockFrames;
        if (activeEndFrame > 0) {
            if (outputSrcFrameCursor_ >= activeEndFrame) {
                bool popped = false;
                {
                    std::lock_guard<std::mutex> lock(segMutex_);
                    if (segments_.size() > 1) {
                        segments_.pop_front();
                        seekBaseSec_ = 0.0;
                        popped = true;
                    } else if (decodeEof_.load(std::memory_order_acquire)) {
                        segments_.pop_front();
                        popped = false;
                    }
                }
                if (popped) continue;
                if (decodeEof_.load(std::memory_order_acquire) && pcmRing_.availableRead() == 0) {
                    break;
                }
            } else {
                const uint64_t remain = activeEndFrame - outputSrcFrameCursor_;
                framesToRead = static_cast<size_t>(std::min<uint64_t>(kBlockFrames, remain));
            }
        }

        const size_t ch = activeFmt.channels;
        const size_t availFrames = pcmRing_.availableRead() / ch;
        if (availFrames == 0) {
            if (decodeEof_.load(std::memory_order_acquire)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            continue;
        }

        const size_t pullFrames = std::min(availFrames, framesToRead);
        const size_t gotSamples = pcmRing_.pop(inBuf.data(), pullFrames * ch);
        const size_t gotFrames = gotSamples / ch;
        if (gotFrames == 0) continue;

        // Skip Silence detection (active when enabled & not Bit-Perfect)
        const DspConfig liveCfg = dspConfig();
        if (liveCfg.skipSilence.enabled && !bitPerfectActive_.load(std::memory_order_relaxed)
            && activeFmt.sampleRate > 0) {
            double blkPeak = 0.0;
            for (size_t i = 0; i < gotSamples; ++i) {
                const double a = std::abs(inBuf[i]);
                if (a > blkPeak) blkPeak = a;
            }
            const double threshLin = std::pow(10.0, liveCfg.skipSilence.thresholdDb / 20.0);
            if (blkPeak < threshLin) {
                silenceRunFrames += gotFrames;
                const uint64_t minFrames = static_cast<uint64_t>(
                    (liveCfg.skipSilence.minDurationMs * 0.001) * activeFmt.sampleRate);
                if (silenceRunFrames >= minFrames) {
                    outputSrcFrameCursor_ += gotFrames;
                    continue;
                }
            } else {
                silenceRunFrames = 0;
            }
        } else {
            silenceRunFrames = 0;
        }

        // Lock-free DSP process (meterSnapshot reads atomics + scopeMutex_ only)
        const size_t outFrames = dsp_.process(inBuf.data(), gotFrames, outBytes);

        if (outFrames > 0 && output_) {
            output_->write(outBytes.data(), outFrames);
            if (output_->deviceLost()) {
                paused_.store(true, std::memory_order_release);
                notifyState(PlaybackState::Paused);
                if (onError) onError("USB audio device disconnected");
                continue;
            }
            totalOutputFrames_.fetch_add(outFrames, std::memory_order_relaxed);
            latencyMs_.store(output_->latencyMs(), std::memory_order_relaxed);
        }

        outputSrcFrameCursor_ += gotFrames;
        double base = 0.0;
        uint64_t segStart = 0;
        {
            std::lock_guard<std::mutex> lock(segMutex_);
            base = seekBaseSec_;
            segStart = activeSegStartFrame_;
        }
        const double localPos = static_cast<double>(
            outputSrcFrameCursor_ >= segStart ? (outputSrcFrameCursor_ - segStart) : 0)
            / static_cast<double>(std::max<uint32_t>(1, activeFmt.sampleRate));
        const double rawPos = base + localPos;
        currentPosSec_.store(rawPos, std::memory_order_relaxed);

        // A-B Repeat Loop check (latency-compensated and debounced per seek epoch)
        if (abActive_.load(std::memory_order_acquire)) {
            const double bPos = abB_.load(std::memory_order_relaxed);
            const double aPos = abA_.load(std::memory_order_relaxed);
            const double audiblePos = rawPos - (latencyMs_.load(std::memory_order_relaxed) * 0.001);
            const uint64_t curReq = seekRequestEpoch_.load(std::memory_order_acquire);
            if (bPos > aPos + 0.05 && audiblePos >= bPos
                && handledSeekEpoch >= curReq
                && abLastTriggerEpoch_.load(std::memory_order_relaxed) != curReq) {
                abLastTriggerEpoch_.store(curReq, std::memory_order_relaxed);
                seek(aPos);
            }
        }
    }

    if (outputReady && output_) {
        std::lock_guard<std::mutex> lock(dspCfgMutex_);
        if (dsp_.flush(outBytes) > 0) {
            const size_t bps = bytesPerSample(output_->actualFormat().sampleFormat);
            const size_t ch = output_->actualFormat().channels;
            if (bps > 0 && ch > 0) {
                output_->write(outBytes.data(), outBytes.size() / (bps * ch));
            }
        }
        output_->drain();
    }

    const bool naturalEnd = !stopRequested_.load(std::memory_order_acquire);
    if (naturalEnd) {
        notifyState(PlaybackState::Stopped);
        if (onTrackEnded) onTrackEnded();
    }
}

} // namespace harmonious
