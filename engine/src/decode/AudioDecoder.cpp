#include "harmonious/decode/AudioDecoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

namespace harmonious {

namespace {

std::string toLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool parseDbValue(const char* raw, double& out) {
    if (!raw || !*raw) return false;
    char* end = nullptr;
    const double val = std::strtod(raw, &end);
    if (end == raw || !std::isfinite(val)) return false;
    out = val;
    return true;
}

void scanDictForReplayGain(AVDictionary* dict, TrackReplayGainInfo& rg) {
    if (!dict) return;
    AVDictionaryEntry* entry = nullptr;
    while ((entry = av_dict_get(dict, "", entry, AV_DICT_IGNORE_SUFFIX))) {
        const std::string key = toLowerAscii(entry->key ? entry->key : "");
        double val = 0.0;
        if (!parseDbValue(entry->value, val)) continue;

        if (key == "replaygain_track_gain") {
            rg.trackGainDb = val;
            rg.hasTrackGain = true;
        } else if (key == "replaygain_track_peak") {
            rg.trackPeak = val;
        } else if (key == "replaygain_album_gain") {
            rg.albumGainDb = val;
            rg.hasAlbumGain = true;
        } else if (key == "replaygain_album_peak") {
            rg.albumPeak = val;
        } else if (key == "r128_track_gain" && !rg.hasTrackGain) {
            // RFC 7845 Opus Q7.8 fixed-point gain (relative to -23 LUFS; shift +5 dB for -18 LUFS RG reference).
            rg.trackGainDb = (val / 256.0) + 5.0;
            rg.hasTrackGain = true;
        } else if (key == "r128_album_gain" && !rg.hasAlbumGain) {
            rg.albumGainDb = (val / 256.0) + 5.0;
            rg.hasAlbumGain = true;
        }
    }
}

SampleFormat avSampleFmtToHarmonious(AVSampleFormat fmt, uint32_t bitsPerRaw) {
    switch (fmt) {
    case AV_SAMPLE_FMT_U8:
    case AV_SAMPLE_FMT_U8P:
    case AV_SAMPLE_FMT_S16:
    case AV_SAMPLE_FMT_S16P:
        return SampleFormat::S16LE;
    case AV_SAMPLE_FMT_S32:
    case AV_SAMPLE_FMT_S32P:
        if (bitsPerRaw > 0 && bitsPerRaw <= 24) return SampleFormat::S24LE;
        return SampleFormat::S32LE;
    case AV_SAMPLE_FMT_FLT:
    case AV_SAMPLE_FMT_FLTP:
        return SampleFormat::Float32;
    case AV_SAMPLE_FMT_DBL:
    case AV_SAMPLE_FMT_DBLP:
        return SampleFormat::Float64;
    default:
        return SampleFormat::S32LE;
    }
}

} // namespace

bool AudioDecoder::isLocalRegularFile(const std::string& path) {
    if (path.empty()) return false;
    if (path.find("://") != std::string::npos) return false;
    std::error_code ec;
    return fs::is_regular_file(path, ec) && !ec;
}

bool AudioDecoder::probeFormat(const std::string& path,
                               StreamFormat& outFmt,
                               double& outDurationSec,
                               TrackReplayGainInfo& outRg) {
    outFmt = {};
    outDurationSec = 0.0;
    outRg = {};
    if (!isLocalRegularFile(path)) return false;

    AVFormatContext* fmtCtx = nullptr;
    AVDictionary* openOpts = nullptr;
    av_dict_set(&openOpts, "protocol_whitelist", "file", 0);
    const int openRc = avformat_open_input(&fmtCtx, path.c_str(), nullptr, &openOpts);
    av_dict_free(&openOpts);
    if (openRc < 0 || !fmtCtx) return false;

    if (avformat_find_stream_info(fmtCtx, nullptr) < 0) {
        avformat_close_input(&fmtCtx);
        return false;
    }

    int streamIdx = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (streamIdx < 0) {
        avformat_close_input(&fmtCtx);
        return false;
    }

    const AVStream* st = fmtCtx->streams[streamIdx];
    const AVCodecParameters* par = st->codecpar;
    const AVCodecDescriptor* desc = avcodec_descriptor_get(par->codec_id);
    const std::string codecName = (desc && desc->name) ? desc->name : "";
    const bool isDsd = codecName.rfind("dsd_", 0) == 0;

    uint32_t bits = static_cast<uint32_t>(
        par->bits_per_raw_sample > 0 ? par->bits_per_raw_sample :
        par->bits_per_coded_sample > 0 ? par->bits_per_coded_sample :
        av_get_bytes_per_sample(static_cast<AVSampleFormat>(par->format)) * 8);
    if (isDsd) bits = 1;

    outFmt.sampleRate = static_cast<uint32_t>(par->sample_rate > 0 ? par->sample_rate : 0);
    outFmt.channels = static_cast<uint32_t>(par->ch_layout.nb_channels > 0 ? par->ch_layout.nb_channels : 0);
    outFmt.bitsPerSample = bits;
    outFmt.sampleFormat = avSampleFmtToHarmonious(static_cast<AVSampleFormat>(par->format), bits);
    outFmt.codecName = codecName;
    outFmt.bitrate = par->bit_rate > 0 ? par->bit_rate : fmtCtx->bit_rate;
    outFmt.isDsd = isDsd;

    if (fmtCtx->duration > 0) {
        outDurationSec = static_cast<double>(fmtCtx->duration) / static_cast<double>(AV_TIME_BASE);
    } else if (st->duration > 0 && st->time_base.den > 0) {
        outDurationSec = static_cast<double>(st->duration) * av_q2d(st->time_base);
    }

    scanDictForReplayGain(fmtCtx->metadata, outRg);
    scanDictForReplayGain(st->metadata, outRg);

    avformat_close_input(&fmtCtx);
    return outFmt.isValid();
}

AudioDecoder::AudioDecoder() = default;

AudioDecoder::~AudioDecoder() {
    close();
}

void AudioDecoder::parseReplayGainTags() {
    replayGain_ = {};
    if (!fmtCtx_) return;
    scanDictForReplayGain(fmtCtx_->metadata, replayGain_);
    if (audioStreamIndex_ >= 0 && audioStreamIndex_ < static_cast<int>(fmtCtx_->nb_streams)) {
        scanDictForReplayGain(fmtCtx_->streams[audioStreamIndex_]->metadata, replayGain_);
    }
}

bool AudioDecoder::open(const std::string& path, std::string* error, double startSec, double endSec) {
    close();

    // Strict offline guard: reject URLs, streams, pipes, directories, and missing files.
    if (!isLocalRegularFile(path)) {
        if (error) *error = "Offline-only decoder rejected non-local or missing file: " + path;
        return false;
    }

    AVDictionary* openOpts = nullptr;
    av_dict_set(&openOpts, "protocol_whitelist", "file", 0);
    const int openRc = avformat_open_input(&fmtCtx_, path.c_str(), nullptr, &openOpts);
    av_dict_free(&openOpts);

    if (openRc < 0) {
        if (error) *error = "Failed to open audio file: " + path;
        close();
        return false;
    }

    if (avformat_find_stream_info(fmtCtx_, nullptr) < 0) {
        if (error) *error = "Failed to read stream info: " + path;
        close();
        return false;
    }

    const AVCodec* codec = nullptr;
    audioStreamIndex_ = av_find_best_stream(fmtCtx_, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (audioStreamIndex_ < 0 || !codec) {
        if (error) *error = "No decodable audio stream found: " + path;
        close();
        return false;
    }

    AVStream* st = fmtCtx_->streams[audioStreamIndex_];
    codecCtx_ = avcodec_alloc_context3(codec);
    if (!codecCtx_) {
        if (error) *error = "Failed to allocate codec context.";
        close();
        return false;
    }

    if (avcodec_parameters_to_context(codecCtx_, st->codecpar) < 0) {
        if (error) *error = "Failed to copy codec parameters.";
        close();
        return false;
    }

    codecCtx_->request_sample_fmt = AV_SAMPLE_FMT_DBL;

    if (avcodec_open2(codecCtx_, codec, nullptr) < 0) {
        if (error) *error = "Failed to open audio decoder.";
        close();
        return false;
    }

    const int channels = codecCtx_->ch_layout.nb_channels > 0
        ? codecCtx_->ch_layout.nb_channels
        : 2;
    const int sampleRate = codecCtx_->sample_rate > 0 ? codecCtx_->sample_rate : 48000;

    AVChannelLayout outLayout{};
    if (codecCtx_->ch_layout.nb_channels > 0) {
        av_channel_layout_copy(&outLayout, &codecCtx_->ch_layout);
    } else {
        av_channel_layout_default(&outLayout, channels);
    }

    AVChannelLayout inLayout{};
    if (codecCtx_->ch_layout.nb_channels > 0) {
        av_channel_layout_copy(&inLayout, &codecCtx_->ch_layout);
    } else {
        av_channel_layout_default(&inLayout, channels);
    }

    // Use libswresample STRICTLY for sample-format conversion -> AV_SAMPLE_FMT_DBL at native rate.
    if (swr_alloc_set_opts2(&swrCtx_,
                            &outLayout, AV_SAMPLE_FMT_DBL, sampleRate,
                            &inLayout, codecCtx_->sample_fmt, sampleRate,
                            0, nullptr) < 0 || !swrCtx_ || swr_init(swrCtx_) < 0) {
        av_channel_layout_uninit(&outLayout);
        av_channel_layout_uninit(&inLayout);
        if (error) *error = "Failed to initialize sample format converter.";
        close();
        return false;
    }

    av_channel_layout_uninit(&outLayout);
    av_channel_layout_uninit(&inLayout);

    packet_ = av_packet_alloc();
    frame_ = av_frame_alloc();
    if (!packet_ || !frame_) {
        if (error) *error = "Failed to allocate FFmpeg packet/frame.";
        close();
        return false;
    }

    const std::string codecName = codec->name ? codec->name : "";
    const bool isDsd = codecName.rfind("dsd_", 0) == 0;
    uint32_t bits = static_cast<uint32_t>(
        codecCtx_->bits_per_raw_sample > 0 ? codecCtx_->bits_per_raw_sample :
        st->codecpar->bits_per_coded_sample > 0 ? st->codecpar->bits_per_coded_sample :
        av_get_bytes_per_sample(codecCtx_->sample_fmt) * 8);
    if (isDsd) bits = 1;

    format_.sampleRate = static_cast<uint32_t>(sampleRate);
    format_.channels = static_cast<uint32_t>(channels);
    format_.bitsPerSample = bits;
    format_.sampleFormat = avSampleFmtToHarmonious(codecCtx_->sample_fmt, bits);
    format_.codecName = codecName;
    format_.bitrate = codecCtx_->bit_rate > 0 ? codecCtx_->bit_rate : fmtCtx_->bit_rate;
    format_.isDsd = isDsd;

    if (fmtCtx_->duration > 0) {
        fileDurationSec_ = static_cast<double>(fmtCtx_->duration) / static_cast<double>(AV_TIME_BASE);
    } else if (st->duration > 0 && st->time_base.den > 0) {
        fileDurationSec_ = static_cast<double>(st->duration) * av_q2d(st->time_base);
    } else {
        fileDurationSec_ = 0.0;
    }

    parseReplayGainTags();

    path_ = path;
    pending_.clear();
    pendingOffset_ = 0;
    eof_ = false;
    open_ = true;

    segmentStartSec_ = std::max(0.0, startSec);
    segmentEndSec_ = (endSec > segmentStartSec_) ? endSec : 0.0;
    segmentStartFrame_ = static_cast<int64_t>(std::llround(segmentStartSec_ * static_cast<double>(sampleRate)));
    segmentEndFrame_ = (segmentEndSec_ > 0.0)
        ? static_cast<int64_t>(std::llround(segmentEndSec_ * static_cast<double>(sampleRate)))
        : 0;
    if (segmentEndSec_ > 0.0) {
        durationSec_ = segmentEndSec_ - segmentStartSec_;
    } else if (fileDurationSec_ > segmentStartSec_) {
        durationSec_ = fileDurationSec_ - segmentStartSec_;
    } else {
        durationSec_ = fileDurationSec_;
    }

    framesRead_ = 0;
    if (segmentStartSec_ > 0.0) {
        seekSeconds(0.0);
    }
    return true;
}

void AudioDecoder::close() {
    if (packet_) av_packet_free(&packet_);
    if (frame_) av_frame_free(&frame_);
    if (swrCtx_) swr_free(&swrCtx_);
    if (codecCtx_) avcodec_free_context(&codecCtx_);
    if (fmtCtx_) avformat_close_input(&fmtCtx_);
    audioStreamIndex_ = -1;
    pending_.clear();
    pendingOffset_ = 0;
    open_ = false;
    eof_ = false;
    fileDurationSec_ = 0.0;
    durationSec_ = 0.0;
    segmentStartSec_ = 0.0;
    segmentEndSec_ = 0.0;
    segmentStartFrame_ = 0;
    segmentEndFrame_ = 0;
    framesRead_ = 0;
    needPtsCheck_ = false;
    seekTargetAbsFrame_ = 0;
    pendingDiscardFrames_ = 0;
    format_ = {};
    replayGain_ = {};
    path_.clear();
}

double AudioDecoder::currentSeconds() const {
    if (!open_ || format_.sampleRate == 0) return 0.0;
    return static_cast<double>(framesRead_) / static_cast<double>(format_.sampleRate);
}

bool AudioDecoder::decodeNextPacket() {
    if (!open_ || eof_) return false;

    for (;;) {
        const int recvRet = avcodec_receive_frame(codecCtx_, frame_);
        if (recvRet == 0) {
            const int inSamples = frame_->nb_samples;
            if (inSamples <= 0) {
                av_frame_unref(frame_);
                continue;
            }

            if (needPtsCheck_ && audioStreamIndex_ >= 0 && format_.sampleRate > 0) {
                const AVStream* st = fmtCtx_->streams[audioStreamIndex_];
                const int64_t rawTs = (frame_->best_effort_timestamp != AV_NOPTS_VALUE)
                    ? frame_->best_effort_timestamp
                    : frame_->pts;
                if (rawTs != AV_NOPTS_VALUE && st->time_base.den > 0) {
                    const double ptsSec = static_cast<double>(rawTs) * av_q2d(st->time_base);
                    const int64_t ptsAbsFrame = static_cast<int64_t>(
                        std::llround(ptsSec * static_cast<double>(format_.sampleRate)));
                    const int64_t delta = seekTargetAbsFrame_ - ptsAbsFrame;
                    if (delta > 0 && delta < static_cast<int64_t>(format_.sampleRate) * 30) {
                        pendingDiscardFrames_ = delta;
                    } else {
                        pendingDiscardFrames_ = 0;
                    }
                } else {
                    pendingDiscardFrames_ = 0;
                }
                needPtsCheck_ = false;
            }

            const int outCap = swr_get_out_samples(swrCtx_, inSamples) + 32;
            pending_.resize(static_cast<size_t>(outCap) * format_.channels);
            uint8_t* outPtrs[1] = {reinterpret_cast<uint8_t*>(pending_.data())};
            const uint8_t** inPtrs = const_cast<const uint8_t**>(
                const_cast<uint8_t* const*>(frame_->extended_data));

            const int converted = swr_convert(swrCtx_, outPtrs, outCap, inPtrs, inSamples);
            av_frame_unref(frame_);
            if (converted > 0) {
                size_t startFrame = 0;
                if (pendingDiscardFrames_ > 0) {
                    const int64_t drop = std::min<int64_t>(pendingDiscardFrames_, converted);
                    startFrame = static_cast<size_t>(drop);
                    pendingDiscardFrames_ -= drop;
                    if (startFrame >= static_cast<size_t>(converted)) {
                        continue; // entire decoded frame precedes seek target
                    }
                }
                pending_.resize(static_cast<size_t>(converted) * format_.channels);
                pendingOffset_ = startFrame * format_.channels;
                return true;
            }
            continue;
        }

        if (recvRet == AVERROR_EOF) {
            const int delayed = swr_get_out_samples(swrCtx_, 0);
            if (delayed > 0) {
                pending_.resize(static_cast<size_t>(delayed) * format_.channels);
                uint8_t* outPtrs[1] = {reinterpret_cast<uint8_t*>(pending_.data())};
                const int converted = swr_convert(swrCtx_, outPtrs, delayed, nullptr, 0);
                if (converted > 0) {
                    pending_.resize(static_cast<size_t>(converted) * format_.channels);
                    pendingOffset_ = 0;
                    eof_ = true;
                    return true;
                }
            }
            eof_ = true;
            return false;
        }

        if (recvRet != AVERROR(EAGAIN)) {
            eof_ = true;
            return false;
        }

        for (;;) {
            const int readRet = av_read_frame(fmtCtx_, packet_);
            if (readRet < 0) {
                avcodec_send_packet(codecCtx_, nullptr);
                break;
            }
            if (packet_->stream_index == audioStreamIndex_) {
                avcodec_send_packet(codecCtx_, packet_);
                av_packet_unref(packet_);
                break;
            }
            av_packet_unref(packet_);
        }
    }
}

size_t AudioDecoder::readFrames(double* dst, size_t maxFrames) {
    if (!open_ || !dst || maxFrames == 0 || format_.channels == 0) return 0;

    size_t limitFrames = maxFrames;
    if (segmentEndFrame_ > segmentStartFrame_) {
        const int64_t segLen = segmentEndFrame_ - segmentStartFrame_;
        if (framesRead_ >= segLen) return 0;
        limitFrames = std::min<size_t>(limitFrames, static_cast<size_t>(segLen - framesRead_));
    }

    const size_t ch = format_.channels;
    size_t written = 0;

    while (written < limitFrames) {
        const size_t availSamples = pending_.size() > pendingOffset_
            ? (pending_.size() - pendingOffset_)
            : 0;
        const size_t availFrames = availSamples / ch;

        if (availFrames > 0) {
            const size_t toCopy = std::min(limitFrames - written, availFrames);
            std::memcpy(dst + written * ch,
                        pending_.data() + pendingOffset_,
                        toCopy * ch * sizeof(double));
            pendingOffset_ += toCopy * ch;
            written += toCopy;
        } else {
            if (!decodeNextPacket()) break;
        }
    }

    framesRead_ += static_cast<int64_t>(written);
    return written;
}

bool AudioDecoder::seekSeconds(double seconds) {
    if (!open_ || !fmtCtx_ || audioStreamIndex_ < 0) return false;

    const double localClamped = std::clamp(seconds, 0.0,
                                           durationSec_ > 0.0 ? durationSec_ : std::max(0.0, seconds));
    const double absTarget = segmentStartSec_ + localClamped;

    AVStream* st = fmtCtx_->streams[audioStreamIndex_];
    const int64_t ts = av_rescale_q(
        static_cast<int64_t>(absTarget * static_cast<double>(AV_TIME_BASE)),
        AV_TIME_BASE_Q,
        st->time_base);

    if (av_seek_frame(fmtCtx_, audioStreamIndex_, ts, AVSEEK_FLAG_BACKWARD) < 0) {
        return false;
    }

    avcodec_flush_buffers(codecCtx_);
    swr_close(swrCtx_);
    swr_init(swrCtx_);
    pending_.clear();
    pendingOffset_ = 0;
    eof_ = false;
    framesRead_ = static_cast<int64_t>(std::llround(localClamped * static_cast<double>(format_.sampleRate)));
    seekTargetAbsFrame_ = static_cast<int64_t>(std::llround(absTarget * static_cast<double>(format_.sampleRate)));
    pendingDiscardFrames_ = 0;
    needPtsCheck_ = true;
    return true;
}

} // namespace harmonious
