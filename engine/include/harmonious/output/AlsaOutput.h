#pragma once

#include "harmonious/output/AudioOutput.h"

struct _snd_pcm;
struct _snd_mixer;
struct _snd_mixer_elem;

namespace harmonious {

class AlsaOutput final : public AudioOutput {
public:
    AlsaOutput() = default;
    ~AlsaOutput() override;

    std::string backendName() const override { return "ALSA"; }
    std::vector<AudioDeviceInfo> enumerateDevices() override;

    bool open(const std::string& deviceId,
              const StreamFormat& desired,
              StreamFormat& actual,
              uint32_t bufferMs,
              std::string* error = nullptr) override;

    size_t write(const void* data, size_t frames) override;
    void pause(bool paused) override;
    void drain() override;
    void flush() override;
    void close() override;

    bool isOpen() const override { return pcm_ != nullptr; }
    StreamFormat actualFormat() const override { return actualFormat_; }
    double latencyMs() const override { return latencyMs_; }
    uint64_t xrunCount() const override { return xrunCount_; }
    bool deviceLost() const override { return deviceLost_; }
    std::string activeMixerName() const override { return mixerName_; }
    int activeCardIndex() const override { return activeCardIndex_; }

    bool hasHardwareVolume() const override { return mixerElem_ != nullptr; }
    bool setHardwareVolumeDb(double db, bool muted) override;
    bool getHardwareVolumeDb(double& db, bool& muted) const override;

private:
    bool openHardwareMixer(int cardIndex, const std::string& preferredControl);
    void closeHardwareMixer();

    _snd_pcm* pcm_ = nullptr;
    _snd_mixer* mixer_ = nullptr;
    _snd_mixer_elem* mixerElem_ = nullptr;
    std::string mixerName_;
    int activeCardIndex_ = -1;
    long mixerMinDb_ = -6000;
    long mixerMaxDb_ = 0;
    long mixerMinVol_ = 0;
    long mixerMaxVol_ = 127;
    bool mixerHasDb_ = false;
    bool mixerHasSwitch_ = false;
    uint64_t xrunCount_ = 0;
    bool deviceLost_ = false;

    StreamFormat actualFormat_{};
    double latencyMs_ = 0.0;
    std::string deviceId_;
};

} // namespace harmonious
