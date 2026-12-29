#include "harmonious/engine/PlaybackEngine.h"
#include "harmonious/decode/AudioDecoder.h"
#include "harmonious/output/AlsaOutput.h"
#include "harmonious/output/NullOutput.h"
#include "harmonious/output/PipeWireOutput.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace harmonious {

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
    std::lock_guard<std::mutex> lock(meterMutex_);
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
            // Return custom output so it can be reused/inspected in tests
            std::lock_guard<std::mutex> lock(controlMutex_);
            customOutput_ = std::move(output_);
        } else {
            output_.reset();
        }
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
        usingCustomSource_ = false;
        customReadFn_ = nullptr;
        customSeekFn_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(segMutex_);
        segments_.clear();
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
    seekRequested_.store(false, std::memory_order_release);
    needNextFired_.store(false, std::memory_order_release);
    decodeEof_.store(false, std::memory_order_release);
    outputReopenRequested_.store(false, std::memory_order_release);
    currentPosSec_.store(0.0, std::memory_order_relaxed);
    totalOutputFrames_.store(0, std::memory_order_relaxed);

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
    seekRequested_.store(false, std::memory_order_release);
    needNextFired_.store(true, std::memory_order_release); // never auto-advance a live remix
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
    if (path.empty()) return false;
    std::lock_guard<std::mutex> lock(nextMutex_);
    pendingNextPath_ = path;
    pendingNextRg_ = rg;
    pendingNextStartSec_ = startSec;
    pendingNextEndSec_ = endSec;
    hasPendingNext_ = true;
    controlCv_.notify_all();
    return true;
}

void PlaybackEngine::play() {
    if (state_.load(std::memory_order_acquire) == PlaybackState::Paused) {
        paused_.store(false, std::memory_order_release);
        if (output_) output_->pause(false);
        controlCv_.notify_all();
        notifyState(PlaybackState::Playing);
    }
}

void PlaybackEngine::pause() {
    if (state_.load(std::memory_order_acquire) == PlaybackState::Playing) {
        paused_.store(true, std::memory_order_release);
        if (output_) output_->pause(true);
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
    seekRequested_.store(true, std::memory_order_release);
    controlCv_.notify_all();
}

void PlaybackEngine::setAbLoop(double aSec, double bSec) {
    if (bSec > aSec + 0.05) {
        abA_.store(std::max(0.0, aSec), std::memory_order_relaxed);
        abB_.store(bSec, std::memory_order_relaxed);
        abActive_.store(true, std::memory_order_release);
    } else {
        clearAbLoop();
    }
}

void PlaybackEngine::clearAbLoop() {
    abActive_.store(false, std::memory_order_release);
    abA_.store(0.0, std::memory_order_relaxed);
    abB_.store(0.0, std::memory_order_relaxed);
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
    return snap;
}

MeterSnapshot PlaybackEngine::meterSnapshot() {
    std::lock_guard<std::mutex> lock(meterMutex_);
    return dsp_.meterSnapshot();
}

SignalPathSnapshot PlaybackEngine::signalPathSnapshot() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return lastSignalPath_;
}

ConvolverInfo PlaybackEngine::convolverInfo() const {
    return dsp_.convolverInfo();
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

    if (useCustom && output_) {
        output_->close();
    } else {
        output_ = createOutput(backend);
    }

    StreamFormat desired = srcFmt;
    DspConfig effectiveCfg = dspCfg;
    const bool isExclusiveAlsaHw = (backend == "ALSA" && devId.rfind("hw:", 0) == 0);
    bool dsdFallbackNotice = false;

    if (!dspCfg.bitPerfectMode && dspCfg.dsdOutput.mode != DsdOutputMode::Off) {
        if (!isExclusiveAlsaHw) {
            // CRITICAL SAFETY GUARD: Never send Native DSD or DoP through PipeWire, ALSA default, or plughw:!
            // Software mixers corrupt DSD bitstreams & DoP markers into full-scale white static noise.
            effectiveCfg.dsdOutput.mode = DsdOutputMode::Off;
            dsdFallbackNotice = true;
            desired.sampleRate = SoxrResampler64::computeTargetRate(srcFmt.sampleRate, dspCfg.resampler, 384000);
            desired.sampleFormat = (backend == "PipeWire") ? SampleFormat::Float32 : SampleFormat::S32LE;
        } else {
            desired.sampleRate = DsdModulator64::outputRateForMode(dspCfg.dsdOutput.mode);
            if (DsdModulator64::isNativeMode(dspCfg.dsdOutput.mode)) {
                desired.sampleFormat = SampleFormat::DsdU32BE;
            } else {
                desired.sampleFormat = SampleFormat::S32LE;
            }
        }
    } else if (!dspCfg.bitPerfectMode) {
        desired.sampleRate = SoxrResampler64::computeTargetRate(srcFmt.sampleRate, dspCfg.resampler, isExclusiveAlsaHw ? 768000 : 384000);
        if (backend == "PipeWire") {
            desired.sampleFormat = SampleFormat::Float32;
        } else if (desired.sampleFormat == SampleFormat::Float64 || desired.sampleFormat == SampleFormat::Unknown) {
            desired.sampleFormat = SampleFormat::S32LE;
        }
    } else {
        // Bit-perfect mode requests exact source format and rate
        if (desired.sampleFormat == SampleFormat::Float64 || desired.sampleFormat == SampleFormat::Unknown) {
            desired.sampleFormat = SampleFormat::S32LE;
        }
    }

    StreamFormat actual{};
    std::string err;
    if (!output_->open(devId, desired, actual, bufMs, &err)) {
        // Graceful fallback if DSD/Native DSD is unsupported on selected device
        if (!dspCfg.bitPerfectMode && effectiveCfg.dsdOutput.mode != DsdOutputMode::Off) {
            effectiveCfg.dsdOutput.mode = DsdOutputMode::Off;
            desired = srcFmt;
            desired.sampleFormat = (backend == "PipeWire") ? SampleFormat::Float32 : SampleFormat::S32LE;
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

    hwVolumeActive_.store(output_->hasHardwareVolume() && isExclusiveAlsaHw, std::memory_order_relaxed);
    if (hwVolumeActive_.load(std::memory_order_relaxed) && dspCfg.bitPerfectMode) {
        output_->setHardwareVolumeDb(dspCfg.volumeDb, dspCfg.mute);
    }

    TrackReplayGainInfo activeRg{};
    {
        std::lock_guard<std::mutex> lock(segMutex_);
        if (!segments_.empty()) activeRg = segments_.front().rg;
    }

    {
        std::lock_guard<std::mutex> lock(meterMutex_);
        dsp_.configure(effectiveCfg, srcFmt, actual, activeRg);
        dsp_.resetState();
    }
    appliedDspGen_ = dspGen_.load(std::memory_order_acquire);
    bitPerfectActive_.store(dsp_.isBitPerfectActive(), std::memory_order_relaxed);
    latencyMs_.store(output_->latencyMs(), std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentSrcFmt_ = srcFmt;
        currentOutFmt_ = actual;
        lastSignalPath_ = dsp_.buildSignalPath(output_->backendName(), devId);
    }
    return true;
}

void PlaybackEngine::decodeLoop() {
    // Live custom source fast path (e.g. 4-stem RemixEngine)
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
            constexpr size_t kChunk = 1024;
            std::vector<double> buf(kChunk * cFmt.channels);
            {
                std::lock_guard<std::mutex> lock(segMutex_);
                TrackSegment seg;
                seg.path = cLabel;
                seg.format = cFmt;
                seg.durationSec = cDur;
                seg.startSampleFrame = 0;
                seg.endSampleFrame = 0;
                segments_.push_back(std::move(seg));
            }
            decodeEof_.store(false, std::memory_order_release);
            while (!stopRequested_.load(std::memory_order_acquire)) {
                if (seekRequested_.exchange(false, std::memory_order_acq_rel)) {
                    const double target = seekTargetSec_.load(std::memory_order_acquire);
                    if (sFn) sFn(target);
                    {
                        std::lock_guard<std::mutex> lock(segMutex_);
                        decodeFrameCursor_ = 0;
                        outputSrcFrameCursor_ = 0;
                        activeSegStartFrame_ = 0;
                        seekBaseSec_ = target;
                    }
                    pcmRing_.clear();
                    currentPosSec_.store(target, std::memory_order_relaxed);
                    decodeEof_.store(false, std::memory_order_release);
                    if (output_) output_->flush();
                }
                if (pcmRing_.availableWrite() < kChunk * cFmt.channels) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(4));
                    continue;
                }
                const size_t got = rFn(buf.data(), kChunk);
                if (got == 0) {
                    {
                        std::lock_guard<std::mutex> lock(segMutex_);
                        if (!segments_.empty()) segments_.back().endSampleFrame = decodeFrameCursor_;
                    }
                    decodeEof_.store(true, std::memory_order_release);
                    std::unique_lock<std::mutex> lk(controlMutex_);
                    controlCv_.wait_for(lk, std::chrono::milliseconds(20));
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

    AudioDecoder decoder;
    constexpr size_t kChunkFrames = 2048;
    std::vector<double> buf;
    bool trackOpen = false;
    uint64_t currentSegIdx = 0;

    auto openTrack = [&](const std::string& path, const TrackReplayGainInfo& rg,
                         double startSec, double endSec) -> bool {
        std::string err;
        if (!decoder.open(path, &err, startSec, endSec)) {
            if (onError) onError(err);
            return false;
        }
        TrackReplayGainInfo mergedRg = rg;
        if (!mergedRg.hasTrackGain && decoder.replayGain().hasTrackGain) {
            mergedRg.hasTrackGain = true;
            mergedRg.trackGainDb = decoder.replayGain().trackGainDb;
            mergedRg.trackPeak = decoder.replayGain().trackPeak;
        }
        if (!mergedRg.hasAlbumGain && decoder.replayGain().hasAlbumGain) {
            mergedRg.hasAlbumGain = true;
            mergedRg.albumGainDb = decoder.replayGain().albumGainDb;
            mergedRg.albumPeak = decoder.replayGain().albumPeak;
        }

        const StreamFormat fmt = decoder.format();
        buf.resize(kChunkFrames * fmt.channels);

        {
            std::lock_guard<std::mutex> lock(segMutex_);
            TrackSegment seg;
            seg.path = path;
            seg.format = fmt;
            seg.rg = mergedRg;
            seg.startSec = startSec;
            seg.endSec = endSec;
            seg.durationSec = decoder.durationSeconds();
            seg.startSampleFrame = decodeFrameCursor_;
            seg.endSampleFrame = 0;
            segments_.push_back(std::move(seg));
            currentSegIdx = segments_.size();
        }
        decodeEof_.store(false, std::memory_order_release);
        needNextFired_.store(false, std::memory_order_release);
        return true;
    };

    while (!stopRequested_.load(std::memory_order_acquire)) {
        if (seekRequested_.exchange(false, std::memory_order_acq_rel)) {
            if (trackOpen) {
                const double target = seekTargetSec_.load(std::memory_order_acquire);
                decoder.seekSeconds(target);
                {
                    std::lock_guard<std::mutex> lock(segMutex_);
                    if (!segments_.empty()) {
                        TrackSegment seg = segments_.front();
                        segments_.clear();
                        seg.startSampleFrame = 0;
                        seg.endSampleFrame = 0;
                        segments_.push_back(std::move(seg));
                    }
                    decodeFrameCursor_ = 0;
                    outputSrcFrameCursor_ = 0;
                    activeSegStartFrame_ = 0;
                    seekBaseSec_ = target;
                }
                pcmRing_.clear();
                currentPosSec_.store(target, std::memory_order_relaxed);
                needNextFired_.store(false, std::memory_order_release);
                decodeEof_.store(false, std::memory_order_release);
                if (output_) output_->flush();
            }
        }

        if (!trackOpen) {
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
                if (openTrack(nextPath, nextRg, nextStart, nextEnd)) {
                    trackOpen = true;
                } else {
                    decodeEof_.store(true, std::memory_order_release);
                    break;
                }
            } else {
                decodeEof_.store(true, std::memory_order_release);
                std::unique_lock<std::mutex> lk(controlMutex_);
                controlCv_.wait_for(lk, std::chrono::milliseconds(15));
                continue;
            }
        }

        const uint32_t ch = decoder.format().channels;
        const size_t neededSamples = kChunkFrames * ch;
        if (pcmRing_.availableWrite() < neededSamples) {
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
            continue;
        }

        // Fire gapless preload request ~4 seconds before EOF
        const double dur = decoder.durationSeconds();
        if (!needNextFired_.load(std::memory_order_relaxed) && dur > 0.0) {
            const double remain = dur - decoder.currentSeconds();
            if (remain <= 4.0) {
                needNextFired_.store(true, std::memory_order_release);
                if (onNeedNextTrack) onNeedNextTrack();
            }
        }

        const size_t frames = decoder.readFrames(buf.data(), kChunkFrames);
        if (frames == 0) {
            // Mark end boundary of current segment
            {
                std::lock_guard<std::mutex> lock(segMutex_);
                if (!segments_.empty()) {
                    segments_.back().endSampleFrame = decodeFrameCursor_;
                }
            }
            decoder.close();
            trackOpen = false;
            if (!needNextFired_.load(std::memory_order_relaxed)) {
                needNextFired_.store(true, std::memory_order_release);
                if (onNeedNextTrack) onNeedNextTrack();
            }
            // Immediately check for next gapless track without dropping audio!
            continue;
        }

        pcmRing_.push(buf.data(), frames * ch);
        {
            std::lock_guard<std::mutex> lock(segMutex_);
            decodeFrameCursor_ += frames;
        }
        (void)currentSegIdx;
    }

    decoder.close();
}

void PlaybackEngine::outputLoop() {
    constexpr size_t kBlockFrames = 1024;
    std::vector<double> inBuf;
    std::vector<uint8_t> outBytes;
    bool outputReady = false;
    StreamFormat activeFmt{};
    std::string activePath;
    TrackReplayGainInfo activeRg{};
    uint64_t activeEndFrame = 0;
    double activeStartSec = 0.0;
    double activeEndSec = 0.0;
    uint64_t segIdCursor = UINT64_MAX;
    uint64_t silenceRunFrames = 0;

    while (!stopRequested_.load(std::memory_order_acquire)) {
        if (paused_.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        // Wait until first segment is decoded and present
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

        const bool trackChanged = (activePath != frontSeg.path
                                   || segIdCursor != frontSeg.startSampleFrame
                                   || std::abs(activeStartSec - frontSeg.startSec) > 1e-4
                                   || std::abs(activeEndSec - frontSeg.endSec) > 1e-4);
        const bool formatChanged = (!activeFmt.isValid()
                                    || activeFmt.sampleRate != frontSeg.format.sampleRate
                                    || activeFmt.channels != frontSeg.format.channels);

        activeEndFrame = frontSeg.endSampleFrame;

        if (trackChanged || !outputReady || outputReopenRequested_.exchange(false, std::memory_order_acq_rel)) {
            const DspConfig cfg = dspConfig();
            const bool needReopen = !outputReady || formatChanged || !trackChanged;
            if (needReopen) {
                if (outputReady && output_) {
                    // Drain resampler & output cleanly before switching sample rate / backend
                    std::lock_guard<std::mutex> lock(meterMutex_);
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
                // Same rate & channels: true zero-gap transition! Just update ReplayGain & SignalPath
                std::lock_guard<std::mutex> lock(meterMutex_);
                dsp_.configure(cfg, frontSeg.format, output_->actualFormat(), frontSeg.rg);
                appliedDspGen_ = dspGen_.load(std::memory_order_acquire);
                bitPerfectActive_.store(dsp_.isBitPerfectActive(), std::memory_order_relaxed);
                std::lock_guard<std::mutex> slock(stateMutex_);
                lastSignalPath_ = dsp_.buildSignalPath(output_->backendName(), deviceId_);
            }

            if (trackChanged) {
                activePath = frontSeg.path;
                activeFmt = frontSeg.format;
                activeRg = frontSeg.rg;
                activeStartSec = frontSeg.startSec;
                activeEndSec = frontSeg.endSec;
                activeSegStartFrame_ = frontSeg.startSampleFrame;
                segIdCursor = frontSeg.startSampleFrame;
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
            {
                std::lock_guard<std::mutex> lock(meterMutex_);
                dsp_.configure(cfg, activeFmt, output_->actualFormat(), activeRg);
            }
            appliedDspGen_ = gen;
            bitPerfectActive_.store(dsp_.isBitPerfectActive(), std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(stateMutex_);
            lastSignalPath_ = dsp_.buildSignalPath(output_->backendName(), deviceId_);
        }

        // Compute how many frames belong to the current track segment
        size_t framesToRead = kBlockFrames;
        if (activeEndFrame > 0) {
            if (outputSrcFrameCursor_ >= activeEndFrame) {
                // Advance to next gapless segment!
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
                    continue; // skip emitting prolonged digital silence
                }
            } else {
                silenceRunFrames = 0;
            }
        } else {
            silenceRunFrames = 0;
        }

        // Optional gentle fade-out/fade-in envelope across track boundaries when crossfadeSec > 0
        // (zero processing when crossfadeSec == 0 or Bit-Perfect Mode is active!)
        const double xfadeSec = liveCfg.crossfadeSec;
        if (xfadeSec > 0.01 && !bitPerfectActive_.load(std::memory_order_relaxed) && activeFmt.sampleRate > 0) {
            const uint64_t xfadeFrames = static_cast<uint64_t>(xfadeSec * 0.5 * activeFmt.sampleRate);
            const uint64_t localStart = outputSrcFrameCursor_ >= activeSegStartFrame_
                ? (outputSrcFrameCursor_ - activeSegStartFrame_)
                : 0;
            const uint64_t segLen = (activeEndFrame > activeSegStartFrame_)
                ? (activeEndFrame - activeSegStartFrame_)
                : 0;
            if (xfadeFrames > 0) {
                for (size_t i = 0; i < gotFrames; ++i) {
                    const uint64_t pos = localStart + i;
                    double g = 1.0;
                    if (activeSegStartFrame_ > 0 && pos < xfadeFrames) {
                        const double t = static_cast<double>(pos) / static_cast<double>(xfadeFrames);
                        g = std::sin(t * 1.5707963267948966);
                    } else if (segLen > xfadeFrames && pos + xfadeFrames > segLen) {
                        const double t = static_cast<double>(segLen - pos) / static_cast<double>(xfadeFrames);
                        g = std::sin(std::clamp(t, 0.0, 1.0) * 1.5707963267948966);
                    }
                    if (g < 0.9999) {
                        for (uint32_t c = 0; c < ch; ++c) inBuf[i * ch + c] *= g;
                    }
                }
            }
        }

        size_t outFrames = 0;
        {
            std::lock_guard<std::mutex> lock(meterMutex_);
            outFrames = dsp_.process(inBuf.data(), gotFrames, outBytes);
        }

        if (outFrames > 0 && output_) {
            output_->write(outBytes.data(), outFrames);
            totalOutputFrames_.fetch_add(outFrames, std::memory_order_relaxed);
            latencyMs_.store(output_->latencyMs(), std::memory_order_relaxed);
        }

        outputSrcFrameCursor_ += gotFrames;
        const double localPos = static_cast<double>(
            outputSrcFrameCursor_ >= activeSegStartFrame_
                ? (outputSrcFrameCursor_ - activeSegStartFrame_)
                : 0) / static_cast<double>(std::max<uint32_t>(1, activeFmt.sampleRate));
        double base = 0.0;
        {
            std::lock_guard<std::mutex> lock(segMutex_);
            base = seekBaseSec_;
        }
        currentPosSec_.store(base + localPos, std::memory_order_relaxed);

        // A-B Repeat Loop check
        if (abActive_.load(std::memory_order_acquire)) {
            const double bPos = abB_.load(std::memory_order_relaxed);
            const double aPos = abA_.load(std::memory_order_relaxed);
            if (bPos > aPos + 0.05 && (base + localPos) >= bPos) {
                seek(aPos);
            }
        }
    }

    if (outputReady && output_) {
        std::lock_guard<std::mutex> lock(meterMutex_);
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
