#pragma once

#include "harmonious/output/AudioOutput.h"

struct HarmoniousPwHandle;

namespace harmonious {

class PipeWireOutput final : public AudioOutput {
public:
    PipeWireOutput() = default;
    ~PipeWireOutput() override;

    std::string backendName() const override { return "PipeWire"; }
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

    bool isOpen() const override { return handle_ != nullptr; }
    StreamFormat actualFormat() const override { return actualFormat_; }
    double latencyMs() const override;
    uint64_t xrunCount() const override;

private:
    HarmoniousPwHandle* handle_ = nullptr;
    StreamFormat actualFormat_{};
};

} // namespace harmonious
