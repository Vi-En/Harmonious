#pragma once

#include "harmonious/core/AudioFormat.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace harmonious {

struct AudioDeviceInfo {
    std::string id;
    std::string name;
    std::string backend;
    bool isExclusiveHardware = false;
    std::vector<uint32_t> supportedRates;
    std::vector<SampleFormat> supportedFormats;

    // Hardware DAC metadata (USB UAC2 / ALSA mixer)
    int alsaCardIndex = -1;
    std::string usbVidPid;
    std::string dacModel;
    std::string dacChip;
    std::string dacTransport;
    bool supportsNativeDsd = false;
    bool hasHardwareVolume = false;
    bool preferHardwareVolume = false;
    std::string mixerControlName;
};

class AudioOutput {
public:
    virtual ~AudioOutput() = default;

    virtual std::string backendName() const = 0;
    virtual std::vector<AudioDeviceInfo> enumerateDevices() = 0;

    virtual bool open(const std::string& deviceId,
                      const StreamFormat& desired,
                      StreamFormat& actual,
                      uint32_t bufferMs,
                      std::string* error = nullptr) = 0;

    virtual size_t write(const void* data, size_t frames) = 0;
    virtual void pause(bool paused) = 0;
    virtual void drain() = 0;
    virtual void flush() = 0;
    virtual void close() = 0;

    virtual bool isOpen() const = 0;
    virtual StreamFormat actualFormat() const = 0;
    virtual double latencyMs() const = 0;
    virtual uint64_t xrunCount() const { return 0; }
    virtual bool deviceLost() const { return false; }
    virtual std::string activeMixerName() const { return {}; }
    virtual int activeCardIndex() const { return -1; }

    // Optional hardware DAC mixer volume (works bit-perfectly without scaling PCM samples)
    virtual bool hasHardwareVolume() const { return false; }
    virtual bool setHardwareVolumeDb(double db, bool muted) {
        (void)db; (void)muted;
        return false;
    }
    virtual bool getHardwareVolumeDb(double& db, bool& muted) const {
        (void)db; (void)muted;
        return false;
    }
};

} // namespace harmonious
