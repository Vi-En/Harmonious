#include "harmonious/remix/AutoMixEngine.h"
#include "harmonious/remix/BpmKeyAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace harmonious {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kHalfPi = 1.57079632679489661923;

double softLimit(double x) {
    const double ax = std::abs(x);
    if (ax <= 0.92) return x;
    const double excess = (ax - 0.92) / 0.08;
    const double out = 0.92 + 0.08 * std::tanh(excess);
    return (x < 0.0) ? -out : out;
}

// Convert 0..11 Major, 12..23 Minor pitch class index to Camelot wheel number (1..12) + mode (0=B Major, 1=A Minor).
void keyToCamelot(int keyIdx, int& wheelNum, int& isMinor) {
    static constexpr int kMajorWheel[12] = {8, 3, 10, 5, 12, 7, 2, 9, 4, 11, 6, 1};
    static constexpr int kMinorWheel[12] = {5, 12, 7, 2, 9, 4, 11, 6, 1, 8, 3, 10};
    if (keyIdx < 0 || keyIdx >= 24) {
        wheelNum = -1;
        isMinor = 0;
        return;
    }
    if (keyIdx < 12) {
        wheelNum = kMajorWheel[keyIdx];
        isMinor = 0;
    } else {
        wheelNum = kMinorWheel[keyIdx - 12];
        isMinor = 1;
    }
}

double normalizeBpmRatio(double bpmA, double bpmB) {
    if (bpmA < 40.0 || bpmB < 40.0) return 1.0;
    double bestRatio = bpmA / bpmB;
    double bestErr = std::abs(bestRatio - 1.0);
    for (double mult : {0.5, 2.0}) {
        const double r = bpmA / (bpmB * mult);
        const double e = std::abs(r - 1.0);
        if (e < bestErr) {
            bestErr = e;
            bestRatio = r;
        }
    }
    return bestRatio;
}
} // namespace

const char* AutoMixTransition::styleName(AutoMixStyle style) {
    switch (style) {
    case AutoMixStyle::VocalOverInst: return "Vocal → Inst";
    case AutoMixStyle::BassSwap:      return "Bass Swap";
    case AutoMixStyle::SmoothBlend:   return "Smooth Blend";
    case AutoMixStyle::BeatFade:      return "Beat Fade";
    }
    return "Vocal → Inst";
}

HarmonicMatch AutoMixTransition::scoreCompatibility(double bpmA, int keyA, double bpmB, int keyB) {
    HarmonicMatch m;
    m.normalizedBpmRatio = normalizeBpmRatio(bpmA, bpmB);
    const double bpmDiffPct = std::abs(m.normalizedBpmRatio - 1.0) * 100.0;
    const bool hasBpm = (bpmA >= 40.0 && bpmB >= 40.0);
    const bool hasKey = (keyA >= 0 && keyA < 24 && keyB >= 0 && keyB < 24);

    if (hasKey) {
        int wA = -1, mA = 0, wB = -1, mB = 0;
        keyToCamelot(keyA, wA, mA);
        keyToCamelot(keyB, wB, mB);
        int rawDist = std::abs(wA - wB);
        if (rawDist > 6) rawDist = 12 - rawDist;
        // Same wheel number & opposite mode = relative Major/Minor (exact harmonic equivalence, distance 0)
        m.camelotSteps = rawDist + ((mA != mB && rawDist > 0) ? 1 : 0);
        m.pitchSemitones = BpmKeyAnalyzer::semitonesBetween(keyB, keyA);
    }

    double bpmScore = 50.0;
    if (hasBpm) {
        if (bpmDiffPct <= 2.0) bpmScore = 100.0;
        else if (bpmDiffPct <= 5.0) bpmScore = 92.0 - (bpmDiffPct - 2.0) * 3.0;
        else if (bpmDiffPct <= 10.0) bpmScore = 83.0 - (bpmDiffPct - 5.0) * 4.2;
        else if (bpmDiffPct <= 18.0) bpmScore = 62.0 - (bpmDiffPct - 10.0) * 3.5;
        else bpmScore = std::max(5.0, 34.0 - (bpmDiffPct - 18.0) * 1.5);
    }

    double keyScore = 55.0;
    if (hasKey) {
        switch (m.camelotSteps) {
        case 0: keyScore = 100.0; break;
        case 1: keyScore = 90.0; break;
        case 2: keyScore = 72.0; break;
        case 3: keyScore = 50.0; break;
        case 4: keyScore = 34.0; break;
        default: keyScore = 20.0; break;
        }
    }

    m.score = std::clamp(0.55 * bpmScore + 0.45 * keyScore, 0.0, 100.0);

    if (hasBpm && hasKey && m.camelotSteps == 0 && bpmDiffPct <= 3.0) {
        m.reason = "Perfect Match";
    } else if (hasKey && m.camelotSteps <= 1 && bpmDiffPct <= 6.0) {
        m.reason = (m.camelotSteps == 0) ? "Same Key" : "Harmonic";
    } else if (hasKey && m.camelotSteps == 2 && bpmDiffPct <= 8.0) {
        m.reason = "Energy Boost";
    } else if (hasBpm && bpmDiffPct <= 5.0) {
        m.reason = "BPM Match";
    } else if (hasKey && m.camelotSteps <= 1) {
        m.reason = "Key Match";
    } else {
        m.reason = "Free Mix";
    }
    return m;
}

double AutoMixTransition::computeTransitionStartA(double durA, double firstBeatA, double bpmA, double transSec) {
    if (durA <= 4.0) return 0.0;
    const double clampedTrans = std::clamp(transSec, 2.0, std::max(2.0, durA * 0.45));
    const double target = std::clamp(durA - clampedTrans, durA * 0.35, std::max(0.5, durA - 2.0));
    if (bpmA < 40.0) return target;
    const double beatPeriod = 60.0 / bpmA;
    const double barPeriod = beatPeriod * 4.0;
    const double gridBase = std::fmod(std::max(0.0, firstBeatA), barPeriod);
    const double k = std::round((target - gridBase) / barPeriod);
    const double snapped = gridBase + k * barPeriod;
    return std::clamp(snapped, durA * 0.35, std::max(0.5, durA - 2.0));
}

double AutoMixTransition::computeEntryOffsetB(double durB, double firstBeatB, double bpmB) {
    (void)bpmB;
    if (durB <= 4.0 || firstBeatB <= 0.0) return 0.0;
    return std::clamp(firstBeatB, 0.0, durB * 0.25);
}

bool AutoMixTransition::StreamDeck::open(const std::string& path, double segStart, double segEnd,
                                         double seekSec, uint32_t outRate, double tempo, double pitchSemitones) {
    close();
    targetRate = outRate > 0 ? outRate : 48000;
    tempoRatio = std::clamp(tempo, 0.85, 1.18);
    pitchSt = std::clamp(pitchSemitones, -2.0, 2.0);
    if (!decoder.open(path, nullptr, segStart, segEnd)) return false;
    if (seekSec > 0.02) {
        decoder.seekSeconds(std::max(0.0, seekSec));
    }
    const uint32_t srcRate = decoder.format().sampleRate;
    const uint32_t srcCh = decoder.format().channels;
    if (srcRate == 0 || srcCh == 0) {
        decoder.close();
        return false;
    }
    rawBuf.resize(1024 * srcCh);
    stereoBuf.resize(1024 * 2);
    rsOutBuf.reserve(2048 * 2);
    staging.reserve(4096 * 2);

    if (srcRate != targetRate) {
        ResamplerConfig rcfg;
        rcfg.mode = ResamplerMode::FixedRate;
        rcfg.fixedTargetRate = targetRate;
        rcfg.quality = ResamplerQuality::High;
        if (!resampler.configure(srcRate, targetRate, 2, rcfg)) {
            decoder.close();
            return false;
        }
    }
    if (std::abs(tempoRatio - 1.0) > 0.008 || std::abs(pitchSt) > 0.05) {
        TimePitchConfig tp;
        tp.enabled = true;
        tp.tempoRatio = tempoRatio;
        tp.pitchSemitones = pitchSt;
        tp.preserveFormants = true;
        timePitch.configure(tp, targetRate, 2);
    }
    return true;
}

void AutoMixTransition::StreamDeck::close() {
    decoder.close();
    resampler.destroy();
    TimePitchConfig off{};
    timePitch.configure(off, targetRate, 2);
    staging.clear();
    stagingOff = 0;
}

size_t AutoMixTransition::StreamDeck::pullStereo(double* dstStereo, size_t maxFrames) {
    if (!dstStereo || maxFrames == 0 || !decoder.isOpen()) {
        if (dstStereo && maxFrames > 0) std::memset(dstStereo, 0, maxFrames * 2 * sizeof(double));
        return 0;
    }
    const uint32_t ch = decoder.format().channels;
    size_t written = 0;
    while (written < maxFrames) {
        if (stagingOff < staging.size()) {
            const size_t avail = (staging.size() - stagingOff) / 2;
            const size_t take = std::min(maxFrames - written, avail);
            std::memcpy(dstStereo + written * 2, staging.data() + stagingOff, take * 2 * sizeof(double));
            stagingOff += take * 2;
            written += take;
            if (stagingOff >= staging.size()) {
                staging.clear();
                stagingOff = 0;
            }
            continue;
        }
        const size_t got = decoder.readFrames(rawBuf.data(), 1024);
        if (got == 0) {
            std::memset(dstStereo + written * 2, 0, (maxFrames - written) * 2 * sizeof(double));
            break;
        }
        for (size_t i = 0; i < got; ++i) {
            const double l = rawBuf[i * ch];
            const double r = (ch >= 2) ? rawBuf[i * ch + 1] : l;
            stereoBuf[i * 2 + 0] = l;
            stereoBuf[i * 2 + 1] = r;
        }
        const double* postRs = stereoBuf.data();
        size_t postRsFrames = got;
        if (resampler.isActive()) {
            rsOutBuf.clear();
            resampler.process(stereoBuf.data(), got, rsOutBuf);
            postRs = rsOutBuf.data();
            postRsFrames = rsOutBuf.size() / 2;
        }
        staging.clear();
        stagingOff = 0;
        if (timePitch.isActive()) {
            timePitch.process(postRs, postRsFrames, staging);
        } else if (postRsFrames > 0) {
            staging.assign(postRs, postRs + postRsFrames * 2);
        }
    }
    return written;
}

double AutoMixTransition::rampCosFadeOut(double t, double start, double end) {
    if (t <= start) return 1.0;
    if (t >= end) return 0.0;
    const double u = (t - start) / std::max(1e-6, end - start);
    return std::cos(u * kHalfPi);
}

double AutoMixTransition::rampSinFadeIn(double t, double start, double end) {
    if (t <= start) return 0.0;
    if (t >= end) return 1.0;
    const double u = (t - start) / std::max(1e-6, end - start);
    return std::sin(u * kHalfPi);
}

void AutoMixTransition::computeStemGains(double t, std::array<double, 4>& gA, std::array<double, 4>& gB) const {
    // Lane order: 0=Vocals, 1=Drums, 2=Bass, 3=Other
    switch (style_) {
    case AutoMixStyle::VocalOverInst:
        // Outgoing vocals exit early so they never clash with incoming vocals
        gA[0] = rampCosFadeOut(t, 0.00, 0.38);
        gA[1] = rampCosFadeOut(t, 0.55, 1.00);
        gA[2] = rampCosFadeOut(t, 0.55, 1.00);
        gA[3] = rampCosFadeOut(t, 0.55, 1.00);
        gB[0] = rampSinFadeIn(t, 0.42, 0.78);
        gB[1] = rampSinFadeIn(t, 0.12, 0.60);
        gB[2] = rampSinFadeIn(t, 0.12, 0.60);
        gB[3] = rampSinFadeIn(t, 0.12, 0.60);
        break;
    case AutoMixStyle::BassSwap:
        // Sharp low-end swap across midpoint beat prevents double-kick/bass mud
        gA[0] = rampCosFadeOut(t, 0.00, 0.45);
        gA[1] = rampCosFadeOut(t, 0.46, 0.54);
        gA[2] = rampCosFadeOut(t, 0.46, 0.54);
        gA[3] = rampCosFadeOut(t, 0.35, 1.00);
        gB[0] = rampSinFadeIn(t, 0.52, 0.85);
        gB[1] = rampSinFadeIn(t, 0.46, 0.54);
        gB[2] = rampSinFadeIn(t, 0.46, 0.54);
        gB[3] = rampSinFadeIn(t, 0.05, 0.50);
        break;
    case AutoMixStyle::SmoothBlend:
        gA[0] = rampCosFadeOut(t, 0.00, 0.48);
        gA[1] = rampCosFadeOut(t, 0.20, 0.90);
        gA[2] = rampCosFadeOut(t, 0.28, 0.76);
        gA[3] = rampCosFadeOut(t, 0.15, 0.95);
        gB[0] = rampSinFadeIn(t, 0.44, 0.92);
        gB[1] = rampSinFadeIn(t, 0.08, 0.72);
        gB[2] = rampSinFadeIn(t, 0.28, 0.76);
        gB[3] = rampSinFadeIn(t, 0.05, 0.82);
        break;
    case AutoMixStyle::BeatFade:
    default: {
        const double outG = rampCosFadeOut(t, 0.0, 1.0);
        const double inG = rampSinFadeIn(t, 0.0, 1.0);
        gA.fill(outG);
        gB.fill(inG);
        break;
    }
    }
}

bool AutoMixTransition::begin(const AutoMixSpec& spec,
                              uint32_t targetSampleRate,
                              uint32_t targetChannels,
                              const std::string& pathA,
                              double startSecA,
                              double endSecA,
                              double curSecA,
                              const std::string& pathB,
                              double startSecB,
                              double endSecB) {
    reset();
    if (!spec.enabled || targetSampleRate == 0 || targetChannels == 0) return false;

    style_ = spec.style;
    targetRate_ = targetSampleRate;
    targetCh_ = targetChannels;
    const double dur = std::clamp(spec.durationSec, 2.0, 30.0);
    totalFrames_ = std::max<uint64_t>(1, static_cast<uint64_t>(std::llround(dur * targetRate_)));
    framesDone_ = 0;
    consumedBSourceSec_ = 0.0;

    // Gentle beat & key matching (clamped to keep vocal formants natural)
    const double rawRatio = normalizeBpmRatio(spec.bpmA, spec.bpmB);
    tempoB_ = (spec.bpmA >= 40.0 && spec.bpmB >= 40.0 && std::abs(rawRatio - 1.0) <= 0.18)
        ? std::clamp(rawRatio, 0.85, 1.18) : 1.0;

    double pitchB = 0.0;
    if (spec.keyMatch && spec.keyA >= 0 && spec.keyB >= 0) {
        const int semi = BpmKeyAnalyzer::semitonesBetween(spec.keyB, spec.keyA);
        if (std::abs(semi) <= 2) pitchB = static_cast<double>(semi);
    }

    const bool tryStems = (style_ != AutoMixStyle::BeatFade)
                       && spec.stemsA.complete() && spec.stemsB.complete();
    if (tryStems) {
        const double seekA = spec.stemsAAreSegments ? std::max(0.0, curSecA - spec.segAStartSec) : std::max(0.0, curSecA);
        const double seekB = spec.stemsBAreSegments ? std::max(0.0, spec.entryOffsetB - spec.segBStartSec) : std::max(0.0, spec.entryOffsetB);
        bool allOk = true;
        for (int i = 0; i < 4; ++i) {
            if (!decksA_[i].open(spec.stemsA.pathForLane(i), 0.0, 0.0, seekA, targetRate_, 1.0, 0.0)) {
                allOk = false;
                break;
            }
            if (!decksB_[i].open(spec.stemsB.pathForLane(i), 0.0, 0.0, seekB, targetRate_, tempoB_, pitchB)) {
                allOk = false;
                break;
            }
        }
        if (allOk) {
            stemMode_ = true;
            active_ = true;
            return true;
        }
        for (int i = 0; i < 4; ++i) {
            decksA_[i].close();
            decksB_[i].close();
        }
    }

    // Pure DSP fallback mode: full stereo tracks + 250 Hz Linkwitz-Riley bass-swap filters
    if (!fullA_.open(pathA, startSecA, endSecA, std::max(0.0, curSecA), targetRate_, 1.0, 0.0)) {
        return false;
    }
    if (!fullB_.open(pathB, startSecB, endSecB, std::max(0.0, spec.entryOffsetB), targetRate_, tempoB_, pitchB)) {
        fullA_.close();
        return false;
    }

    for (auto* bq : {&lpA1_, &lpA2_, &hpA1_, &hpA2_, &lpB1_, &lpB2_, &hpB1_, &hpB2_}) {
        bq->setChannels(2);
        bq->reset();
    }
    const double sr = static_cast<double>(targetRate_);
    const double xoverHz = 250.0;
    Biquad64::makeButterworth4th(false, xoverHz, sr, lpA1_, lpA2_);
    Biquad64::makeButterworth4th(true,  xoverHz, sr, hpA1_, hpA2_);
    Biquad64::makeButterworth4th(false, xoverHz, sr, lpB1_, lpB2_);
    Biquad64::makeButterworth4th(true,  xoverHz, sr, hpB1_, hpB2_);

    stemMode_ = false;
    active_ = true;
    return true;
}

void AutoMixTransition::reset() {
    active_ = false;
    stemMode_ = false;
    framesDone_ = 0;
    consumedBSourceSec_ = 0.0;
    for (int i = 0; i < 4; ++i) {
        decksA_[i].close();
        decksB_[i].close();
    }
    fullA_.close();
    fullB_.close();
}

double AutoMixTransition::progress01() const {
    if (totalFrames_ == 0) return 1.0;
    return std::clamp(static_cast<double>(framesDone_) / static_cast<double>(totalFrames_), 0.0, 1.0);
}

size_t AutoMixTransition::process(double* outInterleaved, size_t maxFrames, double& outProgress01) {
    if (!active_ || !outInterleaved || maxFrames == 0) {
        outProgress01 = 1.0;
        return 0;
    }
    const size_t remain = (framesDone_ < totalFrames_) ? static_cast<size_t>(totalFrames_ - framesDone_) : 0;
    const size_t frames = std::min(maxFrames, remain);
    if (frames == 0) {
        outProgress01 = 1.0;
        return 0;
    }

    if (bufA_.size() < frames * 2) bufA_.resize(frames * 2);
    if (bufB_.size() < frames * 2) bufB_.resize(frames * 2);
    if (mixStereo_.size() < frames * 2) mixStereo_.resize(frames * 2);
    std::memset(mixStereo_.data(), 0, frames * 2 * sizeof(double));

    size_t maxProduced = 0;
    if (stemMode_) {
        std::array<double, 4> gA{}, gB{};
        for (int s = 0; s < 4; ++s) {
            const size_t gotA = decksA_[s].pullStereo(bufA_.data(), frames);
            const size_t gotB = decksB_[s].pullStereo(bufB_.data(), frames);
            maxProduced = std::max(maxProduced, std::max(gotA, gotB));
            for (size_t i = 0; i < frames; ++i) {
                const double t = std::clamp(
                    static_cast<double>(framesDone_ + i) / static_cast<double>(totalFrames_), 0.0, 1.0);
                computeStemGains(t, gA, gB);
                mixStereo_[i * 2 + 0] += bufA_[i * 2 + 0] * gA[s] + bufB_[i * 2 + 0] * gB[s];
                mixStereo_[i * 2 + 1] += bufA_[i * 2 + 1] * gA[s] + bufB_[i * 2 + 1] * gB[s];
            }
        }
    } else {
        const size_t gotA = fullA_.pullStereo(bufA_.data(), frames);
        const size_t gotB = fullB_.pullStereo(bufB_.data(), frames);
        maxProduced = std::max(gotA, gotB);

        // Linkwitz-Riley 4th-order bass-swap crossover at 250 Hz (zero bass mud in midpoint!)
        for (size_t i = 0; i < frames; ++i) {
            const double t = std::clamp(
                static_cast<double>(framesDone_ + i) / static_cast<double>(totalFrames_), 0.0, 1.0);
            const double highOutA = rampCosFadeOut(t, 0.0, 0.90);
            const double highInB = rampSinFadeIn(t, 0.10, 1.00);
            const double lowOutA = (style_ == AutoMixStyle::BeatFade)
                ? rampCosFadeOut(t, 0.0, 1.0) : rampCosFadeOut(t, 0.44, 0.56);
            const double lowInB = (style_ == AutoMixStyle::BeatFade)
                ? rampSinFadeIn(t, 0.0, 1.0) : rampSinFadeIn(t, 0.44, 0.56);

            double aL = bufA_[i * 2 + 0], aR = bufA_[i * 2 + 1];
            double bL = bufB_[i * 2 + 0], bR = bufB_[i * 2 + 1];
            if (style_ == AutoMixStyle::BeatFade) {
                mixStereo_[i * 2 + 0] = aL * lowOutA + bL * lowInB;
                mixStereo_[i * 2 + 1] = aR * lowOutA + bR * lowInB;
            } else {
                // Separate low (<250 Hz) & high (>250 Hz) inline per stereo sample
                double aLow[2] = {aL, aR};
                double aHi[2] = {aL, aR};
                lpA1_.process(aLow, 1, 2); lpA2_.process(aLow, 1, 2);
                hpA1_.process(aHi, 1, 2);  hpA2_.process(aHi, 1, 2);

                double bLow[2] = {bL, bR};
                double bHi[2] = {bL, bR};
                lpB1_.process(bLow, 1, 2); lpB2_.process(bLow, 1, 2);
                hpB1_.process(bHi, 1, 2);  hpB2_.process(bHi, 1, 2);

                mixStereo_[i * 2 + 0] = aLow[0] * lowOutA + aHi[0] * highOutA + bLow[0] * lowInB + bHi[0] * highInB;
                mixStereo_[i * 2 + 1] = aLow[1] * lowOutA + aHi[1] * highOutA + bLow[1] * lowInB + bHi[1] * highInB;
            }
        }
    }

    const size_t emit = (maxProduced > 0) ? maxProduced : frames;
    for (size_t i = 0; i < emit; ++i) {
        const double l = softLimit(mixStereo_[i * 2 + 0]);
        const double r = softLimit(mixStereo_[i * 2 + 1]);
        if (targetCh_ == 1) {
            outInterleaved[i] = 0.5 * (l + r);
        } else {
            outInterleaved[i * targetCh_ + 0] = l;
            outInterleaved[i * targetCh_ + 1] = r;
            for (uint32_t c = 2; c < targetCh_; ++c) outInterleaved[i * targetCh_ + c] = 0.0;
        }
    }

    framesDone_ += emit;
    consumedBSourceSec_ += (static_cast<double>(emit) / static_cast<double>(targetRate_)) * tempoB_;
    outProgress01 = progress01();
    if (framesDone_ >= totalFrames_) {
        outProgress01 = 1.0;
    }
    return emit;
}

} // namespace harmonious
