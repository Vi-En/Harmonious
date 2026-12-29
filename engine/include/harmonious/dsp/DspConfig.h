#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace harmonious {

inline constexpr size_t kMaxEqBands = 60;
inline constexpr size_t kGraphicEqBands = 10;
inline constexpr std::array<double, kGraphicEqBands> kGraphicEqFreqs = {
    31.25, 62.5, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0
};

enum class FilterType {
    Peaking = 0,
    LowShelf,
    HighShelf,
    LowPass,
    HighPass,
    BandPass,
    Notch,
    AllPass
};

enum class EqChannel {
    Stereo = 0,
    Left,
    Right,
    Mid,
    Side
};

inline const char* eqChannelName(EqChannel ch) {
    switch (ch) {
    case EqChannel::Stereo: return "Stereo";
    case EqChannel::Left:   return "Left";
    case EqChannel::Right:  return "Right";
    case EqChannel::Mid:    return "Mid";
    case EqChannel::Side:   return "Side";
    default:                return "Stereo";
    }
}

inline const char* filterTypeName(FilterType t) {
    switch (t) {
    case FilterType::Peaking:   return "Peaking";
    case FilterType::LowShelf:  return "Low Shelf";
    case FilterType::HighShelf: return "High Shelf";
    case FilterType::LowPass:   return "Low Pass";
    case FilterType::HighPass:  return "High Pass";
    case FilterType::BandPass:  return "Band Pass";
    case FilterType::Notch:     return "Notch";
    case FilterType::AllPass:   return "All Pass";
    default:                    return "Peaking";
    }
}

inline const char* filterTypeApoCode(FilterType t) {
    switch (t) {
    case FilterType::Peaking:   return "PK";
    case FilterType::LowShelf:  return "LSC";
    case FilterType::HighShelf: return "HSC";
    case FilterType::LowPass:   return "LPQ";
    case FilterType::HighPass:  return "HPQ";
    case FilterType::BandPass:  return "BP";
    case FilterType::Notch:     return "NO";
    case FilterType::AllPass:   return "AP";
    default:                    return "PK";
    }
}

struct EqBandConfig {
    bool enabled = true;
    FilterType type = FilterType::Peaking;
    double freqHz = 1000.0;
    double gainDb = 0.0;
    double q = 1.41;
    EqChannel channel = EqChannel::Stereo;

    bool operator==(const EqBandConfig&) const = default;
};

struct ParametricEqConfig {
    bool enabled = false;
    bool graphicMode = false;
    double preampDb = 0.0;
    std::vector<EqBandConfig> bands;
    std::array<double, kGraphicEqBands> graphicGainsDb{};

    bool operator==(const ParametricEqConfig&) const = default;
};

struct SubsonicUltrasonicConfig {
    bool subsonicEnabled = false;
    double subsonicHz = 20.0;
    bool ultrasonicEnabled = false;
    double ultrasonicHz = 22000.0;

    bool operator==(const SubsonicUltrasonicConfig&) const = default;
};

enum class ResamplerMode {
    FollowSource = 0,
    FixedRate,
    Oversample2x,
    Oversample4x,
    MaxIntegerMultiple
};

enum class ResamplerQuality {
    High = 0,
    VeryHigh,
    UltraSteep
};

enum class ResamplerPhase {
    Linear = 0,
    Intermediate,
    Minimum
};

struct ResamplerConfig {
    ResamplerMode mode = ResamplerMode::FollowSource;
    uint32_t fixedTargetRate = 96000;
    ResamplerQuality quality = ResamplerQuality::VeryHigh;
    ResamplerPhase phase = ResamplerPhase::Linear;
    double passbandPercent = 95.0;
    bool allowAliasing = false;

    bool operator==(const ResamplerConfig&) const = default;
};

enum class CrossfeedPreset {
    DefaultBauer = 0,
    CMoy,
    JanMeier,
    Custom
};

struct CrossfeedConfig {
    bool enabled = false;
    CrossfeedPreset preset = CrossfeedPreset::DefaultBauer;
    double cutoffHz = 700.0;
    double feedDb = 4.5;

    bool operator==(const CrossfeedConfig&) const = default;
};

struct AmbiophonicsConfig {
    bool enabled = false;
    double attenuationDb = 3.0; // crosstalk elimination attenuation
    double delayUs = 70.0;      // interaural delay (40..140 us)
    double lpfCutoffHz = 5000.0;

    bool operator==(const AmbiophonicsConfig&) const = default;
};

struct ChannelDelayConfig {
    bool enabled = false;
    double leftMs = 0.0;
    double rightMs = 0.0;

    bool operator==(const ChannelDelayConfig&) const = default;
};

struct AdaptiveLoudnessConfig {
    bool enabled = false;
    double strength = 0.7;    // 0.0 .. 1.0
    double referenceDb = 0.0; // attenuation reference

    bool operator==(const AdaptiveLoudnessConfig&) const = default;
};

struct AgcConfig {
    bool enabled = false;
    double targetDb = -14.0;
    double maxBoostDb = 12.0;
    double maxCutDb = 12.0;
    double gateDb = -55.0;
    double attackMs = 50.0;
    double releaseMs = 400.0;

    bool operator==(const AgcConfig&) const = default;
};

enum class DsdOutputMode {
    Off = 0,
    DoP64,
    DoP128,
    NativeDsd64,
    NativeDsd128
};

struct DsdOutputConfig {
    DsdOutputMode mode = DsdOutputMode::Off;
    double gainDb = -6.0; // SACD Scarlet Book headroom

    bool operator==(const DsdOutputConfig&) const = default;
};

struct SkipSilenceConfig {
    bool enabled = false;
    double thresholdDb = -55.0;
    double minDurationMs = 400.0;

    bool operator==(const SkipSilenceConfig&) const = default;
};

enum class ReplayGainMode {
    Off = 0,
    Track,
    Album
};

struct ReplayGainConfig {
    ReplayGainMode mode = ReplayGainMode::Off;
    double preampWithRgDb = 0.0;
    double preampWithoutRgDb = -4.0;
    bool preventClipping = true;
    double targetLufs = -18.0;

    bool operator==(const ReplayGainConfig&) const = default;
};

struct DynamicsConfig {
    bool compEnabled = false;
    double thresholdDb = -18.0;
    double ratio = 3.0;
    double attackMs = 10.0;
    double releaseMs = 120.0;
    double kneeDb = 6.0;
    double makeupDb = 0.0;

    bool limiterEnabled = true;
    double ceilingDb = -0.3;
    double lookaheadMs = 3.0;
    double limiterReleaseMs = 60.0;
    bool softClip = false;

    bool operator==(const DynamicsConfig&) const = default;
};

enum class DitherMode {
    Off = 0,
    RPDF,
    TPDF,
    HighPassTPDF,
    NoiseShapedLipshitz,
    NoiseShapedShibata
};

struct DitherConfig {
    DitherMode mode = DitherMode::TPDF;
    uint32_t targetBits = 0; // 0 = match output format

    bool operator==(const DitherConfig&) const = default;
};

struct ConvolverConfig {
    bool enabled = false;
    std::string irPath;
    double wetPercent = 100.0;
    double preampDb = 0.0;
    bool normalizeIr = true;

    bool operator==(const ConvolverConfig&) const = default;
};

struct TimePitchConfig {
    bool enabled = false;
    double tempoRatio = 1.0;      // 0.5x .. 2.0x
    double pitchSemitones = 0.0;  // -12 .. +12 semitones
    bool preserveFormants = true;
    bool highQualityR3 = true;

    bool operator==(const TimePitchConfig&) const = default;
};

struct DspConfig {
    bool bitPerfectMode = false;
    double preampDb = 0.0;
    double volumeDb = 0.0;
    bool mute = false;
    double balance = 0.0; // -1.0 (L) .. 0.0 (center) .. +1.0 (R)
    bool monoMix = false;
    bool swapChannels = false;
    bool invertPhaseL = false;
    bool invertPhaseR = false;
    double crossfadeSec = 0.0; // 0.0 = true sample-accurate gapless

    SubsonicUltrasonicConfig filters;
    ParametricEqConfig eq;
    ConvolverConfig convolver;
    AmbiophonicsConfig ambiophonics;
    CrossfeedConfig crossfeed;
    ChannelDelayConfig channelDelay;
    AdaptiveLoudnessConfig adaptiveLoudness;
    AgcConfig agc;
    TimePitchConfig timePitch;
    ResamplerConfig resampler;
    ReplayGainConfig replayGain;
    DynamicsConfig dynamics;
    DsdOutputConfig dsdOutput;
    SkipSilenceConfig skipSilence;
    DitherConfig dither;

    bool operator==(const DspConfig&) const = default;
};

struct TrackReplayGainInfo {
    bool hasTrackGain = false;
    double trackGainDb = 0.0;
    double trackPeak = 1.0;
    bool hasAlbumGain = false;
    double albumGainDb = 0.0;
    double albumPeak = 1.0;
};

} // namespace harmonious
