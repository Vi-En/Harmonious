#include "harmonious/output/NullOutput.h"

#include <chrono>
#include <cstring>
#include <thread>

namespace harmonious {

NullOutput::NullOutput(bool paceRealtime)
    : paceRealtime_(paceRealtime) {}

std::vector<AudioDeviceInfo> NullOutput::enumerateDevices() {
    AudioDeviceInfo info;
    info.id = "null";
    info.name = "Null Output (Headless / Testing)";
    info.backend = "Null";
    info.isExclusiveHardware = false;
    info.supportedRates = {44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000};
    info.supportedFormats = {
        SampleFormat::S16LE, SampleFormat::S24_3LE, SampleFormat::S24LE,
        SampleFormat::S32LE, SampleFormat::Float32, SampleFormat::Float64
    };
    return {info};
}

bool NullOutput::open(const std::string& deviceId,
                      const StreamFormat& desired,
                      StreamFormat& actual,
                      uint32_t bufferMs,
                      std::string* error) {
    (void)deviceId;
    (void)bufferMs;
    (void)error;
    actualFormat_ = desired;
    if (actualFormat_.sampleRate == 0) actualFormat_.sampleRate = 48000;
    if (actualFormat_.channels == 0) actualFormat_.channels = 2;
    if (actualFormat_.sampleFormat == SampleFormat::Unknown) actualFormat_.sampleFormat = SampleFormat::Float32;
    actualFormat_.bitsPerSample = sampleFormatBitDepth(actualFormat_.sampleFormat);
    actualFormat_.codecName = "Null";
    actual = actualFormat_;
    open_ = true;
    paused_ = false;
    return true;
}

size_t NullOutput::write(const void* data, size_t frames) {
    if (!open_ || !data || frames == 0) return 0;
    const size_t bytes = frames * actualFormat_.channels * bytesPerSample(actualFormat_.sampleFormat);
    if (capture_) {
        const auto* p = static_cast<const uint8_t*>(data);
        captured_.insert(captured_.end(), p, p + bytes);
    }
    totalFrames_.fetch_add(frames, std::memory_order_relaxed);
    totalBytes_.fetch_add(bytes, std::memory_order_relaxed);

    if (paceRealtime_ && !paused_ && actualFormat_.sampleRate > 0) {
        const auto us = static_cast<int64_t>(
            (static_cast<double>(frames) * 1000000.0) / static_cast<double>(actualFormat_.sampleRate));
        if (us > 0) std::this_thread::sleep_for(std::chrono::microseconds(us));
    }
    return frames;
}

void NullOutput::pause(bool paused) {
    paused_ = paused;
}

void NullOutput::drain() {}
void NullOutput::flush() {}

void NullOutput::close() {
    open_ = false;
    paused_ = false;
}

void NullOutput::resetCounters() {
    totalFrames_.store(0, std::memory_order_relaxed);
    totalBytes_.store(0, std::memory_order_relaxed);
    captured_.clear();
}

} // namespace harmonious
