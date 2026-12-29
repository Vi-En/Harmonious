#include "harmonious/remix/StemSeparator.h"
#include "harmonious/decode/AudioDecoder.h"
#include "harmonious/dsp/SoxrResampler64.h"
#include "harmonious/remix/third_party/onnxruntime_c_api.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
}

#include <dlfcn.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

namespace harmonious {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kModelRate = 44100;
constexpr size_t kDefaultSegment = 343980; // 7.8s @ 44.1 kHz (htdemucs ONNX standard)

// FNV-1a 64-bit deterministic hash for stem cache folder names.
uint64_t fnv1a64(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

std::string resolveOrtLibPath(const std::string& moduleDir) {
    const std::string a = moduleDir + "/lib/libonnxruntime.so";
    std::error_code ec;
    if (fs::exists(a, ec)) return a;
    const std::string b = moduleDir + "/libonnxruntime.so";
    if (fs::exists(b, ec)) return b;
    return {};
}

std::string resolveModelPath(const std::string& moduleDir) {
    const std::string a = moduleDir + "/models/htdemucs.onnx";
    std::error_code ec;
    if (fs::exists(a, ec)) return a;
    const std::string b = moduleDir + "/htdemucs.onnx";
    if (fs::exists(b, ec)) return b;
    return {};
}
} // namespace

bool StemSet::complete() const {
    std::error_code ec;
    return !vocalsPath.empty() && fs::exists(vocalsPath, ec)
        && !drumsPath.empty() && fs::exists(drumsPath, ec)
        && !bassPath.empty() && fs::exists(bassPath, ec)
        && !otherPath.empty() && fs::exists(otherPath, ec);
}

std::string StemSeparator::trackCacheHash(const std::string& trackPath) {
    std::error_code ec;
    std::string key = trackPath;
    if (fs::exists(trackPath, ec)) {
        const auto sz = fs::file_size(trackPath, ec);
        if (!ec) key += "|" + std::to_string(sz);
        ec.clear();
        const auto mt = fs::last_write_time(trackPath, ec);
        if (!ec) key += "|" + std::to_string(mt.time_since_epoch().count());
    }
    char hex[24];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(fnv1a64(key)));
    return std::string(hex);
}

StemSet StemSeparator::cachedStemsForTrack(const std::string& trackPath, const std::string& cacheRoot) {
    StemSet s;
    const std::string dir = cacheRoot + "/" + trackCacheHash(trackPath);
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return s;
    const std::string v = dir + "/vocals.flac";
    const std::string d = dir + "/drums.flac";
    const std::string b = dir + "/bass.flac";
    const std::string o = dir + "/other.flac";
    if (fs::exists(v, ec) && fs::exists(d, ec) && fs::exists(b, ec) && fs::exists(o, ec)) {
        s.vocalsPath = v;
        s.drumsPath = d;
        s.bassPath = b;
        s.otherPath = o;
    }
    return s;
}

int64_t StemSeparator::cacheSizeBytes(const std::string& cacheRoot) {
    std::error_code ec;
    if (!fs::is_directory(cacheRoot, ec)) return 0;
    int64_t total = 0;
    for (auto it = fs::recursive_directory_iterator(cacheRoot, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); ++it) {
        if (ec) { ec.clear(); continue; }
        if (it->is_regular_file(ec)) {
            total += static_cast<int64_t>(it->file_size(ec));
        }
    }
    return total;
}

bool StemSeparator::clearCache(const std::string& cacheRoot) {
    std::error_code ec;
    if (!fs::exists(cacheRoot, ec)) return true;
    fs::remove_all(cacheRoot, ec);
    return !ec;
}

int64_t StemSeparator::enforceCacheLimit(const std::string& cacheRoot, int64_t maxBytes) {
    if (maxBytes <= 0) return cacheSizeBytes(cacheRoot);
    std::error_code ec;
    if (!fs::is_directory(cacheRoot, ec)) return 0;

    struct DirEntry {
        fs::path path;
        fs::file_time_type mtime;
        int64_t bytes = 0;
    };
    std::vector<DirEntry> dirs;
    int64_t total = 0;
    for (const auto& entry : fs::directory_iterator(cacheRoot, ec)) {
        if (!entry.is_directory(ec)) continue;
        DirEntry de;
        de.path = entry.path();
        de.mtime = entry.last_write_time(ec);
        for (const auto& f : fs::recursive_directory_iterator(entry.path(), ec)) {
            if (f.is_regular_file(ec)) de.bytes += static_cast<int64_t>(f.file_size(ec));
        }
        total += de.bytes;
        dirs.push_back(std::move(de));
    }
    if (total <= maxBytes) return total;

    std::sort(dirs.begin(), dirs.end(), [](const DirEntry& a, const DirEntry& b) {
        return a.mtime < b.mtime;
    });
    for (const auto& d : dirs) {
        if (total <= maxBytes) break;
        fs::remove_all(d.path, ec);
        total -= d.bytes;
    }
    return std::max<int64_t>(0, total);
}

bool StemSeparator::moduleAvailable(const std::string& moduleDir) {
    return !resolveOrtLibPath(moduleDir).empty() && !resolveModelPath(moduleDir).empty();
}

bool StemSeparator::writeFlacStereo24(const std::string& outPath,
                                      const double* interleaved,
                                      size_t frames,
                                      uint32_t sampleRate,
                                      std::string* error) {
    if (!interleaved || frames == 0 || sampleRate == 0) {
        if (error) *error = "Invalid audio buffer for FLAC export.";
        return false;
    }

    std::error_code ec;
    fs::create_directories(fs::path(outPath).parent_path(), ec);

    AVFormatContext* fmtCtx = nullptr;
    if (avformat_alloc_output_context2(&fmtCtx, nullptr, "flac", outPath.c_str()) < 0 || !fmtCtx) {
        if (error) *error = "Failed to allocate FLAC output context.";
        return false;
    }
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_FLAC);
    if (!codec) {
        avformat_free_context(fmtCtx);
        if (error) *error = "FFmpeg FLAC encoder not available.";
        return false;
    }
    AVStream* st = avformat_new_stream(fmtCtx, codec);
    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!st || !ctx) {
        if (ctx) avcodec_free_context(&ctx);
        avformat_free_context(fmtCtx);
        if (error) *error = "Failed to allocate FLAC stream context.";
        return false;
    }

    ctx->sample_rate = static_cast<int>(sampleRate);
    av_channel_layout_default(&ctx->ch_layout, 2);
    ctx->sample_fmt = AV_SAMPLE_FMT_S32;
    ctx->bits_per_raw_sample = 24;
    ctx->compression_level = 5;
    if (fmtCtx->oformat->flags & AVFMT_GLOBALHEADER) ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    if (avcodec_open2(ctx, codec, nullptr) < 0) {
        avcodec_free_context(&ctx);
        avformat_free_context(fmtCtx);
        if (error) *error = "Failed to open FLAC encoder.";
        return false;
    }
    avcodec_parameters_from_context(st->codecpar, ctx);
    st->time_base = {1, static_cast<int>(sampleRate)};

    if (!(fmtCtx->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&fmtCtx->pb, outPath.c_str(), AVIO_FLAG_WRITE) < 0) {
            avcodec_free_context(&ctx);
            avformat_free_context(fmtCtx);
            if (error) *error = "Failed to open output FLAC file for writing.";
            return false;
        }
    }
    if (avformat_write_header(fmtCtx, nullptr) < 0) {
        avio_closep(&fmtCtx->pb);
        avcodec_free_context(&ctx);
        avformat_free_context(fmtCtx);
        if (error) *error = "Failed to write FLAC header.";
        return false;
    }

    AVFrame* frame = av_frame_alloc();
    AVPacket* pkt = av_packet_alloc();
    const int frameSize = ctx->frame_size > 0 ? ctx->frame_size : 4096;
    frame->format = ctx->sample_fmt;
    frame->sample_rate = ctx->sample_rate;
    av_channel_layout_copy(&frame->ch_layout, &ctx->ch_layout);
    frame->nb_samples = frameSize;
    av_frame_get_buffer(frame, 0);

    auto drain = [&]() {
        while (avcodec_receive_packet(ctx, pkt) == 0) {
            av_packet_rescale_ts(pkt, ctx->time_base, st->time_base);
            pkt->stream_index = st->index;
            av_interleaved_write_frame(fmtCtx, pkt);
            av_packet_unref(pkt);
        }
    };

    size_t pos = 0;
    int64_t pts = 0;
    while (pos < frames) {
        const int n = static_cast<int>(std::min<size_t>(frameSize, frames - pos));
        av_frame_make_writable(frame);
        frame->nb_samples = n;
        frame->pts = pts;
        auto* dst = reinterpret_cast<int32_t*>(frame->data[0]);
        for (int i = 0; i < n; ++i) {
            for (int c = 0; c < 2; ++c) {
                const double s = std::clamp(interleaved[(pos + i) * 2 + c], -1.0, 1.0);
                // S32 container carrying exact 24-bit PCM shifted left by 8 bits
                const int32_t q24 = static_cast<int32_t>(std::llround(s * 8388607.0));
                dst[i * 2 + c] = q24 << 8;
            }
        }
        if (avcodec_send_frame(ctx, frame) >= 0) drain();
        pos += static_cast<size_t>(n);
        pts += n;
    }

    avcodec_send_frame(ctx, nullptr);
    drain();
    av_write_trailer(fmtCtx);

    av_frame_free(&frame);
    av_packet_free(&pkt);
    if (!(fmtCtx->oformat->flags & AVFMT_NOFILE)) avio_closep(&fmtCtx->pb);
    avcodec_free_context(&ctx);
    avformat_free_context(fmtCtx);
    return true;
}

bool StemSeparator::writeWavStereo24(const std::string& outPath,
                                     const double* interleaved,
                                     size_t frames,
                                     uint32_t sampleRate,
                                     std::string* error) {
    if (!interleaved || frames == 0 || sampleRate == 0) {
        if (error) *error = "Invalid audio buffer for WAV export.";
        return false;
    }
    std::error_code ec;
    fs::create_directories(fs::path(outPath).parent_path(), ec);
    std::ofstream f(outPath, std::ios::binary | std::ios::trunc);
    if (!f) {
        if (error) *error = "Failed to open output WAV file for writing.";
        return false;
    }
    const uint32_t channels = 2;
    const uint16_t bits = 24;
    const uint16_t blockAlign = channels * (bits / 8);
    const uint32_t byteRate = sampleRate * blockAlign;
    const uint32_t dataSize = static_cast<uint32_t>(frames * blockAlign);
    const uint32_t riffSize = 36 + dataSize;
    const uint32_t fmtSize = 16;
    const uint16_t pcmFmt = 1;

    f.write("RIFF", 4); f.write(reinterpret_cast<const char*>(&riffSize), 4);
    f.write("WAVEfmt ", 8); f.write(reinterpret_cast<const char*>(&fmtSize), 4);
    f.write(reinterpret_cast<const char*>(&pcmFmt), 2);
    f.write(reinterpret_cast<const char*>(&channels), 2);
    f.write(reinterpret_cast<const char*>(&sampleRate), 4);
    f.write(reinterpret_cast<const char*>(&byteRate), 4);
    f.write(reinterpret_cast<const char*>(&blockAlign), 2);
    f.write(reinterpret_cast<const char*>(&bits), 2);
    f.write("data", 4); f.write(reinterpret_cast<const char*>(&dataSize), 4);

    std::vector<uint8_t> buf(frames * blockAlign);
    for (size_t i = 0; i < frames * 2; ++i) {
        const double s = std::clamp(interleaved[i], -1.0, 1.0);
        const int32_t q = static_cast<int32_t>(std::llround(s * 8388607.0));
        buf[i * 3 + 0] = static_cast<uint8_t>(q & 0xFF);
        buf[i * 3 + 1] = static_cast<uint8_t>((q >> 8) & 0xFF);
        buf[i * 3 + 2] = static_cast<uint8_t>((q >> 16) & 0xFF);
    }
    f.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    return f.good();
}

bool StemSeparator::separateTrack(const std::string& trackPath,
                                  const std::string& moduleDir,
                                  const std::string& cacheRoot,
                                  int64_t maxCacheBytes,
                                  StemSet& outStems,
                                  const std::function<void(double, const std::string&)>& progress,
                                  std::atomic<bool>& cancel,
                                  std::string* error) {
    // Return immediately if stems are already cached.
    StemSet cached = cachedStemsForTrack(trackPath, cacheRoot);
    if (cached.complete()) {
        outStems = cached;
        if (progress) progress(1.0, "Loaded from stem cache");
        return true;
    }

    const std::string ortPath = resolveOrtLibPath(moduleDir);
    const std::string modelPath = resolveModelPath(moduleDir);
    if (ortPath.empty() || modelPath.empty()) {
        if (error) *error = "Remix Studio ONNX module is not installed.";
        return false;
    }

    // 1. Decode source track read-only & resample to 44.1 kHz stereo
    if (progress) progress(0.04, "Decoding source audio...");
    AudioDecoder dec;
    if (!dec.open(trackPath, error)) return false;

    const uint32_t srcRate = dec.format().sampleRate;
    const uint32_t srcCh = dec.format().channels;
    if (srcRate == 0 || srcCh == 0) {
        if (error) *error = "Invalid source audio format.";
        return false;
    }

    std::vector<double> stereoSrc;
    std::vector<double> chunk(4096 * srcCh);
    while (!cancel.load(std::memory_order_relaxed)) {
        const size_t got = dec.readFrames(chunk.data(), 4096);
        if (got == 0) break;
        const size_t base = stereoSrc.size();
        stereoSrc.resize(base + got * 2);
        for (size_t i = 0; i < got; ++i) {
            const double l = chunk[i * srcCh];
            const double r = (srcCh >= 2) ? chunk[i * srcCh + 1] : l;
            stereoSrc[base + i * 2 + 0] = l;
            stereoSrc[base + i * 2 + 1] = r;
        }
    }
    dec.close();
    if (cancel.load()) {
        if (error) *error = "Cancelled.";
        return false;
    }
    if (stereoSrc.empty()) {
        if (error) *error = "Decoded audio is empty.";
        return false;
    }

    std::vector<double> stereo44;
    if (srcRate == kModelRate) {
        stereo44 = std::move(stereoSrc);
    } else {
        SoxrResampler64 rs;
        ResamplerConfig rcfg;
        rcfg.mode = ResamplerMode::FixedRate;
        rcfg.fixedTargetRate = kModelRate;
        rcfg.quality = ResamplerQuality::VeryHigh;
        if (!rs.configure(srcRate, kModelRate, 2, rcfg)) {
            if (error) *error = "Failed to resample audio to 44.1 kHz.";
            return false;
        }
        rs.process(stereoSrc.data(), stereoSrc.size() / 2, stereo44);
        rs.flush(stereo44);
    }
    const size_t totalFrames = stereo44.size() / 2;

    // 2. Dynamically load ONNX Runtime C API via dlopen
    if (progress) progress(0.10, "Loading ONNX Runtime...");
    void* handle = dlopen(ortPath.c_str(), RTLD_LAZY | RTLD_LOCAL);
    if (!handle) {
        if (error) *error = std::string("dlopen libonnxruntime.so failed: ") + (dlerror() ? dlerror() : "unknown");
        return false;
    }
    auto cleanupLib = [&]() { dlclose(handle); };

    using OrtGetApiBaseFn = const OrtApiBase* (*)(void);
    auto getApiBase = reinterpret_cast<OrtGetApiBaseFn>(dlsym(handle, "OrtGetApiBase"));
    if (!getApiBase) {
        cleanupLib();
        if (error) *error = "OrtGetApiBase symbol missing in libonnxruntime.so.";
        return false;
    }
    const OrtApi* ort = getApiBase()->GetApi(17);
    if (!ort) ort = getApiBase()->GetApi(ORT_API_VERSION);
    if (!ort) {
        cleanupLib();
        if (error) *error = "Unsupported ONNX Runtime C API version.";
        return false;
    }

    OrtEnv* env = nullptr;
    OrtSessionOptions* opts = nullptr;
    OrtSession* session = nullptr;
    OrtMemoryInfo* memInfo = nullptr;
    OrtAllocator* alloc = nullptr;

    auto checkStatus = [&](OrtStatus* st) -> bool {
        if (!st) return true;
        if (error) *error = ort->GetErrorMessage(st);
        ort->ReleaseStatus(st);
        return false;
    };
    auto freeOrtStr = [&](char*& ptr) {
        if (!ptr || !alloc) return;
        if (OrtStatus* st = ort->AllocatorFree(alloc, ptr)) ort->ReleaseStatus(st);
        ptr = nullptr;
    };

    auto cleanupOrt = [&]() {
        if (memInfo) ort->ReleaseMemoryInfo(memInfo);
        if (session) ort->ReleaseSession(session);
        if (opts) ort->ReleaseSessionOptions(opts);
        if (env) ort->ReleaseEnv(env);
        cleanupLib();
    };

    if (!checkStatus(ort->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "harmonious-remix", &env))
        || !checkStatus(ort->CreateSessionOptions(&opts))
        || !checkStatus(ort->SetIntraOpNumThreads(opts, 0))
        || !checkStatus(ort->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_EXTENDED))
        || !checkStatus(ort->CreateSession(env, modelPath.c_str(), opts, &session))
        || !checkStatus(ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memInfo))
        || !checkStatus(ort->GetAllocatorWithDefaultOptions(&alloc))) {
        cleanupOrt();
        return false;
    }

    char* inputName = nullptr;
    char* outputName = nullptr;
    if (!checkStatus(ort->SessionGetInputName(session, 0, alloc, &inputName))
        || !checkStatus(ort->SessionGetOutputName(session, 0, alloc, &outputName))) {
        freeOrtStr(inputName);
        freeOrtStr(outputName);
        cleanupOrt();
        return false;
    }

    // 3. Determine segment length (default 343980 for htdemucs)
    size_t segLen = kDefaultSegment;
    OrtTypeInfo* inTypeInfo = nullptr;
    if (ort->SessionGetInputTypeInfo(session, 0, &inTypeInfo) == nullptr && inTypeInfo) {
        const OrtTensorTypeAndShapeInfo* shapeInfo = nullptr;
        if (ort->CastTypeInfoToTensorInfo(inTypeInfo, &shapeInfo) == nullptr && shapeInfo) {
            size_t dimCount = 0;
            if (ort->GetDimensionsCount(shapeInfo, &dimCount) == nullptr && dimCount == 3) {
                int64_t dims[3] = {};
                if (ort->GetDimensions(shapeInfo, dims, 3) == nullptr && dims[2] > 0) {
                    segLen = static_cast<size_t>(dims[2]);
                }
            }
        }
        ort->ReleaseTypeInfo(inTypeInfo);
    }

    // 4. Overlap-add 4-stem inference (25% overlap, Hann window)
    const size_t hop = std::max<size_t>(1, segLen * 3 / 4);
    const size_t numChunks = (totalFrames <= segLen) ? 1 : ((totalFrames - segLen + hop - 1) / hop + 1);

    std::vector<float> win(segLen);
    for (size_t i = 0; i < segLen; ++i) {
        win[i] = static_cast<float>(0.5 * (1.0 - std::cos(2.0 * kPi * i / (segLen - 1))));
    }

    // Output stems in htdemucs order: 0=drums, 1=bass, 2=other, 3=vocals
    std::array<std::vector<double>, 4> stemsAcc;
    for (auto& v : stemsAcc) v.assign(totalFrames * 2, 0.0);
    std::vector<double> weightAcc(totalFrames, 0.0);

    std::vector<float> inTensorData(2 * segLen, 0.0f);
    const int64_t inShape[3] = {1, 2, static_cast<int64_t>(segLen)};
    const char* inNames[1] = {inputName};
    const char* outNames[1] = {outputName};

    for (size_t ci = 0; ci < numChunks; ++ci) {
        if (cancel.load()) {
            freeOrtStr(inputName);
            freeOrtStr(outputName);
            cleanupOrt();
            if (error) *error = "Cancelled.";
            return false;
        }
        if (progress) {
            progress(0.12 + 0.78 * (static_cast<double>(ci) / static_cast<double>(numChunks)),
                     "Separating stems (" + std::to_string(ci + 1) + "/" + std::to_string(numChunks) + ")...");
        }

        const size_t start = ci * hop;
        std::fill(inTensorData.begin(), inTensorData.end(), 0.0f);
        for (size_t i = 0; i < segLen && (start + i) < totalFrames; ++i) {
            inTensorData[i] = static_cast<float>(stereo44[(start + i) * 2 + 0]);
            inTensorData[segLen + i] = static_cast<float>(stereo44[(start + i) * 2 + 1]);
        }

        OrtValue* inTensor = nullptr;
        OrtValue* outTensor = nullptr;
        if (!checkStatus(ort->CreateTensorWithDataAsOrtValue(
                memInfo, inTensorData.data(), inTensorData.size() * sizeof(float),
                inShape, 3, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inTensor))
            || !checkStatus(ort->Run(session, nullptr, inNames, &inTensor, 1, outNames, 1, &outTensor))) {
            if (inTensor) ort->ReleaseValue(inTensor);
            if (outTensor) ort->ReleaseValue(outTensor);
            freeOrtStr(inputName);
            freeOrtStr(outputName);
            cleanupOrt();
            return false;
        }

        float* outData = nullptr;
        if (!checkStatus(ort->GetTensorMutableData(outTensor, reinterpret_cast<void**>(&outData)))) {
            ort->ReleaseValue(inTensor);
            ort->ReleaseValue(outTensor);
            freeOrtStr(inputName);
            freeOrtStr(outputName);
            cleanupOrt();
            return false;
        }

        // Accumulate [1, 4, 2, segLen] -> stemsAcc[s][frame*2 + ch]
        const size_t validN = std::min(segLen, totalFrames - start);
        for (size_t i = 0; i < validN; ++i) {
            const double w = win[i];
            weightAcc[start + i] += w;
            for (size_t s = 0; s < 4; ++s) {
                const float* lPtr = outData + (s * 2 + 0) * segLen;
                const float* rPtr = outData + (s * 2 + 1) * segLen;
                stemsAcc[s][(start + i) * 2 + 0] += static_cast<double>(lPtr[i]) * w;
                stemsAcc[s][(start + i) * 2 + 1] += static_cast<double>(rPtr[i]) * w;
            }
        }

        ort->ReleaseValue(inTensor);
        ort->ReleaseValue(outTensor);
    }

    freeOrtStr(inputName);
    freeOrtStr(outputName);
    cleanupOrt();

    // Normalize by overlap weight window
    for (size_t i = 0; i < totalFrames; ++i) {
        if (weightAcc[i] > 1e-6) {
            const double inv = 1.0 / weightAcc[i];
            for (size_t s = 0; s < 4; ++s) {
                stemsAcc[s][i * 2 + 0] *= inv;
                stemsAcc[s][i * 2 + 1] *= inv;
            }
        }
    }

    // 5. Write lossless 24-bit FLAC stems into cache directory (original track untouched!)
    if (progress) progress(0.92, "Encoding lossless FLAC stems...");
    const std::string outDir = cacheRoot + "/" + trackCacheHash(trackPath);
    std::error_code ec;
    fs::create_directories(outDir, ec);

    // Map htdemucs output order [drums=0, bass=1, other=2, vocals=3]
    const std::array<std::pair<size_t, std::string>, 4> mapping = {{
        {3, outDir + "/vocals.flac"},
        {0, outDir + "/drums.flac"},
        {1, outDir + "/bass.flac"},
        {2, outDir + "/other.flac"}
    }};
    for (const auto& [idx, path] : mapping) {
        if (!writeFlacStereo24(path, stemsAcc[idx].data(), totalFrames, kModelRate, error)) {
            return false;
        }
    }

    enforceCacheLimit(cacheRoot, maxCacheBytes);
    outStems = {outDir + "/vocals.flac", outDir + "/drums.flac", outDir + "/bass.flac", outDir + "/other.flac"};
    if (progress) progress(1.0, "Complete");
    return true;
}

} // namespace harmonious
