#include "harmonious/core/AudioFormat.h"
#include "harmonious/core/RingBuffer.h"
#include "harmonious/core/SamplePacking.h"
#include "harmonious/decode/AudioDecoder.h"
#include "harmonious/decode/LoudnessScanner.h"
#include "harmonious/decode/WaveformGenerator.h"
#include "harmonious/dsp/AdaptiveLoudness64.h"
#include "harmonious/dsp/Agc64.h"
#include "harmonious/dsp/Ambiophonics64.h"
#include "harmonious/dsp/AutoEqParser.h"
#include "harmonious/dsp/CalibrationMath.h"
#include "harmonious/dsp/Biquad64.h"
#include "harmonious/dsp/ChannelDelay64.h"
#include "harmonious/dsp/Convolver64.h"
#include "harmonious/dsp/Crossfeed64.h"
#include "harmonious/dsp/Dither64.h"
#include "harmonious/dsp/DsdModulator64.h"
#include "harmonious/dsp/DspPipeline.h"
#include "harmonious/dsp/Dynamics64.h"
#include "harmonious/dsp/ParametricEq.h"
#include "harmonious/dsp/SoxrResampler64.h"
#include "harmonious/dsp/TimePitch64.h"
#include "harmonious/engine/PlaybackEngine.h"
#include "harmonious/library/CueSheetParser.h"
#include "harmonious/library/LibraryDatabase.h"
#include "harmonious/library/LyricsParser.h"
#include "harmonious/library/TrackMetadata.h"
#include "harmonious/remix/AutoMixEngine.h"
#include "harmonious/remix/BpmKeyAnalyzer.h"
#include "harmonious/remix/RemixEngine.h"
#include "harmonious/remix/StemSeparator.h"
#include "harmonious/output/DacProfiles.h"
#include "harmonious/output/NullOutput.h"
#include "harmonious/output/PipeWireOutput.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace harmonious;

namespace {

constexpr double kPi = 3.14159265358979323846;

int g_failed = 0;

void check(bool cond, const char* expr, const std::string& msg = "") {
    if (!cond) {
        std::cerr << "  FAIL: " << expr;
        if (!msg.empty()) std::cerr << " (" << msg << ")";
        std::cerr << "\n";
        ++g_failed;
    }
}

#define CHECK(expr) check((expr), #expr)
#define CHECK_MSG(expr, msg) check((expr), #expr, (msg))

void testSpscRingBuffer() {
    std::cout << "[TEST] SpscRingBuffer\n";
    SpscRingBuffer<int32_t> rb(1024);
    std::vector<int32_t> in(500), out(500);
    for (int i = 0; i < 500; ++i) in[i] = i * 3 - 100;
    CHECK(rb.push(in.data(), 500) == 500);
    CHECK(rb.availableRead() == 500);
    CHECK(rb.pop(out.data(), 500) == 500);
    CHECK(in == out);

    // Multi-thread 1M-sample stress test
    SpscRingBuffer<uint32_t> mt(8192);
    constexpr uint32_t kTotal = 1000000;
    std::atomic<bool> ok{true};

    std::thread producer([&]() {
        std::vector<uint32_t> buf(256);
        uint32_t cur = 0;
        while (cur < kTotal) {
            size_t n = std::min<size_t>(buf.size(), kTotal - cur);
            for (size_t i = 0; i < n; ++i) buf[i] = cur + static_cast<uint32_t>(i);
            size_t pushed = 0;
            while (pushed < n) {
                pushed += mt.push(buf.data() + pushed, n - pushed);
            }
            cur += static_cast<uint32_t>(n);
        }
    });

    std::thread consumer([&]() {
        std::vector<uint32_t> buf(173); // odd chunk size forces wrap-around
        uint32_t expected = 0;
        while (expected < kTotal) {
            size_t got = mt.pop(buf.data(), buf.size());
            for (size_t i = 0; i < got; ++i) {
                if (buf[i] != expected++) {
                    ok.store(false);
                    return;
                }
            }
        }
    });

    producer.join();
    consumer.join();
    CHECK(ok.load());
    std::cout << "  PASS\n";
}

void testBitPerfectRoundTrip() {
    std::cout << "[TEST] BitPerfectRoundTrip\n";

    // 16-bit exact bit-for-bit identity through DspPipeline
    {
        std::vector<int16_t> orig(4096);
        std::mt19937 rng(42);
        std::uniform_int_distribution<int> dist(-32768, 32767);
        for (auto& s : orig) s = static_cast<int16_t>(dist(rng));

        std::vector<double> dbl(orig.size());
        packing::unpackBufferToDouble(orig.data(), dbl.data(), orig.size(), SampleFormat::S16LE);

        DspConfig cfg;
        cfg.bitPerfectMode = true;
        cfg.eq.enabled = true; // must be ignored in bit-perfect mode
        cfg.eq.bands.push_back({true, FilterType::Peaking, 1000.0, 9.0, 1.0});
        cfg.volumeDb = -20.0; // must be ignored in bit-perfect mode
        cfg.dither.mode = DitherMode::TPDF; // must be ignored in bit-perfect mode

        StreamFormat fmt{44100, 2, 16, SampleFormat::S16LE, "flac", 0, false};
        DspPipeline pipe;
        pipe.configure(cfg, fmt, fmt);
        CHECK(pipe.isBitPerfectActive());

        std::vector<uint8_t> outBytes;
        size_t outFrames = pipe.process(dbl.data(), orig.size() / 2, outBytes);
        CHECK(outFrames == orig.size() / 2);
        CHECK(outBytes.size() == orig.size() * 2);

        const auto* res = reinterpret_cast<const int16_t*>(outBytes.data());
        int diffs = 0;
        for (size_t i = 0; i < orig.size(); ++i) {
            if (orig[i] != res[i]) ++diffs;
        }
        CHECK_MSG(diffs == 0, "16-bit diffs=" + std::to_string(diffs));
    }

    // 24-bit packed S24_3LE exact bit-for-bit identity through DspPipeline
    {
        std::vector<uint8_t> orig(4096 * 3);
        std::mt19937 rng(123);
        std::uniform_int_distribution<int> dist(-8388608, 8388607);
        for (size_t i = 0; i < 4096; ++i) {
            packing::packS24_3LE(dist(rng), orig.data() + i * 3);
        }

        std::vector<double> dbl(4096);
        packing::unpackBufferToDouble(orig.data(), dbl.data(), 4096, SampleFormat::S24_3LE);

        DspConfig cfg;
        cfg.bitPerfectMode = true;
        StreamFormat fmt{96000, 2, 24, SampleFormat::S24_3LE, "flac", 0, false};
        DspPipeline pipe;
        pipe.configure(cfg, fmt, fmt);
        CHECK(pipe.isBitPerfectActive());

        std::vector<uint8_t> outBytes;
        pipe.process(dbl.data(), 2048, outBytes);
        CHECK(outBytes == orig);
    }
    std::cout << "  PASS\n";
}

void testParametricEq64() {
    std::cout << "[TEST] ParametricEq64\n";
    const uint32_t sr = 48000;
    ParametricEqConfig cfg;
    cfg.enabled = true;
    cfg.preampDb = 0.0;
    cfg.bands.push_back({true, FilterType::Peaking, 1000.0, 6.0, 2.0});
    cfg.bands.push_back({true, FilterType::LowShelf, 100.0, -3.5, 0.707});
    cfg.bands.push_back({true, FilterType::HighShelf, 8000.0, 4.0, 0.707});

    ParametricEq eq;
    eq.configure(cfg, sr, 2);

    // Measure actual steady-state sine response vs analytical curve
    for (double f : {100.0, 500.0, 1000.0, 2500.0, 8000.0, 12000.0}) {
        eq.reset();
        const size_t total = sr / 2; // 0.5 s
        const size_t skip = sr / 4;  // ignore transient
        std::vector<double> buf(total * 2);
        for (size_t i = 0; i < total; ++i) {
            double v = 0.1 * std::sin(2.0 * kPi * f * static_cast<double>(i) / sr);
            buf[i * 2] = v;
            buf[i * 2 + 1] = v;
        }
        eq.process(buf.data(), total);

        double sumSqIn = 0.0, sumSqOut = 0.0;
        for (size_t i = skip; i < total; ++i) {
            double sIn = 0.1 * std::sin(2.0 * kPi * f * static_cast<double>(i) / sr);
            sumSqIn += sIn * sIn;
            sumSqOut += buf[i * 2] * buf[i * 2];
        }
        const double measuredDb = 10.0 * std::log10(sumSqOut / sumSqIn);
        const double analyticDb = eq.compositeMagnitudeDb(f, sr);
        const double err = std::abs(measuredDb - analyticDb);
        CHECK_MSG(err < 0.05, "freq=" + std::to_string(f) + " err=" + std::to_string(err));
    }

    // 60-band stress test
    ParametricEqConfig cfg60;
    cfg60.enabled = true;
    for (size_t i = 0; i < kMaxEqBands; ++i) {
        double f = 25.0 * std::pow(20000.0 / 25.0, static_cast<double>(i) / (kMaxEqBands - 1));
        cfg60.bands.push_back({true, FilterType::Peaking, f, (i % 2 == 0) ? 1.0 : -1.0, 4.0});
    }
    eq.configure(cfg60, sr, 2);
    CHECK(eq.activeBandCount() == 60);
    std::vector<double> stress(4096 * 2, 0.05);
    eq.process(stress.data(), 4096);
    CHECK(std::isfinite(stress.back()));

    // AutoEQ parse & export round-trip
    const std::string sampleApo =
        "# Sample AutoEQ Profile\n"
        "Preamp: -4.2 dB\n"
        "Filter 1: ON LSC Fc 105 Hz Gain 3.8 dB Q 0.70\n"
        "Filter 2: ON PK Fc 1800 Hz Gain -2.1 dB Q 1.50\n"
        "Filter 3: OFF HSC Fc 10000 Hz Gain 1.5 dB Q 0.707\n";
    ParametricEqConfig parsed;
    CHECK(AutoEqParser::parseText(sampleApo, parsed));
    CHECK(std::abs(parsed.preampDb - (-4.2)) < 0.01);
    CHECK(parsed.bands.size() == 3);
    CHECK(parsed.bands[0].type == FilterType::LowShelf);
    CHECK(parsed.bands[2].enabled == false);

    const std::string exported = AutoEqParser::exportText(parsed, "RoundTrip");
    ParametricEqConfig reparsed;
    CHECK(AutoEqParser::parseText(exported, reparsed));
    CHECK(reparsed.bands.size() == 3);
    CHECK(std::abs(reparsed.bands[1].freqHz - 1800.0) < 0.1);
    CHECK(std::abs(reparsed.bands[1].gainDb - (-2.1)) < 0.02);

    std::cout << "  PASS\n";
}

void testSoxrResampler64() {
    std::cout << "[TEST] SoxrResampler64\n";
    for (uint32_t targetRate : {96000u, 192000u}) {
        SoxrResampler64 rs;
        ResamplerConfig cfg;
        cfg.quality = ResamplerQuality::VeryHigh;
        cfg.phase = ResamplerPhase::Linear;
        CHECK(rs.configure(44100, targetRate, 2, cfg));

        const size_t inFrames = 44100; // 1.0 sec
        std::vector<double> in(inFrames * 2);
        for (size_t i = 0; i < inFrames; ++i) {
            double v = 0.5 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 44100.0);
            in[i * 2] = v;
            in[i * 2 + 1] = -v;
        }
        std::vector<double> out;
        rs.process(in.data(), inFrames, out);
        rs.flush(out);

        const size_t outFrames = out.size() / 2;
        CHECK_MSG(std::abs(static_cast<long>(outFrames) - static_cast<long>(targetRate)) < 16,
                  "outFrames=" + std::to_string(outFrames));

        // Check mid-signal amplitude stays at ~0.5
        double peak = 0.0;
        const size_t start = outFrames / 4;
        const size_t end = outFrames * 3 / 4;
        for (size_t i = start; i < end; ++i) {
            peak = std::max(peak, std::abs(out[i * 2]));
        }
        CHECK_MSG(std::abs(peak - 0.5) < 0.01, "peak=" + std::to_string(peak));
    }
    std::cout << "  PASS\n";
}

void testCrossfeed64() {
    std::cout << "[TEST] Crossfeed64\n";
    Crossfeed64 cf;
    CrossfeedConfig cfg;
    cfg.enabled = true;
    cfg.preset = CrossfeedPreset::DefaultBauer;
    cf.configure(cfg, 48000);

    auto measureBleed = [&](double freqHz) {
        cf.reset();
        const size_t frames = 24000;
        std::vector<double> buf(frames * 2, 0.0);
        for (size_t i = 0; i < frames; ++i) {
            buf[i * 2] = 0.5 * std::sin(2.0 * kPi * freqHz * static_cast<double>(i) / 48000.0);
            buf[i * 2 + 1] = 0.0; // hard left only
        }
        cf.process(buf.data(), frames, 2);
        double energyL = 0.0, energyR = 0.0;
        for (size_t i = frames / 2; i < frames; ++i) {
            energyL += buf[i * 2] * buf[i * 2];
            energyR += buf[i * 2 + 1] * buf[i * 2 + 1];
        }
        return std::sqrt(energyR / std::max(energyL, 1e-12));
    };

    const double lowBleed = measureBleed(150.0);
    const double highBleed = measureBleed(6000.0);
    CHECK_MSG(lowBleed > 0.3, "lowBleed=" + std::to_string(lowBleed));
    CHECK_MSG(lowBleed > highBleed * 2.5, "lowBleed=" + std::to_string(lowBleed) + " highBleed=" + std::to_string(highBleed));
    std::cout << "  PASS\n";
}

void testDynamics64() {
    std::cout << "[TEST] Dynamics64\n";
    Dynamics64 dyn;
    DynamicsConfig cfg;
    cfg.compEnabled = true;
    cfg.thresholdDb = -20.0;
    cfg.ratio = 4.0;
    cfg.attackMs = 2.0;
    cfg.releaseMs = 50.0;
    cfg.kneeDb = 0.0;
    cfg.makeupDb = 0.0;
    cfg.limiterEnabled = true;
    cfg.ceilingDb = -0.3;
    cfg.lookaheadMs = 3.0;
    dyn.configure(cfg, 48000, 2);

    // Compressor gain reduction test
    std::vector<double> compBuf(24000 * 2);
    for (size_t i = 0; i < 24000; ++i) {
        double v = 0.8 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 48000.0); // ~ -1.94 dBFS
        compBuf[i * 2] = v;
        compBuf[i * 2 + 1] = v;
    }
    dyn.processCompressor(compBuf.data(), 24000);
    CHECK(dyn.currentCompGainReductionDb() < -6.0);

    // Lookahead limiter ceiling test on +12 dBFS input
    dyn.reset();
    const double plus12 = std::pow(10.0, 12.0 / 20.0);
    std::vector<double> limBuf(12000 * 2);
    for (size_t i = 0; i < 12000; ++i) {
        double v = plus12 * std::sin(2.0 * kPi * 440.0 * static_cast<double>(i) / 48000.0);
        limBuf[i * 2] = v;
        limBuf[i * 2 + 1] = v;
    }
    dyn.processLimiter(limBuf.data(), 12000);
    double maxPeak = 0.0;
    for (double s : limBuf) maxPeak = std::max(maxPeak, std::abs(s));
    const double maxDb = 20.0 * std::log10(maxPeak);
    CHECK_MSG(maxDb <= -0.25, "maxDb=" + std::to_string(maxDb));
    std::cout << "  PASS\n";
}

void testDither64() {
    std::cout << "[TEST] Dither64\n";
    for (DitherMode mode : {DitherMode::TPDF, DitherMode::HighPassTPDF,
                            DitherMode::NoiseShapedLipshitz, DitherMode::NoiseShapedShibata}) {
        Dither64 d;
        d.seed(999);
        DitherConfig cfg;
        cfg.mode = mode;
        d.configure(cfg, SampleFormat::S16LE, 44100, 2);

        std::vector<double> zeros(8192 * 2, 0.0);
        std::vector<int16_t> out(8192 * 2);
        d.processAndPack(zeros.data(), out.data(), 8192, false);

        double sumSq = 0.0;
        int16_t maxAbs = 0;
        for (int16_t s : out) {
            sumSq += static_cast<double>(s) * static_cast<double>(s);
            maxAbs = std::max<int16_t>(maxAbs, static_cast<int16_t>(std::abs(static_cast<int>(s))));
        }
        const double rmsLsb = std::sqrt(sumSq / out.size());
        CHECK_MSG(rmsLsb > 0.1 && rmsLsb < 6.0, "rmsLsb=" + std::to_string(rmsLsb));
        CHECK_MSG(maxAbs > 0 && maxAbs < 25, "maxAbs=" + std::to_string(maxAbs));
    }

    // Verify Lipshitz/Shibata safely fall back to TPDF above 48 kHz
    Dither64 hi;
    DitherConfig hiCfg;
    hiCfg.mode = DitherMode::NoiseShapedShibata;
    hi.configure(hiCfg, SampleFormat::S24LE, 96000, 2);
    CHECK(hi.effectiveMode() == DitherMode::TPDF);
    std::cout << "  PASS\n";
}

void testDecoderGaplessEbuR128AndLibrary() {
    std::cout << "[TEST] DecoderGaplessEbuR128AndLibrary\n";
    const fs::path tmpDir = "/tmp/harmonious_test_audio";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const std::string flac1 = (tmpDir / "track1.flac").string();
    const std::string flac2 = (tmpDir / "track2.flac").string();
    const std::string wavHiRes = (tmpDir / "hires96.wav").string();

    const std::string cmd1 = "ffmpeg -y -loglevel error -f lavfi -i \"sine=frequency=440:duration=0.6:sample_rate=44100\" "
                             "-ac 2 -sample_fmt s16 -metadata title=\"Alpha Tone\" -metadata artist=\"Harmonious Test\" "
                             "-metadata album=\"Suite One\" -metadata track=1 \"" + flac1 + "\"";
    const std::string cmd2 = "ffmpeg -y -loglevel error -f lavfi -i \"sine=frequency=880:duration=0.6:sample_rate=44100\" "
                             "-ac 2 -sample_fmt s16 -metadata title=\"Beta Tone\" -metadata artist=\"Harmonious Test\" "
                             "-metadata album=\"Suite One\" -metadata track=2 \"" + flac2 + "\"";
    const std::string cmd3 = "ffmpeg -y -loglevel error -f lavfi -i \"sine=frequency=1000:duration=0.5:sample_rate=96000\" "
                             "-ac 2 -c:a pcm_s24le \"" + wavHiRes + "\"";

    CHECK(std::system(cmd1.c_str()) == 0);
    CHECK(std::system(cmd2.c_str()) == 0);
    CHECK(std::system(cmd3.c_str()) == 0);

    // 1. AudioDecoder check
    AudioDecoder dec;
    CHECK(dec.open(flac1));
    CHECK(dec.format().sampleRate == 44100);
    CHECK(dec.format().channels == 2);
    CHECK(dec.durationSeconds() > 0.5 && dec.durationSeconds() < 0.7);
    std::vector<double> pcm(4096 * 2);
    size_t totalFrames = 0;
    while (size_t n = dec.readFrames(pcm.data(), 4096)) totalFrames += n;
    CHECK(totalFrames >= 26000 && totalFrames <= 27000);
    dec.close();

    // 2. LoudnessScanner (EBU R128) check
    LoudnessResult lr = LoudnessScanner::scanFile(flac1, -18.0);
    CHECK(lr.ok);
    CHECK_MSG(lr.integratedLufs > -40.0 && lr.integratedLufs < 0.0,
              "lufs=" + std::to_string(lr.integratedLufs));
    CHECK(lr.truePeakDbtp > -40.0 && lr.truePeakDbtp < 1.0);

    // 3. TagLib MetadataReader check
    TrackRecord rec;
    CHECK(MetadataReader::readFile(flac1, rec));
    CHECK(rec.title == "Alpha Tone");
    CHECK(rec.artist == "Harmonious Test");
    CHECK(rec.album == "Suite One");
    CHECK(rec.sampleRate == 44100);

    // 4. LibraryDatabase scan, search, albums/artists/hi-res, playlist, M3U8 round-trip
    LibraryDatabase db;
    CHECK(db.open(":memory:"));
    CHECK(db.addWatchedFolder(tmpDir.string()));
    CHECK(db.scanAllFolders() == 3);
    CHECK(db.trackCount() == 3);
    CHECK(db.searchTracks("Alpha").size() == 1);
    CHECK(db.hiResTracks().size() == 1);
    CHECK(db.albums().size() >= 1);
    CHECK(db.artists().size() >= 1);

    const int64_t plId = db.createPlaylist("Test Mix");
    CHECK(plId > 0);
    TrackRecord t1, t2;
    CHECK(db.trackByPath(flac1, t1));
    CHECK(db.trackByPath(flac2, t2));
    CHECK(db.addToPlaylist(plId, t1.id));
    CHECK(db.addToPlaylist(plId, t2.id));
    CHECK(db.playlistTracks(plId).size() == 2);

    const std::string m3uPath = (tmpDir / "mix.m3u8").string();
    CHECK(db.exportM3u(plId, m3uPath));
    const int64_t pl2 = db.importM3u(m3uPath, "Imported Mix");
    CHECK(pl2 > 0);
    CHECK(db.playlistTracks(pl2).size() == 2);

    // 5. PlaybackEngine gapless playback with NullOutput
    PlaybackEngine engine;
    engine.setCustomOutput(std::make_unique<NullOutput>(false), "null-test");
    std::atomic<int> tracksStarted{0};
    std::atomic<bool> queuedNext{false};
    std::atomic<bool> ended{false};
    engine.onTrackStarted = [&](const std::string&) { tracksStarted.fetch_add(1); };
    engine.onNeedNextTrack = [&]() {
        bool expected = false;
        if (queuedNext.compare_exchange_strong(expected, true)) {
            engine.queueNextGapless(flac2);
        }
    };
    engine.onTrackEnded = [&]() { ended.store(true); };

    CHECK(engine.playFile(flac1));
    for (int i = 0; i < 200 && !ended.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    engine.stop();
    CHECK_MSG(tracksStarted.load() == 2, "tracksStarted=" + std::to_string(tracksStarted.load()));
    CHECK_MSG(engine.totalOutputFrames() >= 52000,
              "totalOutputFrames=" + std::to_string(engine.totalOutputFrames()));

    fs::remove_all(tmpDir, ec);
    std::cout << "  PASS\n";
}

} // namespace

void testConvolver64() {
    std::cout << "[TEST] Convolver64\n";
    // 1. Dirac impulse identity check
    Convolver64 conv;
    std::vector<double> ir(256, 0.0);
    ir[0] = 1.0;
    CHECK(conv.loadIrSamples(ir.data(), ir.size(), 1, 48000, 48000, true, "dirac"));
    ConvolverConfig cfg;
    cfg.enabled = true;
    cfg.wetPercent = 100.0;
    conv.configure(cfg, 48000);
    CHECK(conv.isActive());

    const size_t total = Convolver64::kBlockSize * 4;
    std::vector<double> in(total * 2, 0.0);
    for (size_t i = 0; i < total; ++i) {
        in[i * 2] = 0.4 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 48000.0);
        in[i * 2 + 1] = -0.3 * std::cos(2.0 * kPi * 500.0 * static_cast<double>(i) / 48000.0);
    }
    std::vector<double> out = in;
    conv.process(out.data(), total, 2);

    // Output is delayed by kBlockSize frames (UPOLS block latency)
    double maxErr = 0.0;
    for (size_t i = Convolver64::kBlockSize * 2; i < total; ++i) {
        maxErr = std::max(maxErr, std::abs(out[i * 2] - in[(i - Convolver64::kBlockSize) * 2]));
        maxErr = std::max(maxErr, std::abs(out[i * 2 + 1] - in[(i - Convolver64::kBlockSize) * 2 + 1]));
    }
    CHECK_MSG(maxErr < 1e-6, "maxErr=" + std::to_string(maxErr));

    // 2. 4-channel true-stereo IR check (cross-channel bleed L->R)
    std::vector<double> ir4(64 * 4, 0.0);
    ir4[1] = 0.8; // filter 1 = L->R
    CHECK(conv.loadIrSamples(ir4.data(), 64, 4, 48000, 48000, false, "true-stereo"));
    std::vector<double> ts(Convolver64::kBlockSize * 4 * 2, 0.0);
    for (size_t i = 0; i < Convolver64::kBlockSize * 4; ++i) {
        ts[i * 2] = 0.5 * std::sin(2.0 * kPi * 440.0 * static_cast<double>(i) / 48000.0);
        ts[i * 2 + 1] = 0.0;
    }
    conv.process(ts.data(), Convolver64::kBlockSize * 4, 2);
    double rEnergy = 0.0;
    for (size_t i = Convolver64::kBlockSize * 2; i < Convolver64::kBlockSize * 4; ++i) {
        rEnergy += ts[i * 2 + 1] * ts[i * 2 + 1];
    }
    CHECK_MSG(rEnergy > 10.0, "rEnergy=" + std::to_string(rEnergy));

    // 3. Auto-resampling check (44.1 kHz IR -> 96 kHz working rate)
    std::vector<double> ir44(441, 0.0);
    ir44[10] = 0.9;
    CHECK(conv.loadIrSamples(ir44.data(), ir44.size(), 1, 44100, 96000, true, "ir44"));
    CHECK(conv.info().workingSampleRate == 96000);
    CHECK(conv.info().taps > 900);
    std::cout << "  PASS\n";
}

void testTimePitch64() {
    std::cout << "[TEST] TimePitch64\n";
    TimePitch64 tp;
    TimePitchConfig cfg;
    cfg.enabled = false;
    tp.configure(cfg, 48000, 2);
    CHECK(!tp.isActive());

    // 1.25x tempo ratio check
    cfg.enabled = true;
    cfg.tempoRatio = 1.25;
    cfg.pitchSemitones = 0.0;
    tp.configure(cfg, 48000, 2);
    CHECK(tp.isActive());

    const size_t inFrames = 48000;
    std::vector<double> in(inFrames * 2);
    for (size_t i = 0; i < inFrames; ++i) {
        double v = 0.5 * std::sin(2.0 * kPi * 440.0 * static_cast<double>(i) / 48000.0);
        in[i * 2] = v;
        in[i * 2 + 1] = v;
    }
    std::vector<double> out;
    tp.process(in.data(), inFrames, out);
    tp.flush(out);
    const size_t outFrames = out.size() / 2;
    const double ratio = static_cast<double>(inFrames) / std::max<size_t>(1, outFrames);
    CHECK_MSG(ratio > 1.05 && ratio < 1.50, "ratio=" + std::to_string(ratio) + " outFrames=" + std::to_string(outFrames));

    // +4 semitone pitch shift check
    cfg.tempoRatio = 1.0;
    cfg.pitchSemitones = 4.0;
    tp.configure(cfg, 48000, 2);
    tp.reset();
    std::vector<double> pitched;
    tp.process(in.data(), 24000, pitched);
    tp.flush(pitched);
    CHECK(!pitched.empty());
    bool anyNonZero = false;
    for (double s : pitched) {
        CHECK(std::isfinite(s));
        if (std::abs(s) > 0.05) anyNonZero = true;
    }
    CHECK(anyNonZero);
    std::cout << "  PASS\n";
}

void testCueSheetAndSegmentPlayback() {
    std::cout << "[TEST] CueSheetAndSegmentPlayback\n";
    const fs::path tmpDir = "/tmp/harmonious_test_cue";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const std::string imgPath = (tmpDir / "album.flac").string();
    const std::string cuePath = (tmpDir / "album.cue").string();
    const std::string cmd = "ffmpeg -y -loglevel error -f lavfi -i \"sine=frequency=440:duration=1.6:sample_rate=44100\" "
                            "-ac 2 -sample_fmt s16 \"" + imgPath + "\"";
    CHECK(std::system(cmd.c_str()) == 0);

    {
        std::ofstream ofs(cuePath);
        ofs << "REM GENRE Audiophile\n"
            << "REM DATE 2026\n"
            << "PERFORMER \"Cue Artist\"\n"
            << "TITLE \"Cue Album\"\n"
            << "FILE \"album.wav\" WAVE\n" // intentionally .wav to verify fallback to .flac!
            << "  TRACK 01 AUDIO\n"
            << "    TITLE \"Part One\"\n"
            << "    INDEX 01 00:00:00\n"
            << "  TRACK 02 AUDIO\n"
            << "    TITLE \"Part Two\"\n"
            << "    INDEX 01 00:00:60\n"; // 60/75 = 0.80 sec
    }

    LibraryDatabase db;
    CHECK(db.open(":memory:"));
    CHECK(db.scanFolder(tmpDir.string()) == 2); // expanded CUE, NO duplicate monolithic album.flac!
    CHECK(db.trackCount() == 2);

    const auto tracks = db.allTracks();
    CHECK(tracks.size() == 2);
    CHECK(tracks[0].isCueTrack && tracks[1].isCueTrack);
    CHECK(tracks[0].title == "Part One");
    CHECK(tracks[1].title == "Part Two");
    CHECK_MSG(std::abs(tracks[0].endSec - 0.8) < 0.02, "end0=" + std::to_string(tracks[0].endSec));
    CHECK_MSG(std::abs(tracks[1].startSec - 0.8) < 0.02, "start1=" + std::to_string(tracks[1].startSec));

    // Verify exact segment decoding
    AudioDecoder dec;
    CHECK(dec.open(tracks[1].path, nullptr, tracks[1].startSec, tracks[1].endSec));
    std::vector<double> buf(4096 * 2);
    size_t got = 0;
    while (size_t n = dec.readFrames(buf.data(), 4096)) got += n;
    CHECK_MSG(got > 30000 && got < 40000, "got=" + std::to_string(got));

    // Gapless playback across CUE tracks
    PlaybackEngine engine;
    engine.setCustomOutput(std::make_unique<NullOutput>(false), "null-cue");
    std::atomic<int> started{0};
    std::atomic<bool> queued{false};
    std::atomic<bool> ended{false};
    engine.onTrackStarted = [&](const std::string&) { started.fetch_add(1); };
    engine.onNeedNextTrack = [&]() {
        bool expected = false;
        if (queued.compare_exchange_strong(expected, true)) {
            engine.queueNextGapless(tracks[1].path, {}, tracks[1].startSec, tracks[1].endSec);
        }
    };
    engine.onTrackEnded = [&]() { ended.store(true); };
    CHECK(engine.playFile(tracks[0].path, {}, tracks[0].startSec, tracks[0].endSec));
    for (int i = 0; i < 200 && !ended.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    engine.stop();
    CHECK_MSG(started.load() == 2, "started=" + std::to_string(started.load()));

    fs::remove_all(tmpDir, ec);
    std::cout << "  PASS\n";
}

void testLyricsParser() {
    std::cout << "[TEST] LyricsParser\n";
    const std::string lrc =
        "[ti:Demo Song]\n"
        "[offset:500]\n"
        "[00:01.00][00:10.00]Repeated line\n"
        "[00:05.25]Middle line\n";
    const auto doc = LyricsParser::parseText(lrc, "test.lrc");
    CHECK(doc.synced);
    CHECK(doc.lines.size() == 3);
    CHECK_MSG(std::abs(doc.lines[0].timeSec - 1.5) < 0.01, "t0=" + std::to_string(doc.lines[0].timeSec));
    CHECK(doc.activeLineIndex(0.5) == -1);
    CHECK(doc.activeLineIndex(2.0) == 0);
    CHECK(doc.activeLineIndex(6.0) == 1);
    CHECK(doc.activeLineIndex(12.0) == 2);

    const auto plain = LyricsParser::parseText("Line one\nLine two\n", "plain");
    CHECK(!plain.synced);
    CHECK(plain.lines.size() == 2);
    std::cout << "  PASS\n";
}

void testWaveformDrTagWriteAndOfflineGuard() {
    std::cout << "[TEST] WaveformDrTagWriteAndOfflineGuard\n";
    // 1. Strict offline guard: reject HTTP URLs!
    AudioDecoder netGuard;
    std::string err;
    CHECK(!netGuard.open("http://127.0.0.1:8000/stream.mp3", &err));
    CHECK(!netGuard.open("https://example.com/audio.flac", &err));

    const fs::path tmpDir = "/tmp/harmonious_test_p2";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const std::string flac = (tmpDir / "sample.flac").string();
    const std::string cmd = "ffmpeg -y -loglevel error -f lavfi -i \"sine=frequency=440:duration=0.8:sample_rate=44100\" "
                            "-ac 2 -sample_fmt s16 -metadata title=\"Original\" \"" + flac + "\"";
    CHECK(std::system(cmd.c_str()) == 0);

    // 2. Waveform generator + SQLite cache round-trip
    const auto wf = WaveformGenerator::generate(flac, 0.0, 0.0, 400);
    CHECK(wf.peaks.size() == 400);
    CHECK(wf.rms.size() == 400);
    CHECK(wf.peaks[200] > 10);

    LibraryDatabase db;
    CHECK(db.open(":memory:"));
    CHECK(db.saveWaveform(flac, wf.peaks, wf.rms));
    std::vector<uint8_t> cachedP, cachedR;
    CHECK(db.loadWaveform(flac, cachedP, cachedR));
    CHECK(cachedP == wf.peaks);
    CHECK(cachedR == wf.rms);

    // 3. TT-DR dynamic range alongside EBU R128
    const auto lr = LoudnessScanner::scanFile(flac, -18.0);
    CHECK(lr.ok);
    CHECK_MSG(lr.dynamicRangeDb >= 0.0 && lr.dynamicRangeDb < 30.0,
              "dr=" + std::to_string(lr.dynamicRangeDb));

    // 4. Tag write round-trip
    TrackRecord rec;
    CHECK(MetadataReader::readFile(flac, rec));
    rec.title = "Edited Offline Title";
    rec.artist = "Edited Artist";
    rec.album = "Edited Album";
    rec.year = 2026;
    CHECK(MetadataReader::writeTags(rec, "[00:00.50]Offline lyric", true, &err));

    TrackRecord readBack;
    CHECK(MetadataReader::readFile(flac, readBack));
    CHECK(readBack.title == "Edited Offline Title");
    CHECK(readBack.artist == "Edited Artist");
    CHECK(readBack.album == "Edited Album");
    CHECK(readBack.year == 2026);
    CHECK(MetadataReader::readEmbeddedLyrics(flac).find("Offline lyric") != std::string::npos);

    fs::remove_all(tmpDir, ec);
    std::cout << "  PASS\n";
}

void testPerChannelAndGraphicEq() {
    std::cout << "[TEST] PerChannelAndGraphicEq\n";
    const uint32_t sr = 48000;

    // Left-only boost leaves Right untouched
    ParametricEqConfig lCfg;
    lCfg.enabled = true;
    lCfg.bands.push_back({true, FilterType::Peaking, 1000.0, 9.0, 1.4, EqChannel::Left});
    ParametricEq eq;
    eq.configure(lCfg, sr, 2);
    std::vector<double> buf(sr / 2 * 2);
    for (size_t i = 0; i < sr / 2; ++i) {
        double v = 0.1 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / sr);
        buf[i * 2] = v; buf[i * 2 + 1] = v;
    }
    eq.process(buf.data(), sr / 2);
    double rmsL = 0.0, rmsR = 0.0;
    for (size_t i = sr / 4; i < sr / 2; ++i) {
        rmsL += buf[i * 2] * buf[i * 2];
        rmsR += buf[i * 2 + 1] * buf[i * 2 + 1];
    }
    CHECK_MSG(rmsL > rmsR * 6.0, "Left boost should leave Right untouched");

    // Mid/Side: boost Side on identical L=R mono should yield zero change
    ParametricEqConfig msCfg;
    msCfg.enabled = true;
    msCfg.bands.push_back({true, FilterType::Peaking, 1000.0, 12.0, 1.0, EqChannel::Side});
    eq.configure(msCfg, sr, 2);
    std::vector<double> mono(4096 * 2);
    for (size_t i = 0; i < 4096; ++i) {
        double v = 0.25 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / sr);
        mono[i * 2] = v; mono[i * 2 + 1] = v;
    }
    const auto monoOrig = mono;
    eq.process(mono.data(), 4096);
    double maxDiff = 0.0;
    for (size_t i = 0; i < mono.size(); ++i) maxDiff = std::max(maxDiff, std::abs(mono[i] - monoOrig[i]));
    CHECK_MSG(maxDiff < 1e-9, "maxDiff=" + std::to_string(maxDiff));

    // 10-band ISO Graphic EQ
    ParametricEqConfig gCfg;
    gCfg.enabled = true;
    gCfg.graphicMode = true;
    gCfg.graphicGainsDb[5] = 6.0; // 1 kHz +6 dB
    eq.configure(gCfg, sr, 2);
    CHECK(eq.isGraphicMode());
    CHECK(eq.activeBandCount() == 1);
    const double mag1k = eq.compositeMagnitudeDb(1000.0, sr);
    CHECK_MSG(std::abs(mag1k - 6.0) < 0.1, "mag1k=" + std::to_string(mag1k));
    std::cout << "  PASS\n";
}

void testAmbiophonicsAndChannelDelay() {
    std::cout << "[TEST] AmbiophonicsAndChannelDelay\n";
    Ambiophonics64 ambi;
    AmbiophonicsConfig ac;
    ac.enabled = true;
    ac.attenuationDb = 3.0;
    ac.delayUs = 70.0;
    ac.lpfCutoffHz = 5000.0;
    ambi.configure(ac, 48000);

    // BIBO stability on white noise
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> dist(-0.5, 0.5);
    std::vector<double> noise(16384 * 2);
    for (auto& s : noise) s = dist(rng);
    ambi.process(noise.data(), 16384, 2);
    double maxAbs = 0.0;
    for (double s : noise) {
        CHECK(std::isfinite(s));
        maxAbs = std::max(maxAbs, std::abs(s));
    }
    CHECK_MSG(maxAbs < 3.0, "maxAbs=" + std::to_string(maxAbs));

    // Exact fractional delay check: 10 ms at 48 kHz = 480 samples
    ChannelDelay64 cd;
    ChannelDelayConfig dc;
    dc.enabled = true;
    dc.leftMs = 10.0;
    dc.rightMs = 0.0;
    cd.configure(dc, 48000);
    std::vector<double> imp(1000 * 2, 0.0);
    imp[0] = 1.0; imp[1] = 1.0;
    cd.process(imp.data(), 1000, 2);
    CHECK_MSG(std::abs(imp[480 * 2] - 1.0) < 1e-6, "L impulse should land at frame 480");
    CHECK_MSG(std::abs(imp[1] - 1.0) < 1e-6, "R impulse should stay at frame 0");
    std::cout << "  PASS\n";
}

void testAdaptiveLoudnessAndAgc() {
    std::cout << "[TEST] AdaptiveLoudnessAndAgc\n";
    AdaptiveLoudness64 al;
    AdaptiveLoudnessConfig alc;
    alc.enabled = true;
    alc.strength = 0.8;
    alc.referenceDb = 0.0;
    al.configure(alc, 0.0, 48000, 2);
    const double bassAt0 = al.bassBoostDb();
    al.configure(alc, -24.0, 48000, 2);
    const double bassAtNeg24 = al.bassBoostDb();
    CHECK(bassAt0 < 0.1);
    CHECK_MSG(bassAtNeg24 > 5.0, "bassAtNeg24=" + std::to_string(bassAtNeg24));

    Agc64 agc;
    AgcConfig ac;
    ac.enabled = true;
    ac.targetDb = -14.0;
    ac.maxBoostDb = 12.0;
    ac.gateDb = -55.0;
    ac.attackMs = 20.0;
    ac.releaseMs = 80.0;
    agc.configure(ac, 48000);

    // Quiet -30 dBFS signal should get boosted
    std::vector<double> quiet(48000 * 2);
    const double amp = std::pow(10.0, -30.0 / 20.0);
    for (size_t i = 0; i < 48000; ++i) {
        double v = amp * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 48000.0);
        quiet[i * 2] = v; quiet[i * 2 + 1] = v;
    }
    agc.process(quiet.data(), 48000, 2);
    CHECK_MSG(agc.currentGainDb() > 4.0, "gainDb=" + std::to_string(agc.currentGainDb()));

    // Noise gate freezes gain during -70 dBFS silence
    agc.reset();
    std::vector<double> sil(12000 * 2, 1e-4);
    agc.process(sil.data(), 12000, 2);
    CHECK_MSG(std::abs(agc.currentGainDb()) < 0.5, "gate should freeze gain");
    std::cout << "  PASS\n";
}

void testDsdModulatorAndDoP() {
    std::cout << "[TEST] DsdModulatorAndDoP\n";
    DsdModulator64 mod;
    DsdOutputConfig cfg;
    cfg.mode = DsdOutputMode::DoP64;
    cfg.gainDb = -6.0;
    mod.configure(cfg, 44100, 2, SampleFormat::S32LE);
    CHECK(mod.isActive());

    const size_t inFrames = 2205; // 50 ms
    std::vector<double> in(inFrames * 2);
    for (size_t i = 0; i < inFrames; ++i) {
        double v = 0.5 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 44100.0);
        in[i * 2] = v; in[i * 2 + 1] = -v;
    }
    std::vector<uint8_t> out;
    const size_t outFrames = mod.processAndPack(in.data(), inFrames, out);
    CHECK(outFrames > 4000);
    CHECK(out.size() == outFrames * 2 * 4);

    // Verify alternating DoP v1.1 markers (0x05 / 0xFA) on MSB byte of every frame
    for (size_t f = 0; f < outFrames; ++f) {
        const uint8_t mL = out[(f * 2 + 0) * 4 + 3];
        const uint8_t mR = out[(f * 2 + 1) * 4 + 3];
        const uint8_t expected = (f % 2 == 0) ? 0x05 : 0xFA;
        CHECK(mL == expected && mR == expected);
    }

    // Verify Native DSD U32BE packing produces valid byte stream
    cfg.mode = DsdOutputMode::NativeDsd64;
    mod.configure(cfg, 44100, 2, SampleFormat::DsdU32BE);
    const size_t natFrames = mod.processAndPack(in.data(), inFrames, out);
    CHECK(natFrames > 2000);
    CHECK(out.size() == natFrames * 2 * 4);
    std::cout << "  PASS\n";
}

void testAbLoopSkipSilenceAndBookmarks() {
    std::cout << "[TEST] AbLoopSkipSilenceAndBookmarks\n";
    LibraryDatabase db;
    CHECK(db.open(":memory:"));

    TrackRecord t;
    t.path = "/tmp/fake_symphony.flac";
    t.segmentKey = t.path;
    t.title = "Symphony No. 9";
    t.artist = "Orchestra";
    t.composer = "Beethoven";
    t.genre = "Classical";
    t.album = "Live 2026";
    t.favorite = true;
    CHECK(db.upsertTrack(t));
    TrackRecord loaded;
    CHECK(db.trackBySegmentKey(t.segmentKey, loaded));
    CHECK(db.setFavorite(loaded.id, true));

    CHECK(db.composers().size() == 1 && db.composers()[0] == "Beethoven");
    CHECK(db.tracksByComposer("Beethoven").size() == 1);
    CHECK(db.genres().size() == 1 && db.genres()[0] == "Classical");
    CHECK(db.favoriteTracks().size() == 1);

    const int64_t bmId = db.addBookmark(t.segmentKey, t.title, 123.5, "Ode theme");
    CHECK(bmId > 0);
    const auto bms = db.bookmarks();
    CHECK(bms.size() == 1 && std::abs(bms[0].positionSec - 123.5) < 0.01);
    CHECK(db.deleteBookmark(bmId));
    CHECK(db.bookmarks().empty());

    // Verify PlaybackEngine A-B loop state API
    PlaybackEngine eng;
    eng.setAbLoop(1.0, 3.5);
    bool active = false; double a = 0, b = 0;
    eng.abLoopState(active, a, b);
    CHECK(active && std::abs(a - 1.0) < 0.01 && std::abs(b - 3.5) < 0.01);
    eng.clearAbLoop();
    eng.abLoopState(active, a, b);
    CHECK(!active);
    std::cout << "  PASS\n";
}

void testDsdPipeWireSafetyGuard() {
    std::cout << "[TEST] DsdPipeWireSafetyGuard\n";
    // 1. PipeWireOutput MUST reject Native DSD formats explicitly (never fall through to Float32!)
    PipeWireOutput pw;
    StreamFormat desired{176400, 2, 1, SampleFormat::DsdU32BE, "DSD", 0, true};
    StreamFormat actual{};
    std::string err;
    CHECK(!pw.open("default", desired, actual, 100, &err));
    CHECK(!err.empty());
    desired.sampleFormat = SampleFormat::DsdU32LE;
    err.clear();
    CHECK(!pw.open("default", desired, actual, 100, &err));
    CHECK(!err.empty());

    // 2. DspPipeline MUST NOT enable DSD modulator when output is Float32 PCM (prevents white static!)
    DspPipeline pipe;
    DspConfig cfg;
    cfg.bitPerfectMode = false;
    cfg.dsdOutput.mode = DsdOutputMode::NativeDsd128;
    StreamFormat src{44100, 2, 24, SampleFormat::S24LE, "flac", 0, false};
    StreamFormat outPcm{44100, 2, 32, SampleFormat::Float32, "PipeWire", 0, false};
    pipe.configure(cfg, src, outPcm);
    std::vector<double> tone(1024 * 2);
    for (size_t i = 0; i < 1024; ++i) {
        const double s = 0.25 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 44100.0);
        tone[i * 2] = s;
        tone[i * 2 + 1] = s;
    }
    std::vector<uint8_t> outBytes;
    const size_t nFrames = pipe.process(tone.data(), 1024, outBytes);
    CHECK(nFrames == 1024);
    CHECK(outBytes.size() == 1024 * 2 * sizeof(float));
    const auto* f = reinterpret_cast<const float*>(outBytes.data());
    double maxAbs = 0.0;
    for (size_t i = 0; i < 1024 * 2; ++i) maxAbs = std::max(maxAbs, static_cast<double>(std::abs(f[i])));
    CHECK_MSG(maxAbs > 0.1 && maxAbs < 0.45, "Expected clean PCM tone, got maxAbs=" + std::to_string(maxAbs));

    // Also verify DoP rejected on Float32
    cfg.dsdOutput.mode = DsdOutputMode::DoP64;
    pipe.configure(cfg, src, outPcm);
    pipe.process(tone.data(), 1024, outBytes);
    const auto sp = pipe.buildSignalPath("PipeWire", "default");
    bool foundDsdStage = false;
    for (const auto& st : sp.stages) {
        if (st.name.find("DSD") != std::string::npos) foundDsdStage = true;
    }
    CHECK(!foundDsdStage);
    std::cout << "  PASS\n";
}

void testDacProfilesAndLibraryDeleteAndArtwork() {
    std::cout << "[TEST] DacProfilesAndLibraryDeleteAndArtwork\n";
    // 1. Fosi Audio DS1 USB profile lookup
    DacProfile ds1;
    CHECK(dac::lookupByVidPid("2fc6:f823", ds1));
    CHECK(ds1.modelName == "Fosi Audio DS1");
    CHECK(ds1.dacChip == "ES9038Q2M");
    CHECK(ds1.maxPcmRate == 768000);
    CHECK(ds1.supportsNativeDsd);
    CHECK(ds1.preferHardwareVolume);

    // 2. LibraryDatabase deleteTrack & deleteTracksByPath cascade cleanly
    LibraryDatabase db;
    CHECK(db.open(":memory:"));
    TrackRecord t1;
    t1.path = "/tmp/del_test_a.flac";
    t1.segmentKey = t1.path;
    t1.title = "To Delete";
    t1.artist = "Artist";
    t1.album = "Album";
    CHECK(db.upsertTrack(t1));
    TrackRecord loaded;
    CHECK(db.trackBySegmentKey(t1.segmentKey, loaded));
    const int64_t plId = db.createPlaylist("P1");
    CHECK(db.addToPlaylist(plId, loaded.id));
    CHECK(db.addBookmark(t1.segmentKey, t1.title, 12.0, "bm") > 0);
    CHECK(db.saveWaveform(t1.segmentKey, {10, 20}, {5, 10}));

    CHECK(db.deleteTrack(t1.segmentKey));
    CHECK(!db.trackBySegmentKey(t1.segmentKey, loaded));
    CHECK(db.playlistTracks(plId).empty());
    CHECK(db.bookmarks().empty());
    std::vector<uint8_t> pk, rm;
    CHECK(!db.loadWaveform(t1.segmentKey, pk, rm));

    // deleteTracksByPath removes multiple CUE virtual tracks sharing the same album file
    TrackRecord c1 = t1, c2 = t1;
    c1.path = "/tmp/cue_album.flac"; c1.segmentKey = c1.path + "#cue=1"; c1.isCueTrack = true; c1.trackNumber = 1;
    c2.path = "/tmp/cue_album.flac"; c2.segmentKey = c2.path + "#cue=2"; c2.isCueTrack = true; c2.trackNumber = 2;
    CHECK(db.upsertTrack(c1));
    CHECK(db.upsertTrack(c2));
    CHECK(db.trackCount() == 2);
    CHECK(db.deleteTracksByPath("/tmp/cue_album.flac"));
    CHECK(db.trackCount() == 0);

    // 3. MetadataReader::writeArtwork round-trip via ffmpeg-created temp FLAC
    const std::string flacPath = "/tmp/ch_art_test.flac";
    std::remove(flacPath.c_str());
    const int rc = std::system("ffmpeg -y -f lavfi -i sine=frequency=440:duration=0.2 -c:a flac /tmp/ch_art_test.flac >/dev/null 2>&1");
    if (rc == 0) {
        // Minimal valid 1x1 JPEG bytes header+EOI test blob
        std::vector<uint8_t> fakeImg = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xFF, 0xD9};
        std::string werr;
        CHECK_MSG(MetadataReader::writeArtwork(flacPath, fakeImg, "image/jpeg", &werr), werr);
        const ArtworkData art = MetadataReader::extractArtwork(flacPath);
        CHECK(!art.empty());
        CHECK(art.bytes == fakeImg);
        std::remove(flacPath.c_str());
    }
    std::cout << "  PASS\n";
}

void testLibraryRefreshIncrementalAndPruning() {
    std::cout << "[TEST] LibraryRefreshIncrementalAndPruning\n";
    const std::string tmpDir = "/tmp/ch_refresh_test_dir";
    std::filesystem::remove_all(tmpDir);
    std::filesystem::create_directories(tmpDir);

    auto makeWav = [](const std::string& p, double durSec) {
        const std::string cmd = "ffmpeg -y -f lavfi -i sine=frequency=440:duration="
            + std::to_string(durSec) + " -c:a pcm_s16le \"" + p + "\" >/dev/null 2>&1";
        return std::system(cmd.c_str()) == 0;
    };

    const std::string f1 = tmpDir + "/track1.wav";
    const std::string f2 = tmpDir + "/track2.wav";
    const std::string f3 = tmpDir + "/track3.wav";
    CHECK(makeWav(f1, 0.25));
    CHECK(makeWav(f2, 0.25));

    LibraryDatabase db;
    CHECK(db.open(":memory:"));
    CHECK(db.addWatchedFolder(tmpDir));

    const auto s1 = db.refreshLibrary();
    CHECK(s1.added == 2);
    CHECK(s1.updated == 0);
    CHECK(s1.removed == 0);
    CHECK(s1.totalTracks == 2);

    // Save scanned loudness on track1 and verify refresh preserves it and skips unchanged files.
    CHECK(db.updateLoudnessAndDr(std::filesystem::canonical(f1).string(), -12.3, -1.0, -5.7, 0.89, 10.5));
    const auto s2 = db.refreshLibrary();
    CHECK(s2.added == 0);
    CHECK(s2.updated == 0);
    CHECK(s2.removed == 0);
    CHECK(s2.totalTracks == 2);

    TrackRecord r1;
    CHECK(db.trackByPath(std::filesystem::canonical(f1).string(), r1));
    CHECK(r1.hasRgTrack);
    CHECK(std::abs(r1.rgTrackGainDb - (-5.7)) < 0.01);

    // Add track3, remove track1, modify track2 (different duration/size).
    CHECK(makeWav(f3, 0.25));
    std::filesystem::remove(f1);
    CHECK(makeWav(f2, 0.50));

    const auto s3 = db.refreshLibrary();
    CHECK(s3.added == 1);
    CHECK(s3.updated == 1);
    CHECK(s3.removed == 1);
    CHECK(s3.totalTracks == 2);

    std::filesystem::remove_all(tmpDir);
    std::cout << "  PASS\n";
}

void testBpmKeyAnalyzer() {
    std::cout << "[TEST] BpmKeyAnalyzer\n";
    constexpr uint32_t kRate = 22050;
    constexpr size_t kSec = 10;
    constexpr size_t kN = kRate * kSec;

    // 1. Synthesize 120 BPM sharp percussive pulse train (beat every 0.5 s)
    std::vector<double> click(kN, 0.0);
    for (size_t i = 0; i < kN; ++i) {
        const double t = static_cast<double>(i) / kRate;
        const double beatT = std::fmod(t, 0.5);
        if (beatT < 0.06) {
            click[i] = 0.85 * std::exp(-beatT * 60.0) * std::sin(2.0 * 3.14159265358979323846 * 120.0 * beatT);
        }
    }
    const auto bpmRes = BpmKeyAnalyzer::analyzeMono(click.data(), click.size(), kRate);
    CHECK(std::abs(bpmRes.bpm - 120.0) <= 2.0);

    // 2. Synthesize pure A-minor triad (A3=220, C4=261.63, E4=329.63) + A2 bass=110
    std::vector<double> amin(kRate * 4, 0.0);
    for (size_t i = 0; i < amin.size(); ++i) {
        const double t = static_cast<double>(i) / kRate;
        amin[i] = 0.25 * std::sin(2.0 * 3.14159265358979323846 * 110.0 * t)
                + 0.30 * std::sin(2.0 * 3.14159265358979323846 * 220.0 * t)
                + 0.25 * std::sin(2.0 * 3.14159265358979323846 * 261.6256 * t)
                + 0.25 * std::sin(2.0 * 3.14159265358979323846 * 329.6276 * t);
    }
    const auto keyRes = BpmKeyAnalyzer::analyzeMono(amin.data(), amin.size(), kRate);
    // A minor is index 21 (12 + 9)
    CHECK(keyRes.musicalKey == 21);
    CHECK(BpmKeyAnalyzer::semitonesBetween(21, 12) == 3); // Am -> Cm = +3 st
    CHECK(BpmKeyAnalyzer::semitonesBetween(0, 11) == -1); // C -> B = -1 st
    CHECK(BpmKeyAnalyzer::keyName(21) == "A Minor (8A)");
    std::cout << "  PASS\n";
}

void testRemixEngineMixAndExportAndPresets() {
    std::cout << "[TEST] RemixEngineMixAndExportAndPresets\n";
    const std::string tmpDir = "/tmp/harmonious_remix_test";
    std::filesystem::remove_all(tmpDir);
    std::filesystem::create_directories(tmpDir);

    constexpr uint32_t kRate = 44100;
    constexpr size_t kFrames = kRate / 2; // 0.5 s
    std::vector<double> toneA(kFrames * 2, 0.0);
    std::vector<double> toneB(kFrames * 2, 0.0);
    for (size_t i = 0; i < kFrames; ++i) {
        const double t = static_cast<double>(i) / kRate;
        const double sA = 0.4 * std::sin(2.0 * 3.14159265358979323846 * 440.0 * t);
        const double sB = 0.4 * std::sin(2.0 * 3.14159265358979323846 * 660.0 * t);
        toneA[i * 2] = toneA[i * 2 + 1] = sA;
        toneB[i * 2] = toneB[i * 2 + 1] = sB;
    }

    const std::string srcA = tmpDir + "/stem_vocals.flac";
    const std::string srcB = tmpDir + "/stem_drums.flac";
    const std::string expFlac = tmpDir + "/mixed_out.flac";
    std::string err;
    CHECK_MSG(StemSeparator::writeFlacStereo24(srcA, toneA.data(), kFrames, kRate, &err), err);
    CHECK_MSG(StemSeparator::writeFlacStereo24(srcB, toneB.data(), kFrames, kRate, &err), err);
    const auto szABefore = std::filesystem::file_size(srcA);

    RemixConfig cfg;
    cfg.autoSync = true;
    cfg.masterBpm = 120.0;
    cfg.masterKey = -1;
    cfg.lanes[0].stemPath = srcA;
    cfg.lanes[0].sourceBpm = 120.0;
    cfg.lanes[0].solo = true; // Solo vocals -> silence drums
    cfg.lanes[1].stemPath = srcB;
    cfg.lanes[1].sourceBpm = 120.0;

    RemixEngine eng;
    CHECK(eng.configure(cfg, &err));
    std::vector<double> mixed(2048 * 2);
    const size_t got = eng.readMixedFrames(mixed.data(), 2048);
    CHECK(got == 2048);
    double rms = 0.0;
    for (double v : mixed) rms += v * v;
    CHECK(std::sqrt(rms / mixed.size()) > 0.1);

    // Export non-destructively to new FLAC (disable solo, mix both lanes)
    cfg.lanes[0].solo = false;
    cfg.lanes[1].offsetMs = 50.0;
    std::atomic<bool> cancel{false};
    CHECK(eng.configure(cfg, &err));
    CHECK_MSG(eng.exportMixToFile(expFlac, true, nullptr, cancel, &err), err);
    CHECK(std::filesystem::exists(expFlac));
    CHECK(std::filesystem::file_size(expFlac) > 1024);
    CHECK(std::filesystem::file_size(srcA) == szABefore); // Original strictly untouched!

    // SQLite remix_presets & track_analysis round-trip
    LibraryDatabase db;
    CHECK(db.open(":memory:"));
    CHECK(db.saveTrackAnalysis({"k1", 124.0, 21, 0.92}));
    TrackAnalysisRecord an;
    CHECK(db.loadTrackAnalysis("k1", an));
    CHECK(std::abs(an.bpm - 124.0) < 0.01 && an.musicalKey == 21);
    CHECK(db.saveRemixPreset("Night Mashup", "{\"masterBpm\":124}"));
    const auto presets = db.loadRemixPresets();
    CHECK(presets.size() == 1 && presets[0].name == "Night Mashup");
    CHECK(db.deleteRemixPreset("Night Mashup"));
    CHECK(db.loadRemixPresets().empty());

    std::filesystem::remove_all(tmpDir);
    std::cout << "  PASS\n";
}

void testStemCacheAndEviction() {
    std::cout << "[TEST] StemCacheAndEviction\n";
    const std::string cacheDir = "/tmp/harmonious_stem_cache_test";
    std::filesystem::remove_all(cacheDir);
    std::filesystem::create_directories(cacheDir + "/old_song");
    std::filesystem::create_directories(cacheDir + "/new_song");

    auto writeBytes = [](const std::string& p, size_t n) {
        std::ofstream f(p, std::ios::binary);
        std::vector<char> b(n, 0x42);
        f.write(b.data(), static_cast<std::streamsize>(b.size()));
    };
    writeBytes(cacheDir + "/old_song/vocals.flac", 40000);
    // Ensure newer mtime on new_song
    std::filesystem::last_write_time(cacheDir + "/old_song",
        std::filesystem::file_time_type::clock::now() - std::chrono::hours(2));
    writeBytes(cacheDir + "/new_song/vocals.flac", 40000);

    CHECK(StemSeparator::cacheSizeBytes(cacheDir) == 80000);
    const int64_t after = StemSeparator::enforceCacheLimit(cacheDir, 50000);
    CHECK(after <= 50000);
    CHECK(!std::filesystem::exists(cacheDir + "/old_song"));
    CHECK(std::filesystem::exists(cacheDir + "/new_song"));
    CHECK(StemSeparator::clearCache(cacheDir));
    CHECK(StemSeparator::cacheSizeBytes(cacheDir) == 0);
    std::cout << "  PASS\n";
}

void testStemSeparatorMathAndGpuDetect() {
    std::cout << "[TEST] StemSeparatorMathAndGpuDetect\n";
    constexpr size_t kFrames = 44100; // 1.0 s (multiple chunks with small segLen)
    constexpr size_t kSegLen = 12000;
    std::vector<double> stereo(kFrames * 2, 0.0);
    for (size_t i = 0; i < kFrames; ++i) {
        const double t = static_cast<double>(i) / 44100.0;
        const double amp = 0.063; // ~ -24 dBFS quiet master
        stereo[i * 2 + 0] = 0.03 + amp * std::sin(2.0 * kPi * 220.0 * t);
        stereo[i * 2 + 1] = -0.01 + amp * std::cos(2.0 * kPi * 330.0 * t);
    }

    auto verifyIdentity = [&](size_t numStems, int shifts) {
        SeparationOptions opts;
        opts.shifts = shifts;
        opts.overlap = 0.25;
        opts.transitionPower = 1.0;
        std::array<std::vector<double>, 4> out;
        std::atomic<bool> cancel{false};
        std::string err;
        const double share = 1.0 / static_cast<double>(numStems);
        const bool ok = StemSeparator::runNormalizedOverlapAdd(
            stereo, kSegLen, numStems, opts,
            [share](const float* inPlanar, size_t segLen, float* outPlanar, size_t stems, size_t, size_t) -> bool {
                for (size_t s = 0; s < stems; ++s) {
                    for (size_t k = 0; k < 2 * segLen; ++k) {
                        outPlanar[s * 2 * segLen + k] = static_cast<float>(inPlanar[k] * share);
                    }
                }
                return true;
            },
            out, cancel, &err);
        CHECK_MSG(ok, err);
        double maxErr = 0.0;
        for (size_t k = 0; k < kFrames * 2; ++k) {
            const double sum = out[0][k] + out[1][k] + out[2][k] + out[3][k];
            const double e = std::abs(sum - stereo[k]);
            if (e > maxErr) maxErr = e;
        }
        CHECK_MSG(maxErr < 1e-5, "numStems=" + std::to_string(numStems) + " shifts=" + std::to_string(shifts)
                                  + " maxErr=" + std::to_string(maxErr));
        // Explicitly verify exact boundary samples (no zeroed edge attenuation)
        const double errStart = std::abs((out[0][0] + out[1][0] + out[2][0] + out[3][0]) - stereo[0]);
        const size_t last = kFrames * 2 - 1;
        const double errEnd = std::abs((out[0][last] + out[1][last] + out[2][last] + out[3][last]) - stereo[last]);
        CHECK(errStart < 1e-5 && errEnd < 1e-5);
    };

    verifyIdentity(4, 0);
    verifyIdentity(4, 1);
    verifyIdentity(6, 1);

    const GpuInfo gpu = StemSeparator::detectDiscreteGpu();
    if (gpu.available) {
        CHECK(!gpu.vendor.empty() && !gpu.name.empty());
    }
    CHECK(!StemSeparator::activeExecutionProvider().empty());
    StemSeparator::releaseSessionCache();
    std::cout << "  PASS\n";
}

void testCalibrationMathAndKWeighting() {
    std::cout << "[TEST] CalibrationMathAndKWeighting\n";
    CHECK(CalibrationMath::kWeightingPower(1800.0) > CalibrationMath::kWeightingPower(55.0));

    ParametricEqConfig eqMid;
    eqMid.enabled = true;
    eqMid.bands.push_back({true, FilterType::Peaking, 1800.0, 4.0, 1.2, EqChannel::Stereo});

    ParametricEqConfig eqSub;
    eqSub.enabled = true;
    eqSub.bands.push_back({true, FilterType::LowShelf, 55.0, 4.0, 0.7, EqChannel::Stereo});

    const double luMid = CalibrationMath::computeKWeightedLoudnessDeltaDb(eqMid, 48000);
    const double luSub = CalibrationMath::computeKWeightedLoudnessDeltaDb(eqSub, 48000);
    CHECK_MSG(luMid > luSub, "luMid=" + std::to_string(luMid) + " luSub=" + std::to_string(luSub));

    const CalibrationMetrics m = CalibrationMath::analyzeCurve(eqMid, 0.5, 48000);
    CHECK(m.peakBoostDb > 3.8);
    CHECK(m.safePreampDb <= -(m.peakBoostDb + 0.45));

    const auto targets = CalibrationMath::targetCurves();
    CHECK(targets.size() == 5);
    CHECK(targets[0].id == "flat");

    // Verify APO export & parse round-trip
    ParametricEqConfig profile;
    profile.enabled = true;
    profile.preampDb = m.safePreampDb;
    profile.bands = eqMid.bands;
    const std::string apoText = AutoEqParser::exportText(profile, "Harmonious Calibration Test");
    ParametricEqConfig parsed;
    CHECK(AutoEqParser::parseText(apoText, parsed));
    CHECK(parsed.bands.size() == 1);
    CHECK(std::abs(parsed.bands[0].gainDb - 4.0) < 0.05);
    CHECK(std::abs(parsed.preampDb - m.safePreampDb) < 0.1);
    std::cout << "  PASS\n";
}

extern "C" size_t harmonious_pw_ring_align_chunk(size_t availBytes, size_t remainBytes, size_t frameBytes);

void testChannelMatrixUpmixAndBs775Downmix() {
    std::cout << "[TEST] ChannelMatrixUpmixAndBs775Downmix\n";
    // 1. Mono -> Stereo dual-mono upmix without heap corruption or level loss
    {
        StreamFormat src{48000, 1, 24, SampleFormat::S24LE, "wav", 0, false};
        StreamFormat dst{48000, 2, 32, SampleFormat::Float32, "PipeWire", 0, false};
        DspPipeline pipe;
        DspConfig cfg;
        cfg.bitPerfectMode = false;
        cfg.dynamics.limiterEnabled = false;
        pipe.configure(cfg, src, dst);
        std::vector<double> mono(512, 0.25);
        std::vector<uint8_t> outBytes;
        const size_t n = pipe.process(mono.data(), 512, outBytes);
        CHECK(n == 512);
        CHECK(outBytes.size() == 512 * 2 * sizeof(float));
        const auto* f = reinterpret_cast<const float*>(outBytes.data());
        for (size_t i = 0; i < 512; ++i) {
            CHECK(std::abs(f[i * 2 + 0] - 0.25f) < 1e-4f);
            CHECK(std::abs(f[i * 2 + 1] - 0.25f) < 1e-4f);
        }
    }
    // 2. 5.1 -> Stereo ITU-R BS.775-3 downmix (Center at -3 dB = 0.7071 to both L/R)
    {
        StreamFormat src{48000, 6, 32, SampleFormat::Float32, "flac", 0, false};
        StreamFormat dst{48000, 2, 32, SampleFormat::Float32, "PipeWire", 0, false};
        DspPipeline pipe;
        DspConfig cfg;
        cfg.bitPerfectMode = false;
        cfg.dynamics.limiterEnabled = false;
        pipe.configure(cfg, src, dst);
        std::vector<double> ch6(256 * 6, 0.0);
        for (size_t i = 0; i < 256; ++i) ch6[i * 6 + 2] = 0.5; // Center channel only
        std::vector<uint8_t> outBytes;
        const size_t n = pipe.process(ch6.data(), 256, outBytes);
        CHECK(n == 256);
        CHECK(outBytes.size() == 256 * 2 * sizeof(float));
        const auto* f = reinterpret_cast<const float*>(outBytes.data());
        constexpr double kSq = 0.7071067811865475;
        constexpr double kNorm = 1.0 / (1.0 + kSq + kSq);
        const double expected = (0.5 * kSq) * kNorm;
        CHECK_MSG(std::abs(f[100 * 2 + 0] - expected) < 0.001, "L=" + std::to_string(f[100 * 2 + 0]));
        CHECK_MSG(std::abs(f[100 * 2 + 1] - expected) < 0.001, "R=" + std::to_string(f[100 * 2 + 1]));
    }
    std::cout << "  PASS\n";
}

void testSamplePackingS24LeAndMsbitsDither() {
    std::cout << "[TEST] SamplePackingS24LeAndMsbitsDither\n";
    // 1. S24LE top byte (bits 24..31) must be strictly 0x00 even for negative samples!
    std::vector<double> samples = {-0.99, -0.5, -1e-5, 0.0, 0.5, 0.99};
    std::vector<uint32_t> packed(samples.size(), 0xFFFFFFFFu);
    packing::packDoubleToBuffer(samples.data(), packed.data(), samples.size(), SampleFormat::S24LE);
    for (size_t i = 0; i < packed.size(); ++i) {
        CHECK_MSG((packed[i] & 0xFF000000u) == 0u, "top byte dirty at i=" + std::to_string(i));
    }
    std::vector<double> unpacked(samples.size(), 0.0);
    packing::unpackBufferToDouble(packed.data(), unpacked.data(), samples.size(), SampleFormat::S24LE);
    for (size_t i = 0; i < samples.size(); ++i) {
        CHECK(std::abs(unpacked[i] - samples[i]) < 1e-6);
    }

    // 2. Dither64 respects significantBits=24 on S32LE (24-in-32 leaves bottom 8 bits zero)
    Dither64 d;
    d.seed(42);
    DitherConfig dcfg;
    dcfg.mode = DitherMode::TPDF;
    d.configure(dcfg, SampleFormat::S32LE, 48000, 2, 24);
    CHECK(d.effectiveBits() == 24);
    std::vector<double> zeros(256 * 2, 0.0);
    std::vector<int32_t> out32(256 * 2, 0);
    d.processAndPack(zeros.data(), out32.data(), 256, false);
    for (int32_t v : out32) {
        CHECK((static_cast<uint32_t>(v) & 0xFFu) == 0u);
    }

    // 3. Dither64 S24LE top byte strictly zeroed
    d.configure(dcfg, SampleFormat::S24LE, 48000, 2, 24);
    std::vector<uint32_t> out24(256 * 2, 0xFFFFFFFFu);
    std::vector<double> negs(256 * 2, -0.5);
    d.processAndPack(negs.data(), out24.data(), 256, false);
    for (uint32_t v : out24) {
        CHECK((v & 0xFF000000u) == 0u);
    }
    std::cout << "  PASS\n";
}

void testPipeWireRingFrameAlignment() {
    std::cout << "[TEST] PipeWireRingFrameAlignment\n";
    // S24_3LE stereo = 6 bytes per frame
    CHECK(harmonious_pw_ring_align_chunk(100, 200, 6) == 96);
    CHECK(harmonious_pw_ring_align_chunk(5, 60, 6) == 0);   // < 1 frame must not tear!
    CHECK(harmonious_pw_ring_align_chunk(60, 17, 6) == 12);
    // 5.1 Float32 = 24 bytes per frame
    CHECK(harmonious_pw_ring_align_chunk(50, 100, 24) == 48);
    CHECK(harmonious_pw_ring_align_chunk(23, 100, 24) == 0);
    // Edge case: frameBytes == 0
    CHECK(harmonious_pw_ring_align_chunk(50, 100, 0) == 0);
    std::cout << "  PASS\n";
}

void testGaplessDualDeckCrossfadeAndCuePreRoll() {
    std::cout << "[TEST] GaplessDualDeckCrossfadeAndCuePreRoll\n";
    const fs::path tmpDir = "/tmp/harmonious_test_xfade";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const std::string f1 = (tmpDir / "xf1.flac").string();
    const std::string f2 = (tmpDir / "xf2.flac").string();
    CHECK(std::system(("ffmpeg -y -loglevel error -f lavfi -i \"sine=frequency=440:duration=0.8:sample_rate=44100\" -ac 2 -sample_fmt s16 \"" + f1 + "\"").c_str()) == 0);
    CHECK(std::system(("ffmpeg -y -loglevel error -f lavfi -i \"sine=frequency=660:duration=0.8:sample_rate=44100\" -ac 2 -sample_fmt s16 \"" + f2 + "\"").c_str()) == 0);

    PlaybackEngine eng;
    DspConfig cfg;
    cfg.bitPerfectMode = false;
    cfg.crossfadeSec = 0.25;
    eng.setDspConfig(cfg);
    eng.setCustomOutput(std::make_unique<NullOutput>(false), "null-xfade");

    std::atomic<int> started{0};
    std::atomic<bool> queued{false};
    std::atomic<bool> ended{false};
    eng.onTrackStarted = [&](const std::string&) { started.fetch_add(1); };
    eng.onNeedNextTrack = [&]() {
        bool exp = false;
        if (queued.compare_exchange_strong(exp, true)) {
            eng.queueNextGapless(f2);
        }
    };
    eng.onTrackEnded = [&]() { ended.store(true); };

    CHECK(eng.playFile(f1));
    for (int i = 0; i < 200 && !ended.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    eng.stop();
    CHECK_MSG(started.load() == 2, "started=" + std::to_string(started.load()));
    // Overlapping 0.25 s crossfade produces fewer frames than pure sequential sum (1.6 s * 44100 = 70560)
    const uint64_t outFrames = eng.totalOutputFrames();
    CHECK_MSG(outFrames > 40000 && outFrames < 68000, "outFrames=" + std::to_string(outFrames));

    // CUE segment PTS-accurate seek test
    AudioDecoder dec;
    CHECK(dec.open(f1, nullptr, 0.20, 0.70));
    CHECK(dec.seekSeconds(0.15)); // relative to segment start -> absolute ~0.35 s
    CHECK_MSG(std::abs(dec.currentSeconds() - 0.15) < 0.08, "pos=" + std::to_string(dec.currentSeconds()));

    fs::remove_all(tmpDir, ec);
    std::cout << "  PASS\n";
}

void testConvolverFullIrNormAndClearIr() {
    std::cout << "[TEST] ConvolverFullIrNormAndClearIr\n";
    Convolver64 conv;
    std::vector<double> ir(8192, 0.0);
    // Impulse peak placed past the first 2048 samples to prove full-IR normalization scans entire buffer
    ir[4096] = 4.0;
    CHECK(conv.loadIrSamples(ir.data(), ir.size(), 1, 48000, 48000, true, "late-peak"));
    ConvolverConfig cfg;
    cfg.enabled = true;
    cfg.wetPercent = 100.0;
    cfg.irPath = ""; // Must NOT wipe in-memory IR from loadIrSamples()
    conv.configure(cfg, 48000);
    CHECK(conv.isActive());

    // Process unit impulse; normalized output peak must stay <= 1.01
    const size_t total = 16384;
    std::vector<double> buf(total * 2, 0.0);
    buf[0] = 1.0; buf[1] = 1.0;
    conv.process(buf.data(), total, 2);
    double maxAbs = 0.0;
    for (double v : buf) maxAbs = std::max(maxAbs, std::abs(v));
    CHECK_MSG(maxAbs > 0.2 && maxAbs <= 1.05, "maxAbs=" + std::to_string(maxAbs));

    // Explicitly calling clearIr() disables active convolver cleanly
    conv.clearIr();
    CHECK(!conv.isActive());
    CHECK(conv.info().taps == 0);
    std::cout << "  PASS\n";
}

void testCalibrationClickFreeSwitchingAndNoDoubleHarman() {
    std::cout << "[TEST] CalibrationClickFreeSwitchingAndNoDoubleHarman\n";
    // 1. Verify expanded 65+ AutoEQ preset catalog
    const auto presets = AutoEqParser::builtinPresets();
    CHECK_MSG(presets.size() >= 65, "presets.size()=" + std::to_string(presets.size()));

    // 2. Verify L/R APO channel tag parsing & per-channel composite magnitude evaluation
    const std::string lrApo =
        "Preamp: -3.0 dB\n"
        "Channel: L\n"
        "Filter 1: ON PK Fc 1000 Hz Gain 4.0 dB Q 1.0\n"
        "Channel: R\n"
        "Filter 2: ON PK Fc 1000 Hz Gain -4.0 dB Q 1.0\n";
    ParametricEqConfig parsed;
    CHECK(AutoEqParser::parseText(lrApo, parsed));
    CHECK(parsed.bands.size() == 2);
    ParametricEq eq;
    eq.configure(parsed, 48000, 2);
    CHECK(eq.hasDistinctChannelBands());
    const double magL = eq.compositeMagnitudeDbForChannel(1000.0, 48000, 0);
    const double magR = eq.compositeMagnitudeDbForChannel(1000.0, 48000, 1);
    CHECK_MSG(magL > 3.5 && magR < -3.5, "magL=" + std::to_string(magL) + " magR=" + std::to_string(magR));

    // 3. Verify click-free coefficient slew when jumping +6 dB mid-stream
    ParametricEqConfig jumpA, jumpB;
    jumpA.enabled = true;
    jumpA.bands.push_back({true, FilterType::Peaking, 1000.0, 0.0, 1.0, EqChannel::Stereo});
    jumpB.enabled = true;
    jumpB.bands.push_back({true, FilterType::Peaking, 1000.0, 6.0, 1.0, EqChannel::Stereo});
    eq.configure(jumpA, 48000, 2);
    std::vector<double> sig(2048 * 2);
    for (size_t i = 0; i < 2048; ++i) {
        double v = 0.25 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 48000.0);
        sig[i * 2] = v; sig[i * 2 + 1] = v;
    }
    eq.process(sig.data(), 1024);
    const double lastBefore = sig[1023 * 2];
    eq.configure(jumpB, 48000, 2); // Hot switch without reset()
    eq.process(sig.data() + 1024 * 2, 1024);
    const double firstAfter = sig[1024 * 2];
    CHECK_MSG(std::abs(firstAfter - lastBefore) < 0.08, "step jump=" + std::to_string(std::abs(firstAfter - lastBefore)));
    std::cout << "  PASS\n";
}

void testRemixSubBpmDownbeatAndStretchedSeek() {
    std::cout << "[TEST] RemixSubBpmDownbeatAndStretchedSeek\n";
    // 1. Sub-BPM refinement + firstBeatSec downbeat detection on 123.5 BPM pulse train
    constexpr uint32_t kRate = 22050;
    const double targetBpm = 123.5;
    const double period = 60.0 / targetBpm;
    const double firstOffset = 0.14;
    std::vector<double> pulse(kRate * 12, 0.0);
    for (double bt = firstOffset; bt < 11.8; bt += period) {
        const size_t start = static_cast<size_t>(bt * kRate);
        for (size_t k = 0; k < static_cast<size_t>(0.05 * kRate) && start + k < pulse.size(); ++k) {
            const double lt = static_cast<double>(k) / kRate;
            pulse[start + k] = 0.9 * std::exp(-lt * 65.0) * std::sin(2.0 * kPi * 110.0 * lt);
        }
    }
    const auto an = BpmKeyAnalyzer::analyzeMono(pulse.data(), pulse.size(), kRate);
    CHECK_MSG(std::abs(an.bpm - targetBpm) <= 1.2, "bpm=" + std::to_string(an.bpm));
    CHECK_MSG(an.firstBeatSec >= 0.0 && an.firstBeatSec < period,
              "firstBeatSec=" + std::to_string(an.firstBeatSec));

    // Relative Camelot equivalence: C Major (0, 8B) vs A Minor (21, 8A) -> 0 semitones
    CHECK_MSG(BpmKeyAnalyzer::semitonesBetween(0, 21) == 0,
              "C->Am=" + std::to_string(BpmKeyAnalyzer::semitonesBetween(0, 21)));

    // 2. RemixEngine tempo-scaled duration, seekSeconds & peak metering
    const std::string tmpDir = "/tmp/harmonious_remix_stretch_test";
    std::filesystem::remove_all(tmpDir);
    std::filesystem::create_directories(tmpDir);
    const std::string stemPath = tmpDir + "/lane0.flac";
    std::vector<double> tone(44100 * 2, 0.0); // 1.0 s at 44.1 kHz
    for (size_t i = 0; i < 44100; ++i) {
        double v = 0.5 * std::sin(2.0 * kPi * 440.0 * static_cast<double>(i) / 44100.0);
        tone[i * 2] = tone[i * 2 + 1] = v;
    }
    std::string err;
    CHECK(StemSeparator::writeFlacStereo24(stemPath, tone.data(), 44100, 44100, &err));

    RemixConfig rcfg;
    rcfg.autoSync = true;
    rcfg.masterBpm = 150.0; // 1.25x faster than 120 BPM -> duration ~0.8 s
    rcfg.lanes[0].stemPath = stemPath;
    rcfg.lanes[0].sourceBpm = 120.0;
    rcfg.lanes[0].sourceFirstBeatSec = 0.0;

    RemixEngine reng;
    CHECK(reng.configure(rcfg, &err));
    CHECK_MSG(reng.durationSeconds() > 0.7 && reng.durationSeconds() < 0.9,
              "dur=" + std::to_string(reng.durationSeconds()));
    reng.seekSeconds(0.4);
    std::vector<double> mix(1024 * 2, 0.0);
    float maxPeakDb = -96.0f;
    size_t totalGot = 0;
    for (int iter = 0; iter < 8; ++iter) {
        const size_t got = reng.readMixedFrames(mix.data(), 1024);
        totalGot += got;
        maxPeakDb = std::max(maxPeakDb, reng.lanePeakDb(0));
        if (got == 0) break;
    }
    CHECK(totalGot > 0);
    CHECK_MSG(maxPeakDb > -20.0f, "peakDb=" + std::to_string(maxPeakDb));
    std::filesystem::remove_all(tmpDir);
    std::cout << "  PASS\n";
}

void testOpusR128TagsAndQueueSqlitePersistence() {
    std::cout << "[TEST] OpusR128TagsAndQueueSqlitePersistence\n";
    // 1. SQLite unlimited queue persistence & first_beat_sec migration
    LibraryDatabase db;
    CHECK(db.open(":memory:"));
    std::vector<std::string> qKeys;
    for (int i = 0; i < 320; ++i) qKeys.push_back("/music/track_" + std::to_string(i) + ".flac");
    CHECK(db.saveQueueState(qKeys, 145, 73.25));
    std::vector<std::string> loadedKeys;
    int loadedIdx = -1;
    double loadedPos = 0.0;
    CHECK(db.loadQueueState(loadedKeys, loadedIdx, loadedPos));
    CHECK(loadedKeys.size() == 320); // Exceeds old 200-item JSON cap!
    CHECK(loadedKeys[145] == "/music/track_145.flac");
    CHECK(loadedIdx == 145);
    CHECK(std::abs(loadedPos - 73.25) < 0.001);

    // TrackAnalysisRecord firstBeatSec round-trip
    CHECK(db.saveTrackAnalysis({"beat_key", 123.5, 9, 0.88, 0.215}));
    TrackAnalysisRecord rec;
    CHECK(db.loadTrackAnalysis("beat_key", rec));
    CHECK(std::abs(rec.firstBeatSec - 0.215) < 0.001);

    // 2. Opus R128_TRACK_GAIN / R128_ALBUM_GAIN Q7.8 parsing (optional if libopus enabled in ffmpeg)
    const std::string opusPath = "/tmp/harmonious_r128_test.opus";
    std::remove(opusPath.c_str());
    const int rc = std::system(
        "ffmpeg -y -loglevel error -f lavfi -i \"sine=frequency=440:duration=0.4:sample_rate=48000\" "
        "-ac 2 -c:a libopus -metadata R128_TRACK_GAIN=-512 -metadata R128_ALBUM_GAIN=-256 "
        "/tmp/harmonious_r128_test.opus >/dev/null 2>&1");
    if (rc == 0) {
        TrackRecord tr;
        if (MetadataReader::readFile(opusPath, tr) && tr.hasRgTrack) {
            // Q7.8: -512/256 = -2.0 dB + 5.0 dB LUFS (-23 -> -18) reference shift = +3.0 dB
            CHECK_MSG(std::abs(tr.rgTrackGainDb - 3.0) < 0.05 || std::abs(tr.rgTrackGainDb - (-2.0)) < 0.05,
                      "rgTrack=" + std::to_string(tr.rgTrackGainDb));
        }
        std::remove(opusPath.c_str());
    }
    std::cout << "  PASS\n";
}

void testHarmonicCompatibilityScoring() {
    std::cout << "[TEST] HarmonicCompatibilityScoring\n";
    // Same key (C Major=0) & identical BPM -> Perfect Match
    const auto perf = AutoMixTransition::scoreCompatibility(122.0, 0, 122.0, 0);
    CHECK_MSG(perf.score >= 95.0 && perf.camelotSteps == 0 && perf.reason == "Perfect Match",
              "perf=" + std::to_string(perf.score) + " reason=" + perf.reason);

    // Relative Major/Minor (C Major=0 [8B], A Minor=21 [8A]) + half-time BPM (120 vs 60) -> harmonic & ratio=1.0
    const auto rel = AutoMixTransition::scoreCompatibility(120.0, 0, 60.0, 21);
    CHECK_MSG(rel.camelotSteps == 0 && std::abs(rel.normalizedBpmRatio - 1.0) < 0.01 && rel.score >= 95.0,
              "rel=" + std::to_string(rel.score) + " ratio=" + std::to_string(rel.normalizedBpmRatio));

    // Distant key (C Major=0 [8B], F# Major=6 [2B]) & far BPM -> lower score
    const auto clash = AutoMixTransition::scoreCompatibility(90.0, 0, 145.0, 6);
    CHECK_MSG(clash.score < 40.0 && clash.camelotSteps == 6,
              "clash=" + std::to_string(clash.score) + " steps=" + std::to_string(clash.camelotSteps));

    // Beat-grid transition start & entry offset bounds
    const double startA = AutoMixTransition::computeTransitionStartA(180.0, 0.25, 120.0, 10.0);
    CHECK(startA >= 63.0 && startA <= 178.0);
    const double entryB = AutoMixTransition::computeEntryOffsetB(180.0, 0.32, 120.0);
    CHECK(std::abs(entryB - 0.32) < 0.001);
    std::cout << "  PASS\n";
}

void testAutoMixTransitionStemAndFallbackModes() {
    std::cout << "[TEST] AutoMixTransitionStemAndFallbackModes\n";
    const fs::path tmpDir = "/tmp/harmonious_automix_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    // Track A = 44.1 kHz, Track B = 48 kHz (tests mismatched sample-rate mixing!)
    auto makeTone = [](const std::string& p, uint32_t rate, double freq, double dur) {
        std::vector<double> s(static_cast<size_t>(rate * dur) * 2);
        for (size_t i = 0; i < static_cast<size_t>(rate * dur); ++i) {
            const double v = 0.28 * std::sin(2.0 * kPi * freq * static_cast<double>(i) / rate);
            s[i * 2] = s[i * 2 + 1] = v;
        }
        return StemSeparator::writeFlacStereo24(p, s.data(), s.size() / 2, rate, nullptr);
    };

    const std::string aVoc = (tmpDir / "a_voc.flac").string();
    const std::string aDr  = (tmpDir / "a_dr.flac").string();
    const std::string aBs  = (tmpDir / "a_bs.flac").string();
    const std::string aOth = (tmpDir / "a_oth.flac").string();
    const std::string bVoc = (tmpDir / "b_voc.flac").string();
    const std::string bDr  = (tmpDir / "b_dr.flac").string();
    const std::string bBs  = (tmpDir / "b_bs.flac").string();
    const std::string bOth = (tmpDir / "b_oth.flac").string();
    CHECK(makeTone(aVoc, 44100, 440.0, 2.5));
    CHECK(makeTone(aDr,  44100, 120.0, 2.5));
    CHECK(makeTone(aBs,  44100, 80.0,  2.5));
    CHECK(makeTone(aOth, 44100, 660.0, 2.5));
    CHECK(makeTone(bVoc, 48000, 523.25, 2.5));
    CHECK(makeTone(bDr,  48000, 130.0,  2.5));
    CHECK(makeTone(bBs,  48000, 90.0,   2.5));
    CHECK(makeTone(bOth, 48000, 783.99, 2.5));

    // Test all 4 styles in Stem mode
    for (AutoMixStyle st : {AutoMixStyle::VocalOverInst, AutoMixStyle::BassSwap,
                            AutoMixStyle::SmoothBlend, AutoMixStyle::BeatFade}) {
        AutoMixSpec spec;
        spec.enabled = true;
        spec.style = st;
        spec.durationSec = 2.0;
        spec.bpmA = 120.0; spec.bpmB = 120.0;
        spec.stemsA = {aVoc, aDr, aBs, aOth};
        spec.stemsB = {bVoc, bDr, bBs, bOth};
        AutoMixTransition tr;
        CHECK(tr.begin(spec, 44100, 2, aVoc, 0.0, 0.0, 0.0, bVoc, 0.0, 0.0));
        if (st != AutoMixStyle::BeatFade) CHECK(tr.isStemMode());
        else CHECK(!tr.isStemMode());

        std::vector<double> out(1024 * 2);
        double prog = 0.0, maxAbs = 0.0;
        size_t total = 0;
        while (prog < 1.0) {
            const size_t n = tr.process(out.data(), 1024, prog);
            if (n == 0) break;
            total += n;
            for (size_t i = 0; i < n * 2; ++i) {
                CHECK(std::isfinite(out[i]));
                maxAbs = std::max(maxAbs, std::abs(out[i]));
            }
        }
        CHECK_MSG(total >= 80000, "total=" + std::to_string(total));
        CHECK_MSG(maxAbs > 0.1 && maxAbs <= 1.001, "maxAbs=" + std::to_string(maxAbs));
        CHECK_MSG(tr.consumedBSeconds() > 1.8 && tr.consumedBSeconds() < 2.2,
                  "consumedB=" + std::to_string(tr.consumedBSeconds()));
    }

    // Pure DSP fallback mode (no stems, Linkwitz-Riley 250 Hz bass swap)
    {
        AutoMixSpec spec;
        spec.enabled = true;
        spec.style = AutoMixStyle::BassSwap;
        spec.durationSec = 2.0;
        AutoMixTransition tr;
        CHECK(tr.begin(spec, 44100, 2, aBs, 0.0, 0.0, 0.0, bOth, 0.0, 0.0));
        CHECK(!tr.isStemMode());
        std::vector<double> out(1024 * 2);
        double prog = 0.0;
        const size_t n = tr.process(out.data(), 1024, prog);
        CHECK(n == 1024 && prog > 0.0 && prog < 0.05);
    }

    fs::remove_all(tmpDir, ec);
    std::cout << "  PASS\n";
}

void testAutoMixPlaybackEngineIntegration() {
    std::cout << "[TEST] AutoMixPlaybackEngineIntegration\n";
    const fs::path tmpDir = "/tmp/harmonious_automix_eng_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const std::string f1 = (tmpDir / "am1.flac").string();
    const std::string f2 = (tmpDir / "am2.flac").string();
    CHECK(std::system(("ffmpeg -y -loglevel error -f lavfi -i \"sine=frequency=440:duration=2.8:sample_rate=44100\" -ac 2 -sample_fmt s16 \"" + f1 + "\"").c_str()) == 0);
    CHECK(std::system(("ffmpeg -y -loglevel error -f lavfi -i \"sine=frequency=660:duration=2.8:sample_rate=44100\" -ac 2 -sample_fmt s16 \"" + f2 + "\"").c_str()) == 0);

    PlaybackEngine eng;
    DspConfig cfg;
    cfg.bitPerfectMode = false;
    eng.setDspConfig(cfg);
    eng.setCustomOutput(std::make_unique<NullOutput>(false), "null-automix");

    std::atomic<int> started{0};
    std::atomic<bool> sawActive{false};
    std::atomic<bool> ended{false};
    eng.onTrackStarted = [&](const std::string&) { started.fetch_add(1); };
    eng.onTrackEnded = [&]() { ended.store(true); };

    CHECK(eng.playFile(f1));
    AutoMixSpec spec;
    spec.enabled = true;
    spec.style = AutoMixStyle::BassSwap;
    spec.durationSec = 2.0;
    spec.transitionStartA = 0.8;
    spec.entryOffsetB = 0.0;
    CHECK(eng.queueNextAutoMix(f2, {}, 0.0, 0.0, spec));

    for (int i = 0; i < 6000 && !ended.load(); ++i) {
        if (eng.stateSnapshot().autoMixActive) sawActive.store(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    eng.stop();
    CHECK_MSG(started.load() == 2, "started=" + std::to_string(started.load()));
    CHECK_MSG(sawActive.load(), "Expected autoMixActive during transition");
    // 0.8s (A) + 2.0s (overlap) + 0.8s (remaining B) = ~3.6s * 44100 = ~158760 frames (less than 5.6s sum!)
    const uint64_t frames = eng.totalOutputFrames();
    CHECK_MSG(frames > 110000 && frames < 210000, "frames=" + std::to_string(frames));

    fs::remove_all(tmpDir, ec);
    std::cout << "  PASS\n";
}

void testStemSeparatorSegmentWindow() {
    std::cout << "[TEST] StemSeparatorSegmentWindow\n";
    StemSet out;
    std::atomic<bool> cancel{false};
    std::string err;
    // Reject invalid parameters cleanly without touching filesystem
    CHECK(!StemSeparator::separateSegment("", 0.0, 10.0, "/nonexistent", "/tmp/x", {}, out, cancel, &err));
    CHECK(!StemSeparator::separateSegment("/tmp/a.flac", -1.0, 10.0, "/nonexistent", "/tmp/x", {}, out, cancel, &err));
    CHECK(!StemSeparator::separateSegment("/tmp/a.flac", 0.0, 0.2, "/nonexistent", "/tmp/x", {}, out, cancel, &err));

    // Reuse already-complete cached segment directory immediately (zero ONNX module needed!)
    const fs::path segDir = "/tmp/harmonious_seg_reuse_test";
    std::error_code ec;
    fs::remove_all(segDir, ec);
    fs::create_directories(segDir, ec);
    for (const char* nm : {"vocals.flac", "drums.flac", "bass.flac", "other.flac"}) {
        std::ofstream(segDir / nm, std::ios::binary) << "stub";
    }
    CHECK(StemSeparator::separateSegment("/tmp/unused.flac", 0.0, 10.0, "/nonexistent", segDir.string(), {}, out, cancel, &err));
    CHECK(out.complete());
    fs::remove_all(segDir, ec);
    std::cout << "  PASS\n";
}

void testRemixDefaultIndividualSpeeds() {
    std::cout << "[TEST] RemixDefaultIndividualSpeeds\n";
    // Default RemixConfig MUST leave autoSync OFF so each track plays at its natural speed & pitch.
    RemixConfig defCfg;
    CHECK(!defCfg.autoSync);

    const fs::path tmpDir = "/tmp/harmonious_indiv_speed_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    constexpr uint32_t kRate = 44100;
    constexpr size_t kFrames = kRate / 2; // 0.5 s
    std::vector<double> toneA(kFrames * 2, 0.0);
    std::vector<double> toneB(kFrames * 2, 0.0);
    for (size_t i = 0; i < kFrames; ++i) {
        const double t = static_cast<double>(i) / kRate;
        const double sA = 0.35 * std::sin(2.0 * kPi * 440.0 * t);
        const double sB = 0.35 * std::sin(2.0 * kPi * 554.37 * t);
        toneA[i * 2] = toneA[i * 2 + 1] = sA;
        toneB[i * 2] = toneB[i * 2 + 1] = sB;
    }
    const std::string pA = (tmpDir / "a_100bpm.flac").string();
    const std::string pB = (tmpDir / "b_140bpm.flac").string();
    std::string err;
    CHECK(StemSeparator::writeFlacStereo24(pA, toneA.data(), kFrames, kRate, &err));
    CHECK(StemSeparator::writeFlacStereo24(pB, toneB.data(), kFrames, kRate, &err));

    RemixConfig cfg;
    cfg.masterBpm = 128.0; // Must be ignored when autoSync == false
    cfg.lanes[0].stemPath = pA;
    cfg.lanes[0].sourceBpm = 100.0;
    cfg.lanes[1].stemPath = pB;
    cfg.lanes[1].sourceBpm = 140.0;
    CHECK(!cfg.autoSync);
    CHECK(std::abs(cfg.lanes[0].manualTempoRatio - 1.0) < 1e-9);
    CHECK(std::abs(cfg.lanes[1].manualTempoRatio - 1.0) < 1e-9);

    RemixEngine eng;
    CHECK_MSG(eng.configure(cfg, &err), err);
    // Duration must remain ~0.5 s (NOT stretched to 128 BPM -> 0.39s or 0.55s!)
    CHECK_MSG(std::abs(eng.durationSeconds() - 0.5) < 0.04,
              "dur=" + std::to_string(eng.durationSeconds()));

    std::vector<double> mix(1024 * 2, 0.0);
    CHECK(eng.readMixedFrames(mix.data(), 1024) == 1024);

    fs::remove_all(tmpDir, ec);
    std::cout << "  PASS\n";
}

void testStemSeparatorGpuDiagnostics() {
    std::cout << "[TEST] StemSeparatorGpuDiagnostics\n";
    CHECK(!StemSeparator::moduleHasCudaEp("/nonexistent/harmonious_remix_module"));
    // Verify lastGpuFallbackReason() is callable and returns a valid std::string without crashing.
    const std::string reason = StemSeparator::lastGpuFallbackReason();
    CHECK(reason.size() < 4096);
    std::cout << "  PASS\n";
}

int main() {
    std::cout << "=== Harmonious Engine Test Suite ===\n";
    testSpscRingBuffer();
    testBitPerfectRoundTrip();
    testParametricEq64();
    testSoxrResampler64();
    testCrossfeed64();
    testDynamics64();
    testDither64();
    testDecoderGaplessEbuR128AndLibrary();
    testConvolver64();
    testTimePitch64();
    testCueSheetAndSegmentPlayback();
    testLyricsParser();
    testWaveformDrTagWriteAndOfflineGuard();
    testPerChannelAndGraphicEq();
    testAmbiophonicsAndChannelDelay();
    testAdaptiveLoudnessAndAgc();
    testDsdModulatorAndDoP();
    testAbLoopSkipSilenceAndBookmarks();
    testDsdPipeWireSafetyGuard();
    testDacProfilesAndLibraryDeleteAndArtwork();
    testLibraryRefreshIncrementalAndPruning();
    testBpmKeyAnalyzer();
    testRemixEngineMixAndExportAndPresets();
    testStemCacheAndEviction();
    testStemSeparatorMathAndGpuDetect();
    testCalibrationMathAndKWeighting();
    testChannelMatrixUpmixAndBs775Downmix();
    testSamplePackingS24LeAndMsbitsDither();
    testPipeWireRingFrameAlignment();
    testGaplessDualDeckCrossfadeAndCuePreRoll();
    testConvolverFullIrNormAndClearIr();
    testCalibrationClickFreeSwitchingAndNoDoubleHarman();
    testRemixSubBpmDownbeatAndStretchedSeek();
    testOpusR128TagsAndQueueSqlitePersistence();
    testHarmonicCompatibilityScoring();
    testAutoMixTransitionStemAndFallbackModes();
    testAutoMixPlaybackEngineIntegration();
    testStemSeparatorSegmentWindow();
    testRemixDefaultIndividualSpeeds();
    testStemSeparatorGpuDiagnostics();

    if (g_failed == 0) {
        std::cout << "\nALL TESTS PASSED.\n";
        return 0;
    }
    std::cerr << "\n" << g_failed << " CHECK(S) FAILED.\n";
    return 1;
}
