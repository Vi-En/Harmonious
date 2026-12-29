#pragma once

#include "harmonious/core/AudioFormat.h"
#include "harmonious/core/MeterSnapshot.h"
#include "harmonious/dsp/AdaptiveLoudness64.h"
#include "harmonious/dsp/Agc64.h"
#include "harmonious/dsp/Ambiophonics64.h"
#include "harmonious/dsp/Biquad64.h"
#include "harmonious/dsp/ChannelDelay64.h"
#include "harmonious/dsp/Convolver64.h"
#include "harmonious/dsp/Crossfeed64.h"
#include "harmonious/dsp/Dither64.h"
#include "harmonious/dsp/DsdModulator64.h"
#include "harmonious/dsp/DspConfig.h"
#include "harmonious/dsp/Dynamics64.h"
#include "harmonious/dsp/ParametricEq.h"
#include "harmonious/dsp/SoxrResampler64.h"
#include "harmonious/dsp/SpectrumAnalyzer.h"
#include "harmonious/dsp/TimePitch64.h"

#include <array>
#include <atomic>
#include <mutex>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace harmonious {

class DspPipeline {
public:
    DspPipeline();

    void configure(const DspConfig& config,
                   const StreamFormat& sourceFormat,
                   const StreamFormat& outputFormat,
                   const TrackReplayGainInfo& rgInfo = {},
                   bool hardwareVolumeActive = false,
                   bool isPipeWire = false);

    void resetState();
    void resetClipIndicators();

    // Processes interleaved 64-bit input frames and writes packed hardware-format bytes into outBytes.
    // Returns number of output frames written.
    size_t process(const double* input, size_t inFrames, std::vector<uint8_t>& outBytes);
    size_t flush(std::vector<uint8_t>& outBytes);

    bool isBitPerfectActive() const { return bitPerfectActive_; }
    const DspConfig& config() const { return config_; }
    const StreamFormat& sourceFormat() const { return sourceFormat_; }
    const StreamFormat& outputFormat() const { return outputFormat_; }

    MeterSnapshot meterSnapshot();
    SignalPathSnapshot buildSignalPath(const std::string& backendName,
                                       const std::string& deviceName) const;

    double effectiveReplayGainDb() const { return effectiveRgDb_; }
    const ParametricEq& eq() const { return eq_; }
    ConvolverInfo convolverInfo() const { return convolver_.info(); }

private:
    void updateMeters(const double* data, size_t frames, uint32_t channels, uint32_t sampleRate);
    void applyPreStages(double* data, size_t frames);
    void applyPostStagesAndPack(double* data, size_t frames, std::vector<uint8_t>& outBytes);

    DspConfig config_{};
    StreamFormat sourceFormat_{};
    StreamFormat outputFormat_{};
    TrackReplayGainInfo rgInfo_{};
    bool bitPerfectActive_ = false;
    bool hardwareVolumeActive_ = false;
    bool isPipeWire_ = false;
    double effectiveRgDb_ = 0.0;
    double targetPreampLinear_ = 1.0;
    double currentPreampLinear_ = 1.0;
    double targetGainL_ = 1.0;
    double currentGainL_ = 1.0;
    double targetGainR_ = 1.0;
    double currentGainR_ = 1.0;
    double targetVolumeLinear_ = 1.0;
    double currentVolumeLinear_ = 1.0;
    double volumeSmoothCoeff_ = 0.0;

    Biquad64 subsonic1_, subsonic2_;
    Biquad64 ultrasonic1_, ultrasonic2_;
    ParametricEq eq_;
    Convolver64 convolver_;
    Ambiophonics64 ambiophonics_;
    Crossfeed64 crossfeed_;
    ChannelDelay64 channelDelay_;
    AdaptiveLoudness64 adaptiveLoudness_;
    Agc64 agc_;
    Dynamics64 dynamics_;
    TimePitch64 timePitch_;
    SoxrResampler64 resampler_;
    DsdModulator64 dsdMod_;
    Dither64 dither_;
    SpectrumAnalyzer spectrum_;

    std::vector<double> workBuf_;
    std::vector<double> pitchOut_;
    std::vector<double> resampleOut_;

    // Atomics for lock-free UI meter reads
    std::atomic<float> peakDb_[2]{{-120.0f}, {-120.0f}};
    std::atomic<float> peakHoldDb_[2]{{-120.0f}, {-120.0f}};
    std::atomic<float> rmsDb_[2]{{-120.0f}, {-120.0f}};
    std::atomic<bool> clipped_[2]{{false}, {false}};
    std::atomic<uint64_t> clipCount_[2]{{0}, {0}};
    std::atomic<float> stereoCorr_{0.0f};
    std::atomic<float> compGrDb_{0.0f};
    std::atomic<float> limiterGrDb_{0.0f};
    std::atomic<float> agcGainDb_{0.0f};
    std::atomic<uint32_t> meterSampleRate_{48000};
    double holdDecay_[2] = {-120.0, -120.0};
    std::mutex scopeMutex_;
    std::array<float, kScopeSamples> scopeL_{};
    std::array<float, kScopeSamples> scopeR_{};
};

} // namespace harmonious
