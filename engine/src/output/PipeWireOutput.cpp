#include "harmonious/output/PipeWireOutput.h"
#include "pipewire_bridge.h"

#include <array>

namespace harmonious {

namespace {

int toBridgeFormat(SampleFormat fmt) {
    switch (fmt) {
    case SampleFormat::S16LE:   return 0;
    case SampleFormat::S24_3LE: return 1;
    case SampleFormat::S24LE:   return 2;
    case SampleFormat::S32LE:   return 3;
    case SampleFormat::Float32: return 4;
    default:                    return 4;
    }
}

SampleFormat fromBridgeFormat(int code) {
    switch (code) {
    case 0:  return SampleFormat::S16LE;
    case 1:  return SampleFormat::S24_3LE;
    case 2:  return SampleFormat::S24LE;
    case 3:  return SampleFormat::S32LE;
    case 4:  return SampleFormat::Float32;
    default: return SampleFormat::Float32;
    }
}

} // namespace

PipeWireOutput::~PipeWireOutput() {
    close();
}

std::vector<AudioDeviceInfo> PipeWireOutput::enumerateDevices() {
    std::vector<AudioDeviceInfo> out;
    std::array<HarmoniousPwSinkInfo, 32> sinks{};
    const int n = harmonious_pw_list_sinks(sinks.data(), static_cast<int>(sinks.size()));
    for (int i = 0; i < n; ++i) {
        AudioDeviceInfo info;
        info.id = sinks[i].id;
        info.name = sinks[i].name;
        info.backend = "PipeWire";
        info.isExclusiveHardware = false;
        info.supportedRates = {44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000};
        info.supportedFormats = {SampleFormat::Float32, SampleFormat::S32LE, SampleFormat::S24LE, SampleFormat::S16LE};
        out.push_back(std::move(info));
    }
    return out;
}

bool PipeWireOutput::open(const std::string& deviceId,
                          const StreamFormat& desired,
                          StreamFormat& actual,
                          uint32_t bufferMs,
                          std::string* error) {
    close();

    // PipeWire is a PCM float graph and cannot carry raw Native DSD bitstreams.
    // Explicitly reject DSD formats instead of silently falling through to Float32 (causes full-scale static).
    if (desired.sampleFormat == SampleFormat::DsdU32BE || desired.sampleFormat == SampleFormat::DsdU32LE) {
        if (error) {
            *error = "PipeWire does not support Native DSD; switch to ALSA Direct Hardware (hw:) for Native DSD.";
        }
        return false;
    }

    // PipeWire mixes natively in Float32; preserve integer format if user prefers S32LE/S16LE.
    const SampleFormat reqFmt = (desired.sampleFormat == SampleFormat::Float64)
        ? SampleFormat::Float32
        : (desired.sampleFormat == SampleFormat::Unknown ? SampleFormat::Float32 : desired.sampleFormat);

    uint32_t outRate = desired.sampleRate > 0 ? desired.sampleRate : 48000;
    int outFmtCode = toBridgeFormat(reqFmt);
    char errBuf[256] = {0};

    handle_ = harmonious_pw_open(
        deviceId.empty() ? "default" : deviceId.c_str(),
        outRate,
        desired.channels > 0 ? desired.channels : 2,
        outFmtCode,
        bufferMs,
        &outRate,
        &outFmtCode,
        errBuf,
        sizeof(errBuf));

    if (!handle_) {
        if (error) *error = errBuf[0] ? std::string(errBuf) : "Failed to open PipeWire stream.";
        return false;
    }

    actualFormat_.sampleRate = outRate;
    actualFormat_.channels = desired.channels > 0 ? desired.channels : 2;
    actualFormat_.sampleFormat = fromBridgeFormat(outFmtCode);
    actualFormat_.bitsPerSample = sampleFormatBitDepth(actualFormat_.sampleFormat);
    actualFormat_.codecName = "PipeWire";
    actual = actualFormat_;
    return true;
}

size_t PipeWireOutput::write(const void* data, size_t frames) {
    if (!handle_ || !data || frames == 0) return 0;
    const size_t frameBytes = actualFormat_.channels * bytesPerSample(actualFormat_.sampleFormat);
    if (frameBytes == 0) return 0;
    const size_t bytesWritten = harmonious_pw_write(handle_, data, frames * frameBytes);
    return bytesWritten / frameBytes;
}

void PipeWireOutput::pause(bool paused) {
    if (handle_) harmonious_pw_pause(handle_, paused ? 1 : 0);
}

void PipeWireOutput::drain() {
    if (handle_) harmonious_pw_drain(handle_);
}

void PipeWireOutput::flush() {
    if (handle_) harmonious_pw_flush(handle_);
}

void PipeWireOutput::close() {
    if (handle_) {
        harmonious_pw_close(handle_);
        handle_ = nullptr;
    }
    actualFormat_ = {};
}

double PipeWireOutput::latencyMs() const {
    return handle_ ? harmonious_pw_latency_ms(handle_) : 0.0;
}

uint64_t PipeWireOutput::xrunCount() const {
    return handle_ ? harmonious_pw_xruns(handle_) : 0;
}

} // namespace harmonious
