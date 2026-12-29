#include "harmonious/remix/StemSeparator.h"
#include "harmonious/decode/AudioDecoder.h"
#include "harmonious/dsp/FftwMutex.h"
#include "harmonious/dsp/SoxrResampler64.h"
#include "harmonious/remix/third_party/onnxruntime_c_api.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
}

#include <dlfcn.h>
#include <fftw3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

namespace harmonious {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kModelRate = 44100;
constexpr size_t kDefaultSegment = 343980; // 7.8s @ 44.1 kHz (htdemucs ONNX standard)

std::atomic<uint64_t> g_tmpCounter{1};
std::mutex g_ortMutex;

// FNV-1a 64-bit deterministic hash for stem cache folder names.
uint64_t fnv1a64(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

size_t reflectIndex(int64_t idx, size_t len) {
    if (len <= 1) return 0;
    const int64_t period = static_cast<int64_t>(len - 1) * 2;
    int64_t m = idx % period;
    if (m < 0) m += period;
    if (m >= static_cast<int64_t>(len)) m = period - m;
    return static_cast<size_t>(m);
}

std::string resolveOrtLibPath(const std::string& moduleDir) {
    std::error_code ec;
    const std::string a = moduleDir + "/lib/libonnxruntime.so";
    if (fs::exists(a, ec)) return a;
    const std::string b = moduleDir + "/libonnxruntime.so";
    if (fs::exists(b, ec)) return b;
    return {};
}

// Tiny JSON string extractor for module.json "model_file" field (no extra dep).
std::string readModuleJsonModelFile(const std::string& moduleDir) {
    std::ifstream f(moduleDir + "/module.json");
    if (!f) return {};
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const size_t kPos = content.find("\"model_file\"");
    if (kPos == std::string::npos) return {};
    const size_t cPos = content.find(':', kPos + 12);
    if (cPos == std::string::npos) return {};
    const size_t q1 = content.find('"', cPos + 1);
    if (q1 == std::string::npos) return {};
    const size_t q2 = content.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    return content.substr(q1 + 1, q2 - q1 - 1);
}

std::string resolveModelPath(const std::string& moduleDir) {
    std::error_code ec;
    const std::string declared = readModuleJsonModelFile(moduleDir);
    if (!declared.empty() && declared.find("..") == std::string::npos) {
        const std::string dp = moduleDir + "/" + declared;
        if (fs::is_regular_file(dp, ec)) return dp;
        const std::string dp2 = moduleDir + "/models/" + declared;
        if (fs::is_regular_file(dp2, ec)) return dp2;
    }

    const std::array<const char*, 5> candidates = {
        "/models/htdemucs.onnx",
        "/models/htdemucs_ft.onnx",
        "/models/htdemucs_6s.onnx",
        "/models/model.onnx",
        "/htdemucs.onnx"
    };
    for (const char* rel : candidates) {
        const std::string p = moduleDir + rel;
        if (fs::is_regular_file(p, ec)) return p;
    }

    // Fallback: pick first *.onnx file in models/ or moduleDir/
    for (const std::string& dir : {moduleDir + "/models", moduleDir}) {
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (ec) break;
            if (entry.is_regular_file(ec) && entry.path().extension() == ".onnx") {
                return entry.path().string();
            }
        }
    }
    return {};
}

// Compute stereo complex STFT matching PyTorch torch.stft(center=True, normalized=True, Hann periodic).
// Output layout: [1, 4, freqBins, timeFrames] -> channel order (L_re, L_im, R_re, R_im).
void computeStereoStft(const float* inPlanar2xSeg,
                       size_t segLen,
                       size_t nFft,
                       size_t hop,
                       size_t outFreqBins,
                       size_t outTimeFrames,
                       std::vector<float>& outStft) {
    const size_t nFreqFull = nFft / 2 + 1;
    const size_t pad = nFft / 2;
    const size_t freqCopy = std::min(outFreqBins, nFreqFull);
    const double normScale = 1.0 / std::sqrt(static_cast<double>(nFft));

    outStft.assign(4 * outFreqBins * outTimeFrames, 0.0f);

    std::vector<double> win(nFft);
    for (size_t i = 0; i < nFft; ++i) {
        win[i] = 0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(nFft)));
    }

    double* inBuf = nullptr;
    fftw_complex* outBuf = nullptr;
    fftw_plan plan = nullptr;
    {
        std::lock_guard<std::mutex> lk(fftwPlanMutex());
        inBuf = fftw_alloc_real(nFft);
        outBuf = fftw_alloc_complex(nFreqFull);
        plan = fftw_plan_dft_r2c_1d(static_cast<int>(nFft), inBuf, outBuf, FFTW_ESTIMATE);
    }
    if (!inBuf || !outBuf || !plan) {
        std::lock_guard<std::mutex> lk(fftwPlanMutex());
        if (plan) fftw_destroy_plan(plan);
        if (inBuf) fftw_free(inBuf);
        if (outBuf) fftw_free(outBuf);
        return;
    }

    for (size_t ch = 0; ch < 2; ++ch) {
        const float* src = inPlanar2xSeg + ch * segLen;
        for (size_t t = 0; t < outTimeFrames; ++t) {
            const int64_t base = static_cast<int64_t>(t * hop) - static_cast<int64_t>(pad);
            for (size_t i = 0; i < nFft; ++i) {
                const size_t idx = reflectIndex(base + static_cast<int64_t>(i), segLen);
                inBuf[i] = static_cast<double>(src[idx]) * win[i];
            }
            fftw_execute(plan);
            const size_t rePlane = (ch * 2 + 0) * outFreqBins * outTimeFrames;
            const size_t imPlane = (ch * 2 + 1) * outFreqBins * outTimeFrames;
            for (size_t f = 0; f < freqCopy; ++f) {
                outStft[rePlane + f * outTimeFrames + t] = static_cast<float>(outBuf[f][0] * normScale);
                outStft[imPlane + f * outTimeFrames + t] = static_cast<float>(outBuf[f][1] * normScale);
            }
        }
    }

    {
        std::lock_guard<std::mutex> lk(fftwPlanMutex());
        fftw_destroy_plan(plan);
        fftw_free(inBuf);
        fftw_free(outBuf);
    }
}

struct CachedOrtRuntime {
    void* dlHandle = nullptr;
    const OrtApi* ort = nullptr;
    OrtEnv* env = nullptr;
    OrtSessionOptions* opts = nullptr;
    OrtSession* session = nullptr;
    OrtMemoryInfo* memInfo = nullptr;
    OrtAllocator* alloc = nullptr;

    std::string moduleDir;
    std::string modelPath;
    bool useDiscreteGpu = false;
    std::string providerName = "CPU";

    std::string waveInputName;
    std::string stftInputName;
    bool hasStftInput = false;
    size_t stftFreqBins = 2048;
    size_t stftTimeFrames = 0;
    size_t nFft = 4096;
    size_t stftHop = 1024;
    std::string outputName;
    size_t segLen = kDefaultSegment;
    size_t numStems = 4;

    bool matches(const std::string& mod, const std::string& model, bool gpu) const {
        return session && moduleDir == mod && modelPath == model && useDiscreteGpu == gpu;
    }

    void release() {
        if (ort) {
            if (memInfo) ort->ReleaseMemoryInfo(memInfo);
            if (session) ort->ReleaseSession(session);
            if (opts) ort->ReleaseSessionOptions(opts);
            if (env) ort->ReleaseEnv(env);
        }
        memInfo = nullptr;
        session = nullptr;
        opts = nullptr;
        env = nullptr;
        ort = nullptr;
        if (dlHandle) {
            dlclose(dlHandle);
            dlHandle = nullptr;
        }
        moduleDir.clear();
        modelPath.clear();
        waveInputName.clear();
        stftInputName.clear();
        outputName.clear();
        hasStftInput = false;
    }
};

CachedOrtRuntime g_cachedOrt;
std::string g_activeProvider = "CPU";
std::string g_lastGpuFallback;

void preloadCudaRuntimeLibs(const std::string& moduleDir) {
    // Keep handles open intentionally for process lifetime (or until dlopen refcount drops).
    static std::vector<void*> s_handles;
    static std::mutex s_lk;
    std::lock_guard<std::mutex> lk(s_lk);

    const std::vector<std::string> dirs = {
        moduleDir + "/lib",
        moduleDir,
        "/opt/cuda/lib64",
        "/usr/local/cuda/lib64",
        "/usr/lib/x86_64-linux-gnu",
        "/usr/lib64",
        "/usr/lib"
    };
    std::error_code ec;
    // Load providers_shared and cudart first, then any libnvrtc-builtins.so.12.* minor version
    auto tryLoadFromDirs = [&](const char* libName) {
        for (const auto& dir : dirs) {
            const fs::path p = fs::path(dir) / libName;
            if (!fs::exists(p, ec)) { ec.clear(); continue; }
            if (void* h = dlopen(p.c_str(), RTLD_NOW | RTLD_GLOBAL)) {
                s_handles.push_back(h);
                break;
            }
        }
    };
    tryLoadFromDirs("libcudart.so.13");
    tryLoadFromDirs("libcudart.so.12");
    for (const std::string& scanDir : {moduleDir + "/lib", moduleDir}) {
        if (!fs::is_directory(scanDir, ec)) { ec.clear(); continue; }
        for (const auto& entry : fs::directory_iterator(scanDir, ec)) {
            if (ec) { ec.clear(); break; }
            const std::string fn = entry.path().filename().string();
            if ((fn.rfind("libnvrtc-builtins.so.13", 0) == 0 || fn.rfind("libnvrtc-builtins.so.12", 0) == 0)
                && entry.is_regular_file(ec)) {
                if (void* h = dlopen(entry.path().c_str(), RTLD_NOW | RTLD_GLOBAL)) {
                    s_handles.push_back(h);
                }
            }
        }
    }
    const char* libs[] = {
        "libnvrtc.so.13",
        "libnvrtc.so.12",
        "libcublasLt.so.13",
        "libcublas.so.13",
        "libcublasLt.so.12",
        "libcublas.so.12",
        "libcufft.so.12",
        "libcufft.so.11",
        "libcurand.so.10",
        "libcusparse.so.12",
        "libcudnn.so.9",
        "libcudnn_graph.so.9",
        "libcudnn_ops.so.9",
        "libcudnn_cnn.so.9",
        "libcudnn_adv.so.9",
        "libcudnn_engines_precompiled.so.9",
        "libcudnn_engines_runtime_compiled.so.9",
        "libcudnn_heuristic.so.9"
    };
    for (const char* libName : libs) {
        tryLoadFromDirs(libName);
    }
}

bool hasProvider(const char* target, char** list, int count) {
    if (!target || !list) return false;
    for (int i = 0; i < count; ++i) {
        if (list[i] && std::strcmp(list[i], target) == 0) return true;
    }
    return false;
}

// Assumes g_ortMutex is held by caller.
bool ensureWarmOrtSession(const std::string& moduleDir,
                          const std::string& ortPath,
                          const std::string& modelPath,
                          bool useDiscreteGpu,
                          std::string* error) {
    if (g_cachedOrt.matches(moduleDir, modelPath, useDiscreteGpu)) {
        return true;
    }

    g_cachedOrt.release();

    void* handle = dlopen(ortPath.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (!handle) {
        if (error) *error = std::string("dlopen libonnxruntime.so failed: ") + (dlerror() ? dlerror() : "unknown");
        return false;
    }

    using OrtGetApiBaseFn = const OrtApiBase* (*)(void);
    auto getApiBase = reinterpret_cast<OrtGetApiBaseFn>(dlsym(handle, "OrtGetApiBase"));
    if (!getApiBase) {
        dlclose(handle);
        if (error) *error = "OrtGetApiBase symbol missing in libonnxruntime.so.";
        return false;
    }

    const OrtApi* ort = getApiBase()->GetApi(17);
    if (!ort) ort = getApiBase()->GetApi(ORT_API_VERSION);
    if (!ort) {
        dlclose(handle);
        if (error) *error = "Unsupported ONNX Runtime C API version.";
        return false;
    }

    g_cachedOrt.dlHandle = handle;
    g_cachedOrt.ort = ort;

    auto checkStatus = [&](OrtStatus* st) -> bool {
        if (!st) return true;
        if (error) *error = ort->GetErrorMessage(st);
        ort->ReleaseStatus(st);
        return false;
    };
    auto freeOrtStr = [&](char*& ptr) {
        if (!ptr || !g_cachedOrt.alloc) return;
        if (OrtStatus* st = ort->AllocatorFree(g_cachedOrt.alloc, ptr)) ort->ReleaseStatus(st);
        ptr = nullptr;
    };

    if (!checkStatus(ort->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "harmonious-remix", &g_cachedOrt.env))
        || !checkStatus(ort->CreateSessionOptions(&g_cachedOrt.opts))
        || !checkStatus(ort->SetIntraOpNumThreads(g_cachedOrt.opts, 0))
        || !checkStatus(ort->SetSessionGraphOptimizationLevel(g_cachedOrt.opts, ORT_ENABLE_EXTENDED))) {
        g_cachedOrt.release();
        return false;
    }

    // Attempt discrete GPU Execution Provider attachment (CUDA -> ROCm -> CPU fallback)
    std::string chosenProvider = "CPU";
    g_lastGpuFallback.clear();
    if (useDiscreteGpu) {
        const bool hasCudaFile = StemSeparator::moduleHasCudaEp(moduleDir);
        if (hasCudaFile) {
            preloadCudaRuntimeLibs(moduleDir);
        }

        char** provList = nullptr;
        int provCount = 0;
        if (OrtStatus* st = ort->GetAvailableProviders(&provList, &provCount)) {
            ort->ReleaseStatus(st);
            provList = nullptr;
            provCount = 0;
        }
        const GpuInfo gpu = StemSeparator::detectDiscreteGpu();
        bool gpuAttached = false;
        std::string lastErr;

        if (!hasCudaFile) {
            g_lastGpuFallback = "Installed Remix module is CPU-only. Build a CUDA module with: ./packaging/build-module-remix.sh --fetch --cuda --bundle-cuda-runtime";
        } else if (ort->SessionOptionsAppendExecutionProvider_CUDA
                   && (hasProvider("CUDAExecutionProvider", provList, provCount) || gpu.hasCudaDevice || hasCudaFile)) {
            OrtCUDAProviderOptions cudaOpts{};
            cudaOpts.device_id = 0;
            cudaOpts.cudnn_conv_algo_search = OrtCudnnConvAlgoSearchHeuristic;
            if (OrtStatus* st = ort->SessionOptionsAppendExecutionProvider_CUDA(g_cachedOrt.opts, &cudaOpts)) {
                lastErr = ort->GetErrorMessage(st) ? ort->GetErrorMessage(st) : "unknown CUDA EP error";
                ort->ReleaseStatus(st);
                g_lastGpuFallback = "CUDA EP failed to initialize (" + lastErr + "). Install CUDA 12 / cuDNN 9 or rebuild with --bundle-cuda-runtime.";
            } else {
                chosenProvider = "CUDA";
                gpuAttached = true;
            }
        }
        if (!gpuAttached && ort->SessionOptionsAppendExecutionProvider_ROCM
            && (hasProvider("ROCMExecutionProvider", provList, provCount) || gpu.hasRocmDevice)) {
            OrtROCMProviderOptions rocmOpts{};
            rocmOpts.device_id = 0;
            if (OrtStatus* st = ort->SessionOptionsAppendExecutionProvider_ROCM(g_cachedOrt.opts, &rocmOpts)) {
                ort->ReleaseStatus(st);
            } else {
                chosenProvider = "ROCm";
                gpuAttached = true;
                g_lastGpuFallback.clear();
            }
        }
        if (provList) {
            if (OrtStatus* st = ort->ReleaseAvailableProviders(provList, provCount)) ort->ReleaseStatus(st);
        }
        if (!gpuAttached) {
            chosenProvider = hasCudaFile ? "CPU (CUDA runtime missing)" : "CPU (CPU-only module)";
        }
    }

    if (!checkStatus(ort->CreateSession(g_cachedOrt.env, modelPath.c_str(), g_cachedOrt.opts, &g_cachedOrt.session))
        || !checkStatus(ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &g_cachedOrt.memInfo))
        || !checkStatus(ort->GetAllocatorWithDefaultOptions(&g_cachedOrt.alloc))) {
        g_cachedOrt.release();
        return false;
    }

    // Inspect inputs (1 = waveform only, 2 = waveform + STFT)
    size_t inCount = 0;
    if (!checkStatus(ort->SessionGetInputCount(g_cachedOrt.session, &inCount)) || inCount == 0) {
        g_cachedOrt.release();
        if (error && error->empty()) *error = "ONNX model has no inputs.";
        return false;
    }

    for (size_t i = 0; i < inCount; ++i) {
        char* name = nullptr;
        if (!checkStatus(ort->SessionGetInputName(g_cachedOrt.session, i, g_cachedOrt.alloc, &name))) {
            g_cachedOrt.release();
            return false;
        }
        std::string nameStr = name ? name : "";
        freeOrtStr(name);

        OrtTypeInfo* ti = nullptr;
        size_t rank = 0;
        std::vector<int64_t> dims;
        if (OrtStatus* st = ort->SessionGetInputTypeInfo(g_cachedOrt.session, i, &ti)) {
            ort->ReleaseStatus(st);
        } else if (ti) {
            const OrtTensorTypeAndShapeInfo* si = nullptr;
            if (OrtStatus* st2 = ort->CastTypeInfoToTensorInfo(ti, &si)) {
                ort->ReleaseStatus(st2);
            } else if (si) {
                if (OrtStatus* st3 = ort->GetDimensionsCount(si, &rank)) {
                    ort->ReleaseStatus(st3);
                    rank = 0;
                } else {
                    dims.resize(rank, 0);
                    if (OrtStatus* st4 = ort->GetDimensions(si, dims.data(), rank)) {
                        ort->ReleaseStatus(st4);
                    }
                }
            }
            ort->ReleaseTypeInfo(ti);
        }

        if (rank == 4) {
            g_cachedOrt.hasStftInput = true;
            g_cachedOrt.stftInputName = nameStr;
            if (dims.size() >= 4) {
                if (dims[2] > 0) g_cachedOrt.stftFreqBins = static_cast<size_t>(dims[2]);
                if (dims[3] > 0) g_cachedOrt.stftTimeFrames = static_cast<size_t>(dims[3]);
            }
        } else if (g_cachedOrt.waveInputName.empty()) {
            g_cachedOrt.waveInputName = nameStr;
            if (dims.size() == 3 && dims[2] > 0) {
                g_cachedOrt.segLen = static_cast<size_t>(dims[2]);
            }
        }
    }

    if (g_cachedOrt.waveInputName.empty()) {
        g_cachedOrt.release();
        if (error) *error = "Could not locate waveform input tensor in ONNX model.";
        return false;
    }

    // Inspect primary output tensor shape: [1, numStems(4|6), 2, segLen]
    char* outName = nullptr;
    if (!checkStatus(ort->SessionGetOutputName(g_cachedOrt.session, 0, g_cachedOrt.alloc, &outName))) {
        g_cachedOrt.release();
        return false;
    }
    g_cachedOrt.outputName = outName ? outName : "";
    freeOrtStr(outName);

    g_cachedOrt.numStems = 4;
    OrtTypeInfo* outTi = nullptr;
    if (OrtStatus* st = ort->SessionGetOutputTypeInfo(g_cachedOrt.session, 0, &outTi)) {
        ort->ReleaseStatus(st);
    } else if (outTi) {
        const OrtTensorTypeAndShapeInfo* si = nullptr;
        if (OrtStatus* st2 = ort->CastTypeInfoToTensorInfo(outTi, &si)) {
            ort->ReleaseStatus(st2);
        } else if (si) {
            size_t rank = 0;
            if (OrtStatus* st3 = ort->GetDimensionsCount(si, &rank)) {
                ort->ReleaseStatus(st3);
            } else if (rank == 4) {
                int64_t dims[4] = {};
                if (OrtStatus* st4 = ort->GetDimensions(si, dims, 4)) {
                    ort->ReleaseStatus(st4);
                } else {
                    if (dims[1] == 6 || dims[1] == 4) g_cachedOrt.numStems = static_cast<size_t>(dims[1]);
                    if (dims[3] > 0) g_cachedOrt.segLen = static_cast<size_t>(dims[3]);
                }
            }
        }
        ort->ReleaseTypeInfo(outTi);
    }

    if (g_cachedOrt.hasStftInput && g_cachedOrt.stftTimeFrames == 0) {
        g_cachedOrt.stftTimeFrames = g_cachedOrt.segLen / g_cachedOrt.stftHop + 1;
    }

    g_cachedOrt.moduleDir = moduleDir;
    g_cachedOrt.modelPath = modelPath;
    g_cachedOrt.useDiscreteGpu = useDiscreteGpu;
    g_cachedOrt.providerName = chosenProvider;
    g_activeProvider = chosenProvider;
    return true;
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
        const std::string name = entry.path().filename().string();
        if (!name.empty() && name[0] == '.') continue; // Skip active temp write directories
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

GpuInfo StemSeparator::detectDiscreteGpu() {
    GpuInfo info;
    std::error_code ec;
    bool foundNvidia = false;
    bool foundAmd = false;

    const fs::path drmDir("/sys/class/drm");
    if (fs::is_directory(drmDir, ec)) {
        for (const auto& entry : fs::directory_iterator(drmDir, ec)) {
            if (ec) { ec.clear(); continue; }
            const std::string nm = entry.path().filename().string();
            if (nm.rfind("card", 0) != 0 || nm.find('-') != std::string::npos) continue;
            const fs::path vendorPath = entry.path() / "device" / "vendor";
            std::ifstream vf(vendorPath);
            if (!vf) continue;
            std::string vendor;
            vf >> vendor;
            std::transform(vendor.begin(), vendor.end(), vendor.begin(), ::tolower);
            if (vendor == "0x10de") foundNvidia = true;
            else if (vendor == "0x1002") foundAmd = true;
        }
    }

    const bool hasNvidiaDev = fs::exists("/dev/nvidia0", ec);
    const bool hasKfdDev = fs::exists("/dev/kfd", ec);

    if (foundNvidia) {
        info.available = true;
        info.vendor = "NVIDIA";
        info.hasCudaDevice = hasNvidiaDev || true; // sysfs confirmed NVIDIA GPU
        info.name = hasNvidiaDev ? "NVIDIA Discrete GPU (CUDA)" : "NVIDIA Discrete GPU (CUDA driver check)";
    } else if (foundAmd) {
        info.available = true;
        info.vendor = "AMD";
        info.hasRocmDevice = hasKfdDev;
        info.name = hasKfdDev ? "AMD Discrete GPU (ROCm)" : "AMD GPU (ROCm /dev/kfd unavailable)";
    } else if (hasNvidiaDev) {
        info.available = true;
        info.vendor = "NVIDIA";
        info.hasCudaDevice = true;
        info.name = "NVIDIA Discrete GPU (CUDA)";
    } else if (hasKfdDev) {
        info.available = true;
        info.vendor = "AMD";
        info.hasRocmDevice = true;
        info.name = "AMD Discrete GPU (ROCm)";
    }
    return info;
}

std::string StemSeparator::activeExecutionProvider() {
    std::lock_guard<std::mutex> lk(g_ortMutex);
    return g_activeProvider;
}

std::string StemSeparator::lastGpuFallbackReason() {
    std::lock_guard<std::mutex> lk(g_ortMutex);
    return g_lastGpuFallback;
}

bool StemSeparator::moduleHasCudaEp(const std::string& moduleDir) {
    if (moduleDir.empty()) return false;
    std::error_code ec;
    return fs::exists(fs::path(moduleDir) / "lib" / "libonnxruntime_providers_cuda.so", ec)
        || fs::exists(fs::path(moduleDir) / "libonnxruntime_providers_cuda.so", ec);
}

void StemSeparator::releaseSessionCache() {
    std::lock_guard<std::mutex> lk(g_ortMutex);
    g_cachedOrt.release();
    g_activeProvider = "CPU";
    g_lastGpuFallback.clear();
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

bool StemSeparator::runNormalizedOverlapAdd(
    const std::vector<double>& stereoInterleaved,
    size_t segLen,
    size_t numStems,
    const SeparationOptions& opts,
    const std::function<bool(const float*, size_t, float*, size_t, size_t, size_t)>& chunkFn,
    std::array<std::vector<double>, 4>& outFourStems,
    std::atomic<bool>& cancel,
    std::string* error) {
    const size_t totalFrames = stereoInterleaved.size() / 2;
    if (totalFrames == 0 || segLen == 0 || (numStems != 4 && numStems != 6) || !chunkFn) {
        if (error) *error = "Invalid parameters for overlap-add separation.";
        return false;
    }

    // 1. Demucs zero-mean, unit-std normalization computed on mono reference (float32 low-RAM path)
    double mean = 0.0;
    for (size_t i = 0; i < totalFrames; ++i) {
        mean += 0.5 * (stereoInterleaved[i * 2 + 0] + stereoInterleaved[i * 2 + 1]);
    }
    mean /= static_cast<double>(totalFrames);

    double var = 0.0;
    for (size_t i = 0; i < totalFrames; ++i) {
        const double d = 0.5 * (stereoInterleaved[i * 2 + 0] + stereoInterleaved[i * 2 + 1]) - mean;
        var += d * d;
    }
    const double stdVal = std::sqrt(var / static_cast<double>(totalFrames));
    const double stdSafe = std::max(stdVal, 1e-5);
    const float meanF = static_cast<float>(mean);
    const float invStdF = static_cast<float>(1.0 / stdSafe);

    std::vector<float> normStereo(totalFrames * 2);
    for (size_t k = 0; k < totalFrames * 2; ++k) {
        normStereo[k] = (static_cast<float>(stereoInterleaved[k]) - meanF) * invStdF;
    }

    // 2. Strictly positive Demucs power-triangular window (never zero at chunk edges!)
    const double tPower = std::clamp(opts.transitionPower, 0.5, 4.0);
    std::vector<float> win(segLen);
    float maxW = 0.0f;
    for (size_t i = 0; i < segLen; ++i) {
        const double d = static_cast<double>(std::min(i + 1, segLen - i));
        const float w = static_cast<float>(std::pow(d, tPower));
        win[i] = w;
        if (w > maxW) maxW = w;
    }
    if (maxW > 0.0f) {
        const float invMaxW = 1.0f / maxW;
        for (float& w : win) w *= invMaxW;
    }

    const double overlap = std::clamp(opts.overlap, 0.10, 0.50);
    const size_t hop = std::max<size_t>(1, static_cast<size_t>(std::llround(static_cast<double>(segLen) * (1.0 - overlap))));
    const size_t basePad = std::min(segLen / 4, totalFrames > 1 ? totalFrames - 1 : 0);

    // 3. Deterministic shift offsets for optional multi-shift averaging
    const int shifts = std::clamp(opts.shifts, 0, 2);
    std::vector<size_t> shiftOffsets;
    if (shifts == 0) shiftOffsets = {0};
    else if (shifts == 1) shiftOffsets = {0, std::max<size_t>(1, segLen / 11)};
    else shiftOffsets = {0, std::max<size_t>(1, segLen / 13), std::max<size_t>(1, segLen / 7)};

    // Count total chunks across all shift passes for smooth progress reporting
    size_t totalChunksAll = 0;
    for (size_t sh : shiftOffsets) {
        const size_t pLen = totalFrames + 2 * (basePad + sh);
        if (pLen <= segLen) {
            totalChunksAll += 1;
        } else {
            size_t c = 0;
            for (size_t pos = 0; pos + segLen < pLen; pos += hop) ++c;
            totalChunksAll += (c + 1); // Include final tail-aligned chunk
        }
    }

    // Float32 streaming overlap-add accumulators (halves memory footprint vs double)
    std::vector<std::vector<float>> finalRaw(numStems);
    for (auto& s : finalRaw) s.assign(totalFrames * 2, 0.0f);

    std::vector<float> inPlanar(2 * segLen, 0.0f);
    std::vector<float> outPlanar(numStems * 2 * segLen, 0.0f);
    size_t globalChunkIdx = 0;

    for (size_t sh : shiftOffsets) {
        const size_t pad = basePad + sh;
        const size_t pLen = totalFrames + 2 * pad;

        std::vector<std::vector<float>> shiftAcc(numStems);
        for (auto& s : shiftAcc) s.assign(pLen * 2, 0.0f);
        std::vector<float> weightAcc(pLen, 0.0f);

        std::vector<size_t> starts;
        if (pLen <= segLen) {
            starts.push_back(0);
        } else {
            for (size_t pos = 0; pos + segLen < pLen; pos += hop) {
                starts.push_back(pos);
            }
            starts.push_back(pLen - segLen);
        }

        for (size_t start : starts) {
            if (cancel.load(std::memory_order_relaxed)) {
                if (error) *error = "Cancelled.";
                return false;
            }
            std::fill(inPlanar.begin(), inPlanar.end(), 0.0f);
            const size_t validN = std::min(segLen, pLen - start);
            // Generate reflected input directly on the fly (eliminates full-track padded copy!)
            for (size_t i = 0; i < validN; ++i) {
                const size_t srcIdx = reflectIndex(static_cast<int64_t>(start + i) - static_cast<int64_t>(pad), totalFrames);
                inPlanar[i] = normStereo[srcIdx * 2 + 0];
                inPlanar[segLen + i] = normStereo[srcIdx * 2 + 1];
            }

            if (!chunkFn(inPlanar.data(), segLen, outPlanar.data(), numStems, globalChunkIdx, totalChunksAll)) {
                return false;
            }
            ++globalChunkIdx;

            for (size_t i = 0; i < validN; ++i) {
                const float w = win[i];
                weightAcc[start + i] += w;
                for (size_t s = 0; s < numStems; ++s) {
                    const float* lPtr = outPlanar.data() + (s * 2 + 0) * segLen;
                    const float* rPtr = outPlanar.data() + (s * 2 + 1) * segLen;
                    shiftAcc[s][(start + i) * 2 + 0] += lPtr[i] * w;
                    shiftAcc[s][(start + i) * 2 + 1] += rPtr[i] * w;
                }
            }
        }

        // Crop [pad, pad + totalFrames), normalize by overlap weight, accumulate shift average
        for (size_t i = 0; i < totalFrames; ++i) {
            const size_t pi = pad + i;
            const float invW = (weightAcc[pi] > 1e-6f) ? (1.0f / weightAcc[pi]) : 1.0f;
            for (size_t s = 0; s < numStems; ++s) {
                finalRaw[s][i * 2 + 0] += shiftAcc[s][pi * 2 + 0] * invW;
                finalRaw[s][i * 2 + 1] += shiftAcc[s][pi * 2 + 1] * invW;
            }
        }
    }

    // 4. Average shifts, rescale by stdSafe + mean/numStems, fold 6-stem -> 4-stem
    const float invShifts = 1.0f / static_cast<float>(shiftOffsets.size());
    const float meanShare = static_cast<float>(mean / static_cast<double>(numStems));
    const float stdSafeF = static_cast<float>(stdSafe);
    for (auto& s : outFourStems) s.assign(totalFrames * 2, 0.0);

    for (size_t s = 0; s < numStems; ++s) {
        const size_t dstLane = (s < 4) ? s : 2; // Fold guitar(4) & piano(5) into other(2)
        for (size_t k = 0; k < totalFrames * 2; ++k) {
            outFourStems[dstLane][k] += static_cast<double>((finalRaw[s][k] * invShifts) * stdSafeF + meanShare);
        }
    }
    return true;
}

namespace {
bool runSeparateWindow(const std::string& trackPath,
                       double startSec,
                       double endSec,
                       const std::string& moduleDir,
                       const std::string& outDir,
                       const SeparationOptions& opts,
                       StemSet& outStems,
                       const std::function<void(double, const std::string&)>& progress,
                       std::atomic<bool>& cancel,
                       std::string* error) {
    const std::string ortPath = resolveOrtLibPath(moduleDir);
    const std::string modelPath = resolveModelPath(moduleDir);
    if (ortPath.empty() || modelPath.empty()) {
        if (error) *error = "Remix Studio ONNX module is not installed.";
        return false;
    }

    // 1. Decode source track (or window) read-only & resample to 44.1 kHz stereo
    if (progress) progress(0.04, "Decoding source audio...");
    AudioDecoder dec;
    if (!dec.open(trackPath, error, startSec, endSec)) return false;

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
        // Immediately release source-rate buffer to cut peak RAM during separation.
        stereoSrc.clear();
        stereoSrc.shrink_to_fit();
    }
    const size_t totalFrames = stereo44.size() / 2;

    // 2. Acquire warm ORT session (reused across tracks unless module/model/GPU setting changes)
    if (progress) progress(0.10, opts.useDiscreteGpu ? "Initializing ONNX Runtime (GPU)..." : "Initializing ONNX Runtime (CPU)...");
    std::array<std::vector<double>, 4> stemsAcc;
    std::string providerLabel;
    {
        std::lock_guard<std::mutex> ortLk(g_ortMutex);
        if (!ensureWarmOrtSession(moduleDir, ortPath, modelPath, opts.useDiscreteGpu, error)) {
            return false;
        }
        providerLabel = g_cachedOrt.providerName;
        const OrtApi* ort = g_cachedOrt.ort;
        const size_t segLen = g_cachedOrt.segLen;
        const size_t numStems = g_cachedOrt.numStems;

        auto checkStatus = [&](OrtStatus* st) -> bool {
            if (!st) return true;
            if (error) *error = ort->GetErrorMessage(st);
            ort->ReleaseStatus(st);
            return false;
        };

        std::vector<float> stftData;
        const int64_t waveShape[3] = {1, 2, static_cast<int64_t>(segLen)};
        const int64_t stftShape[4] = {
            1, 4,
            static_cast<int64_t>(g_cachedOrt.stftFreqBins),
            static_cast<int64_t>(g_cachedOrt.stftTimeFrames)
        };
        const char* outNames[1] = {g_cachedOrt.outputName.c_str()};

        const bool ok = StemSeparator::runNormalizedOverlapAdd(
            stereo44, segLen, numStems, opts,
            [&](const float* inPlanar, size_t curSegLen, float* outPlanar, size_t curStems, size_t cIdx, size_t cTotal) -> bool {
                if (progress) {
                    const double frac = cTotal > 0 ? (static_cast<double>(cIdx) / static_cast<double>(cTotal)) : 0.0;
                    progress(0.12 + 0.78 * frac,
                             "[" + providerLabel + "] Separating (" + std::to_string(cIdx + 1) + "/" + std::to_string(cTotal) + ")...");
                }

                OrtValue* waveTensor = nullptr;
                OrtValue* stftTensor = nullptr;
                OrtValue* outTensor = nullptr;

                if (!checkStatus(ort->CreateTensorWithDataAsOrtValue(
                        g_cachedOrt.memInfo, const_cast<float*>(inPlanar), 2 * curSegLen * sizeof(float),
                        waveShape, 3, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &waveTensor))) {
                    return false;
                }

                const char* inNames[2] = {g_cachedOrt.waveInputName.c_str(), g_cachedOrt.stftInputName.c_str()};
                const OrtValue* inValues[2] = {waveTensor, nullptr};
                size_t inCount = 1;

                if (g_cachedOrt.hasStftInput) {
                    computeStereoStft(inPlanar, curSegLen, g_cachedOrt.nFft, g_cachedOrt.stftHop,
                                      g_cachedOrt.stftFreqBins, g_cachedOrt.stftTimeFrames, stftData);
                    if (!checkStatus(ort->CreateTensorWithDataAsOrtValue(
                            g_cachedOrt.memInfo, stftData.data(), stftData.size() * sizeof(float),
                            stftShape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &stftTensor))) {
                        ort->ReleaseValue(waveTensor);
                        return false;
                    }
                    inValues[1] = stftTensor;
                    inCount = 2;
                }

                const bool runOk = checkStatus(ort->Run(
                    g_cachedOrt.session, nullptr, inNames, inValues, inCount, outNames, 1, &outTensor));
                if (!runOk) {
                    ort->ReleaseValue(waveTensor);
                    if (stftTensor) ort->ReleaseValue(stftTensor);
                    if (outTensor) ort->ReleaseValue(outTensor);
                    return false;
                }

                float* rawOut = nullptr;
                const bool dataOk = checkStatus(ort->GetTensorMutableData(outTensor, reinterpret_cast<void**>(&rawOut)));
                if (dataOk && rawOut) {
                    std::memcpy(outPlanar, rawOut, curStems * 2 * curSegLen * sizeof(float));
                }

                ort->ReleaseValue(waveTensor);
                if (stftTensor) ort->ReleaseValue(stftTensor);
                ort->ReleaseValue(outTensor);
                return dataOk;
            },
            stemsAcc, cancel, error);

        if (!ok) return false;
    }

    // 3. Atomic lossless 24-bit FLAC write into temp dir -> rename to outDir
    if (progress) progress(0.92, "[" + providerLabel + "] Encoding lossless FLAC stems...");
    const fs::path outP(outDir);
    std::error_code ec;
    fs::create_directories(outP.parent_path(), ec);
    const std::string tmpDir = (outP.parent_path() / (".tmp_" + outP.filename().string() + "_" + std::to_string(g_tmpCounter.fetch_add(1)))).string();
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    // Map htdemucs output order [drums=0, bass=1, other=2, vocals=3]
    const std::array<std::pair<size_t, std::string>, 4> mapping = {{
        {3, tmpDir + "/vocals.flac"},
        {0, tmpDir + "/drums.flac"},
        {1, tmpDir + "/bass.flac"},
        {2, tmpDir + "/other.flac"}
    }};
    for (const auto& [idx, path] : mapping) {
        if (!StemSeparator::writeFlacStereo24(path, stemsAcc[idx].data(), totalFrames, kModelRate, error)) {
            fs::remove_all(tmpDir, ec);
            return false;
        }
    }

    fs::remove_all(outDir, ec);
    ec.clear();
    fs::rename(tmpDir, outDir, ec);
    if (ec) {
        fs::remove_all(tmpDir, ec);
        if (error) *error = "Failed to finalize stem cache directory: " + ec.message();
        return false;
    }

    outStems = {outDir + "/vocals.flac", outDir + "/drums.flac", outDir + "/bass.flac", outDir + "/other.flac"};
    if (progress) progress(1.0, "[" + providerLabel + "] Complete");
    return true;
}
} // namespace

bool StemSeparator::separateSegment(const std::string& trackPath,
                                    double startSec,
                                    double durationSec,
                                    const std::string& moduleDir,
                                    const std::string& outDir,
                                    const SeparationOptions& opts,
                                    StemSet& outStems,
                                    std::atomic<bool>& cancel,
                                    std::string* error) {
    if (trackPath.empty() || outDir.empty() || durationSec <= 0.5 || startSec < 0.0) {
        if (error) *error = "Invalid segment separation parameters.";
        return false;
    }
    StemSet existing{outDir + "/vocals.flac", outDir + "/drums.flac", outDir + "/bass.flac", outDir + "/other.flac"};
    if (existing.complete()) {
        outStems = std::move(existing);
        return true;
    }
    return runSeparateWindow(trackPath, startSec, startSec + durationSec, moduleDir, outDir, opts, outStems, nullptr, cancel, error);
}

bool StemSeparator::separateTrack(const std::string& trackPath,
                                  const std::string& moduleDir,
                                  const std::string& cacheRoot,
                                  int64_t maxCacheBytes,
                                  const SeparationOptions& opts,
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

    const std::string outDir = cacheRoot + "/" + trackCacheHash(trackPath);
    if (!runSeparateWindow(trackPath, 0.0, 0.0, moduleDir, outDir, opts, outStems, progress, cancel, error)) {
        return false;
    }
    enforceCacheLimit(cacheRoot, maxCacheBytes);
    return true;
}

bool StemSeparator::separateTrack(const std::string& trackPath,
                                  const std::string& moduleDir,
                                  const std::string& cacheRoot,
                                  int64_t maxCacheBytes,
                                  StemSet& outStems,
                                  const std::function<void(double, const std::string&)>& progress,
                                  std::atomic<bool>& cancel,
                                  std::string* error) {
    return separateTrack(trackPath, moduleDir, cacheRoot, maxCacheBytes, SeparationOptions{},
                         outStems, progress, cancel, error);
}

} // namespace harmonious
