#pragma once

#include "harmonious/output/AudioOutput.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace harmonious {

class NullOutput final : public AudioOutput {
public:
    explicit NullOutput(bool paceRealtime = false);
    ~NullOutput() override = default;

    std::string backendName() const override { return "Null"; }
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

    bool isOpen() const override { return open_; }
    StreamFormat actualFormat() const override { return actualFormat_; }
    double latencyMs() const override { return 0.0; }

    uint64_t totalFramesWritten() const { return totalFrames_.load(std::memory_order_relaxed); }
    uint64_t totalBytesWritten() const { return totalBytes_.load(std::memory_order_relaxed); }
    void resetCounters();

    void setCaptureBytes(bool enable) { capture_ = enable; }
    const std::vector<uint8_t>& capturedBytes() const { return captured_; }

private:
    bool paceRealtime_ = false;
    bool open_ = false;
    bool paused_ = false;
    bool capture_ = false;
    StreamFormat actualFormat_{};
    std::atomic<uint64_t> totalFrames_{0};
    std::atomic<uint64_t> totalBytes_{0};
    std::vector<uint8_t> captured_;
};

} // namespace harmonious
