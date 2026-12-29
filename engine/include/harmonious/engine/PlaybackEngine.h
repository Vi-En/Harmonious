#pragma once

#include "harmonious/core/AudioFormat.h"
#include "harmonious/core/MeterSnapshot.h"
#include "harmonious/core/RingBuffer.h"
#include "harmonious/dsp/DspConfig.h"
#include "harmonious/dsp/DspPipeline.h"
#include "harmonious/output/AudioOutput.h"
#include "harmonious/remix/AutoMixEngine.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace harmonious {

enum class PlaybackState {
    Stopped = 0,
    Playing,
    Paused
};

struct PlaybackStateSnapshot {
    PlaybackState state = PlaybackState::Stopped;
    double positionSec = 0.0;
    double durationSec = 0.0;
    std::string currentPath;
    StreamFormat sourceFormat;
    StreamFormat outputFormat;
    bool bitPerfectActive = false;
    std::string outputBackend;
    std::string outputDevice;
    double latencyMs = 0.0;
    bool autoMixActive = false;
    double autoMixProgress = 0.0;
};

class PlaybackEngine {
public:
    PlaybackEngine();
    ~PlaybackEngine();

    PlaybackEngine(const PlaybackEngine&) = delete;
    PlaybackEngine& operator=(const PlaybackEngine&) = delete;

    // Transport controls (optional startSec/endSec restrict playback to a CUE sheet track segment)
    bool playFile(const std::string& path,
                  const TrackReplayGainInfo& rg = {},
                  double startSec = 0.0,
                  double endSec = 0.0);
    // Stream a custom synthesized/mixed 64-bit source (e.g. live 4-stem RemixEngine) through the full DSP & output stack.
    bool playCustomSource(const std::string& label,
                          const StreamFormat& fmt,
                          double durationSec,
                          std::function<size_t(double* dst, size_t maxFrames)> readFn,
                          std::function<void(double seconds)> seekFn);
    bool queueNextGapless(const std::string& path,
                          const TrackReplayGainInfo& rg = {},
                          double startSec = 0.0,
                          double endSec = 0.0);
    bool queueNextAutoMix(const std::string& path,
                          const TrackReplayGainInfo& rg,
                          double startSec,
                          double endSec,
                          const AutoMixSpec& spec);
    void play();
    void pause();
    void togglePlayPause();
    void stop();
    void seek(double seconds);

    // A-B Repeat Loop
    void setAbLoop(double aSec, double bSec);
    void clearAbLoop();
    void abLoopState(bool& active, double& aSec, double& bSec) const;

    // Output configuration
    void setOutputBackend(const std::string& backendName,
                          const std::string& deviceId = "default",
                          uint32_t bufferMs = 100);
    // Inject a custom output backend (e.g. NullOutput for headless unit tests).
    void setCustomOutput(std::unique_ptr<AudioOutput> output, const std::string& deviceId = "custom");
    static std::vector<AudioDeviceInfo> enumerateAllDevices();

    // DSP configuration (thread-safe, lock-free handoff to audio thread)
    void setDspConfig(const DspConfig& config);
    DspConfig dspConfig() const;
    void resetClipIndicators();

    // Hardware USB DAC mixer volume (works cleanly in 100% Bit-Perfect mode)
    bool isHardwareVolumeActive() const { return hwVolumeActive_.load(std::memory_order_relaxed); }
    void setHardwareVolume(double db, bool muted);

    // Snapshots
    PlaybackStateSnapshot stateSnapshot() const;
    MeterSnapshot meterSnapshot();
    SignalPathSnapshot signalPathSnapshot() const;

    // Callbacks (invoked from engine threads; callers must marshal to UI thread if needed)
    std::function<void(const std::string& path)> onTrackStarted;
    std::function<void()> onNeedNextTrack;
    std::function<void(PlaybackState state)> onStateChanged;
    std::function<void(const std::string& error)> onError;
    std::function<void()> onTrackEnded;
    std::function<bool(int cardIndex)> onReserveAlsaCard;
    std::function<void(int cardIndex)> onReleaseAlsaCard;

    // For testing: access internal output if NullOutput
    uint64_t totalOutputFrames() const { return totalOutputFrames_.load(std::memory_order_relaxed); }
    ConvolverInfo convolverInfo() const;

private:
    struct TrackSegment {
        uint64_t segmentId = 0;
        std::string path;
        StreamFormat format;
        TrackReplayGainInfo rg;
        double startSec = 0.0;
        double endSec = 0.0;
        double durationSec = 0.0;
        uint64_t startSampleFrame = 0; // relative to monotonic decode stream
        uint64_t endSampleFrame = 0;   // 0 if still open/unknown
    };

    void decodeLoop();
    void outputLoop();
    std::unique_ptr<AudioOutput> createOutput(const std::string& backendName);
    bool reopenOutputForFormat(const StreamFormat& srcFmt, const DspConfig& dspCfg);
    void populateSignalPathTelemetry(SignalPathSnapshot& snap) const;
    void stopWorkers();
    void notifyState(PlaybackState st);

    // Shared config / control
    mutable std::mutex controlMutex_;
    std::condition_variable controlCv_;
    std::string backendName_ = "PipeWire";
    std::string deviceId_ = "default";
    uint32_t bufferMs_ = 100;
    std::unique_ptr<AudioOutput> customOutput_;
    bool usingCustomOutput_ = false;

    DspConfig dspConfig_{};
    std::atomic<uint64_t> dspGen_{1};
    uint64_t appliedDspGen_ = 0;

    // Queued next track for gapless transition
    std::mutex nextMutex_;
    bool hasPendingNext_ = false;
    std::string pendingNextPath_;
    TrackReplayGainInfo pendingNextRg_{};
    double pendingNextStartSec_ = 0.0;
    double pendingNextEndSec_ = 0.0;
    AutoMixSpec pendingAutoMix_{};

    // Optional live custom source (used by RemixEngine)
    bool usingCustomSource_ = false;
    std::string customSrcLabel_;
    StreamFormat customSrcFmt_{};
    double customSrcDurSec_ = 0.0;
    std::function<size_t(double* dst, size_t maxFrames)> customReadFn_;
    std::function<void(double seconds)> customSeekFn_;

    // Transport flags
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> paused_{false};
    std::atomic<bool> pauseCmdPending_{false};
    std::atomic<bool> pauseCmdTarget_{false};
    std::atomic<PlaybackState> state_{PlaybackState::Stopped};
    std::atomic<uint64_t> seekRequestEpoch_{0};
    std::atomic<uint64_t> seekAckDecodeEpoch_{0};
    std::atomic<uint64_t> seekAckOutputEpoch_{0};
    std::atomic<double> seekTargetSec_{0.0};
    std::atomic<uint64_t> needNextFiredForSegId_{0};
    std::atomic<bool> outputReopenRequested_{false};
    std::atomic<bool> decodeEof_{false};
    std::atomic<uint64_t> totalOutputFrames_{0};

    // A-B Repeat loop
    std::atomic<bool> abActive_{false};
    std::atomic<double> abA_{0.0};
    std::atomic<double> abB_{0.0};
    std::atomic<uint64_t> abLastTriggerEpoch_{UINT64_MAX};

    // Ring buffer between decode thread and DSP/output thread (interleaved double)
    // 524288 doubles = 262144 stereo frames (~5.4s @ 48 kHz)
    SpscRingBuffer<double> pcmRing_{524288};

    // Segment metadata tracking for sample-accurate gapless transitions
    std::mutex segMutex_;
    std::deque<TrackSegment> segments_;
    uint64_t nextSegmentId_ = 1;
    uint64_t activeSegId_ = 0;
    TrackSegment activeSegMeta_{};
    uint64_t decodeFrameCursor_ = 0;
    uint64_t outputSrcFrameCursor_ = 0;
    uint64_t activeSegStartFrame_ = 0;
    double seekBaseSec_ = 0.0;

    // Snapshot state
    mutable std::mutex stateMutex_;
    std::string currentPath_;
    double currentSegStartSec_ = 0.0;
    double currentSegEndSec_ = 0.0;
    StreamFormat currentSrcFmt_{};
    StreamFormat currentOutFmt_{};
    double currentDurationSec_ = 0.0;
    std::atomic<double> currentPosSec_{0.0};
    std::atomic<bool> bitPerfectActive_{false};
    std::atomic<bool> hwVolumeActive_{false};
    std::atomic<bool> autoMixActive_{false};
    std::atomic<double> autoMixProgress_{0.0};
    std::atomic<double> latencyMs_{0.0};
    SignalPathSnapshot lastSignalPath_{};
    ConvolverInfo lastConvolverInfo_{};
    int reservedCardIndex_ = -1;

    std::mutex hwVolMutex_;
    double hwVolDb_ = 0.0;
    bool hwMuted_ = false;
    bool hwVolDirty_ = false;

    // Engine internals
    std::unique_ptr<AudioOutput> output_;
    DspPipeline dsp_;
    std::mutex dspCfgMutex_; // serializes reconfigure/flush/resetClipIndicators on demand

    std::thread decodeThread_;
    std::thread outputThread_;
};

} // namespace harmonious
