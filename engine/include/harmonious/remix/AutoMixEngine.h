#pragma once

#include "harmonious/decode/AudioDecoder.h"
#include "harmonious/dsp/Biquad64.h"
#include "harmonious/dsp/SoxrResampler64.h"
#include "harmonious/dsp/TimePitch64.h"
#include "harmonious/remix/StemSeparator.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace harmonious {

enum class AutoMixStyle {
    VocalOverInst = 0, // Outgoing vocals fade first while inst continues; incoming inst enters before vocals
    BassSwap = 1,      // Clean midpoint drums/bass swap so low-end never muddies
    SmoothBlend = 2,   // Staggered equal-power cosine/sine S-curves across all 4 stems
    BeatFade = 3       // Unified beat-matched equal-power fade (DSP bass-swap when no stems)
};

struct AutoMixSpec {
    bool enabled = false;
    AutoMixStyle style = AutoMixStyle::VocalOverInst;
    double durationSec = 10.0;
    double bpmA = 0.0;
    double bpmB = 0.0;
    double firstBeatA = 0.0;
    double firstBeatB = 0.0;
    int keyA = -1;
    int keyB = -1;
    bool keyMatch = true;
    double transitionStartA = -1.0; // -1 => auto (durA - durationSec)
    double entryOffsetB = 0.0;      // Beat-1 offset in Track B
    StemSet stemsA;
    StemSet stemsB;
    bool stemsAAreSegments = false;
    bool stemsBAreSegments = false;
    double segAStartSec = 0.0;
    double segBStartSec = 0.0;
};

struct HarmonicMatch {
    double score = 0.0;             // 0..100
    double normalizedBpmRatio = 1.0;// B tempo ratio to match A (including 0.5x/2.0x folding)
    int camelotSteps = 0;           // 0..6 circular distance on Camelot wheel
    int pitchSemitones = 0;         // Shortest semitone shift from B key -> A key
    std::string reason;             // "Perfect Match", "Harmonic", "Energy Boost", "BPM Match", "Free Mix"
};

// Pure offline DJ/Apple-Music-style stem & DSP auto-transition engine.
class AutoMixTransition {
public:
    AutoMixTransition() = default;
    ~AutoMixTransition() = default;

    AutoMixTransition(const AutoMixTransition&) = delete;
    AutoMixTransition& operator=(const AutoMixTransition&) = delete;

    static const char* styleName(AutoMixStyle style);
    static HarmonicMatch scoreCompatibility(double bpmA, int keyA, double bpmB, int keyB);
    static double computeTransitionStartA(double durA, double firstBeatA, double bpmA, double transSec);
    static double computeEntryOffsetB(double durB, double firstBeatB, double bpmB);

    bool begin(const AutoMixSpec& spec,
               uint32_t targetSampleRate,
               uint32_t targetChannels,
               const std::string& pathA,
               double startSecA,
               double endSecA,
               double curSecA,
               const std::string& pathB,
               double startSecB,
               double endSecB);

    void reset();
    bool isActive() const { return active_; }
    bool isStemMode() const { return stemMode_; }
    double progress01() const;
    double consumedBSeconds() const { return consumedBSourceSec_; }

    // Outputs up to maxFrames of interleaved double PCM at targetSampleRate/targetChannels.
    size_t process(double* outInterleaved, size_t maxFrames, double& outProgress01);

private:
    struct StreamDeck {
        AudioDecoder decoder;
        SoxrResampler64 resampler;
        TimePitch64 timePitch;
        std::vector<double> rawBuf;
        std::vector<double> stereoBuf;
        std::vector<double> rsOutBuf;
        std::vector<double> staging;
        size_t stagingOff = 0;
        double tempoRatio = 1.0;
        double pitchSt = 0.0;
        uint32_t targetRate = 48000;
        bool open(const std::string& path, double segStart, double segEnd, double seekSec,
                  uint32_t outRate, double tempo, double pitchSemitones);
        void close();
        size_t pullStereo(double* dstStereo, size_t maxFrames);
    };

    static double rampCosFadeOut(double t, double start, double end);
    static double rampSinFadeIn(double t, double start, double end);
    void computeStemGains(double t, std::array<double, 4>& gA, std::array<double, 4>& gB) const;

    bool active_ = false;
    bool stemMode_ = false;
    AutoMixStyle style_ = AutoMixStyle::VocalOverInst;
    uint32_t targetRate_ = 48000;
    uint32_t targetCh_ = 2;
    uint64_t totalFrames_ = 1;
    uint64_t framesDone_ = 0;
    double tempoB_ = 1.0;
    double consumedBSourceSec_ = 0.0;

    // Stem mode (0=vocals, 1=drums, 2=bass, 3=other)
    std::array<StreamDeck, 4> decksA_;
    std::array<StreamDeck, 4> decksB_;

    // Pure DSP fallback mode (2-deck stereo + 250 Hz Linkwitz-Riley bass swap)
    StreamDeck fullA_;
    StreamDeck fullB_;
    Biquad64 lpA1_, lpA2_, hpA1_, hpA2_;
    Biquad64 lpB1_, lpB2_, hpB1_, hpB2_;

    // Reusable scratch buffers
    std::vector<double> bufA_;
    std::vector<double> bufB_;
    std::vector<double> mixStereo_;
};

} // namespace harmonious
