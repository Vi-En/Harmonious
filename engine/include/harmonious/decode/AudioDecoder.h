#pragma once

#include "harmonious/core/AudioFormat.h"
#include "harmonious/dsp/DspConfig.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct AVFormatContext;
struct AVCodecContext;
struct SwrContext;
struct AVPacket;
struct AVFrame;

namespace harmonious {

class AudioDecoder {
public:
    AudioDecoder();
    ~AudioDecoder();

    AudioDecoder(const AudioDecoder&) = delete;
    AudioDecoder& operator=(const AudioDecoder&) = delete;

    // Strictly local regular files only (protocol_whitelist=file).
    // Optional startSec/endSec restrict decoding to a CUE sheet track segment.
    bool open(const std::string& path,
              std::string* error = nullptr,
              double startSec = 0.0,
              double endSec = 0.0);
    void close();

    bool isOpen() const { return open_; }
    const std::string& path() const { return path_; }
    const StreamFormat& format() const { return format_; }
    const TrackReplayGainInfo& replayGain() const { return replayGain_; }

    double durationSeconds() const { return durationSec_; }
    double fileDurationSeconds() const { return fileDurationSec_; }
    double segmentStartSeconds() const { return segmentStartSec_; }
    double segmentEndSeconds() const { return segmentEndSec_; }
    double currentSeconds() const;
    int64_t totalFramesRead() const { return framesRead_; }

    // Reads up to maxFrames of interleaved 64-bit double PCM at the NATIVE source sample rate.
    // Returns 0 on EOF, segment end, or error.
    size_t readFrames(double* dst, size_t maxFrames);
    bool seekSeconds(double seconds);

    static bool isLocalRegularFile(const std::string& path);
    // Fast header-only probe (no codec open or SwrContext allocation) for library scanning.
    static bool probeFormat(const std::string& path,
                            StreamFormat& outFmt,
                            double& outDurationSec,
                            TrackReplayGainInfo& outRg);

private:
    void parseReplayGainTags();
    bool decodeNextPacket();

    std::string path_;
    bool open_ = false;
    bool eof_ = false;
    int audioStreamIndex_ = -1;

    AVFormatContext* fmtCtx_ = nullptr;
    AVCodecContext* codecCtx_ = nullptr;
    SwrContext* swrCtx_ = nullptr;
    AVPacket* packet_ = nullptr;
    AVFrame* frame_ = nullptr;

    StreamFormat format_{};
    TrackReplayGainInfo replayGain_{};
    double fileDurationSec_ = 0.0;
    double durationSec_ = 0.0;
    double segmentStartSec_ = 0.0;
    double segmentEndSec_ = 0.0;
    int64_t segmentStartFrame_ = 0;
    int64_t segmentEndFrame_ = 0;
    int64_t framesRead_ = 0;
    bool needPtsCheck_ = false;
    int64_t seekTargetAbsFrame_ = 0;
    int64_t pendingDiscardFrames_ = 0;

    std::vector<double> pending_;
    size_t pendingOffset_ = 0;
};

} // namespace harmonious
