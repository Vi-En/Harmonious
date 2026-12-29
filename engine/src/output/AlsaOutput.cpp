#include "harmonious/output/AlsaOutput.h"
#include "harmonious/output/DacProfiles.h"

#include <alsa/asoundlib.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace harmonious {

namespace {

constexpr std::array<uint32_t, 10> kProbeRates = {
    44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000, 705600, 768000
};

int parseAlsaCardIndex(const std::string& devId) {
    if (devId.rfind("hw:", 0) == 0) {
        return std::atoi(devId.c_str() + 3);
    }
    if (devId.rfind("plughw:", 0) == 0) {
        return std::atoi(devId.c_str() + 7);
    }
    return -1;
}

int mixerControlRank(const std::string& name, const std::string& preferred) {
    if (!preferred.empty() && name == preferred) return 100;
    // Lowercase match for ranking playback volume elements (never pick Mic/Line/Capture sidetone!).
    std::string low = name;
    std::transform(low.begin(), low.end(), low.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (low.find("mic") != std::string::npos || low.find("line") != std::string::npos
        || low.find("aux") != std::string::npos || low.find("capture") != std::string::npos) {
        return -1;
    }
    if (low == "pcm") return 90;
    if (low == "digital") return 85;
    if (low == "dac") return 80;
    if (low == "headphone") return 75;
    if (low == "master") return 70;
    if (low.find("playback") != std::string::npos) return 60;
    if (low.find("pcm") != std::string::npos) return 55;
    return 10;
}

std::string probeMixerControlName(int cardIndex, const std::string& preferred) {
    if (cardIndex < 0) return {};
    snd_mixer_t* mixer = nullptr;
    if (snd_mixer_open(&mixer, 0) < 0) return {};
    char ctl[32];
    std::snprintf(ctl, sizeof(ctl), "hw:%d", cardIndex);
    std::string found;
    int bestRank = -1;
    if (snd_mixer_attach(mixer, ctl) >= 0
        && snd_mixer_selem_register(mixer, nullptr, nullptr) >= 0
        && snd_mixer_load(mixer) >= 0) {
        for (snd_mixer_elem_t* el = snd_mixer_first_elem(mixer); el; el = snd_mixer_elem_next(el)) {
            if (!snd_mixer_selem_has_playback_volume(el)) continue;
            const char* name = snd_mixer_selem_get_name(el);
            if (!name) continue;
            const int rank = mixerControlRank(name, preferred);
            if (rank > bestRank) {
                bestRank = rank;
                found = name;
            }
        }
    }
    snd_mixer_close(mixer);
    return found;
}

snd_pcm_format_t toAlsaFormat(SampleFormat fmt) {
    switch (fmt) {
    case SampleFormat::S16LE:   return SND_PCM_FORMAT_S16_LE;
    case SampleFormat::S24_3LE: return SND_PCM_FORMAT_S24_3LE;
    case SampleFormat::S24LE:   return SND_PCM_FORMAT_S24_LE;
    case SampleFormat::S32LE:   return SND_PCM_FORMAT_S32_LE;
    case SampleFormat::Float32:  return SND_PCM_FORMAT_FLOAT_LE;
    case SampleFormat::Float64:  return SND_PCM_FORMAT_FLOAT64_LE;
#ifdef SND_PCM_FORMAT_DSD_U32_BE
    case SampleFormat::DsdU32BE: return SND_PCM_FORMAT_DSD_U32_BE;
    case SampleFormat::DsdU32LE: return SND_PCM_FORMAT_DSD_U32_LE;
#endif
    default:                     return SND_PCM_FORMAT_S32_LE;
    }
}

void probeAlsaCapabilities(const std::string& devId,
                           std::vector<uint32_t>& outRates,
                           std::vector<SampleFormat>& outFormats) {
    snd_pcm_t* pcm = nullptr;
    if (snd_pcm_open(&pcm, devId.c_str(), SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK) < 0) {
        return;
    }

    snd_pcm_hw_params_t* hw = nullptr;
    snd_pcm_hw_params_alloca(&hw);
    if (snd_pcm_hw_params_any(pcm, hw) >= 0) {
        for (uint32_t r : kProbeRates) {
            if (snd_pcm_hw_params_test_rate(pcm, hw, r, 0) == 0) {
                outRates.push_back(r);
            }
        }
        const std::array<SampleFormat, 7> fmts = {
            SampleFormat::S32LE, SampleFormat::S24_3LE, SampleFormat::S24LE,
            SampleFormat::Float32, SampleFormat::S16LE,
            SampleFormat::DsdU32BE, SampleFormat::DsdU32LE
        };
        for (SampleFormat f : fmts) {
            if (snd_pcm_hw_params_test_format(pcm, hw, toAlsaFormat(f)) == 0) {
                outFormats.push_back(f);
            }
        }
    }

    snd_pcm_close(pcm);
}

} // namespace

AlsaOutput::~AlsaOutput() {
    close();
}

std::vector<AudioDeviceInfo> AlsaOutput::enumerateDevices() {
    std::vector<AudioDeviceInfo> devices;

    AudioDeviceInfo def;
    def.id = "default";
    def.name = "Default ALSA Device";
    def.backend = "ALSA";
    def.isExclusiveHardware = false;
    def.supportedRates = {44100, 48000, 88200, 96000, 176400, 192000};
    def.supportedFormats = {SampleFormat::S32LE, SampleFormat::Float32, SampleFormat::S16LE};
    devices.push_back(std::move(def));

    int card = -1;
    while (snd_card_next(&card) >= 0 && card >= 0) {
        char ctlName[32];
        std::snprintf(ctlName, sizeof(ctlName), "hw:%d", card);

        snd_ctl_t* ctl = nullptr;
        if (snd_ctl_open(&ctl, ctlName, 0) < 0) continue;

        snd_ctl_card_info_t* cardInfo = nullptr;
        snd_ctl_card_info_alloca(&cardInfo);
        std::string cardName = ctlName;
        if (snd_ctl_card_info(ctl, cardInfo) >= 0) {
            const char* n = snd_ctl_card_info_get_name(cardInfo);
            if (n && *n) cardName = n;
        }

        const DacProfile profile = dac::detectAlsaCardProfile(card);
        const std::string mixerCtrl = probeMixerControlName(card, profile.preferredMixerControl);

        int dev = -1;
        while (snd_ctl_pcm_next_device(ctl, &dev) >= 0 && dev >= 0) {
            snd_pcm_info_t* pcmInfo = nullptr;
            snd_pcm_info_alloca(&pcmInfo);
            snd_pcm_info_set_device(pcmInfo, static_cast<unsigned>(dev));
            snd_pcm_info_set_subdevice(pcmInfo, 0);
            snd_pcm_info_set_stream(pcmInfo, SND_PCM_STREAM_PLAYBACK);
            if (snd_ctl_pcm_info(ctl, pcmInfo) < 0) continue;

            const char* pcmName = snd_pcm_info_get_name(pcmInfo);
            std::string label = cardName + " — " + (pcmName && *pcmName ? pcmName : "PCM");

            char hwId[32];
            std::snprintf(hwId, sizeof(hwId), "hw:%d,%d", card, dev);

            AudioDeviceInfo hwInfo;
            hwInfo.id = hwId;
            hwInfo.name = label + " (Direct Bit-Perfect)";
            hwInfo.backend = "ALSA";
            hwInfo.isExclusiveHardware = true;
            hwInfo.alsaCardIndex = card;
            hwInfo.usbVidPid = profile.usbVidPid;
            hwInfo.dacModel = profile.modelName.empty() ? cardName : profile.modelName;
            hwInfo.dacChip = profile.dacChip;
            hwInfo.dacTransport = profile.transport;
            hwInfo.supportsNativeDsd = profile.supportsNativeDsd;
            hwInfo.hasHardwareVolume = !mixerCtrl.empty();
            hwInfo.preferHardwareVolume = profile.preferHardwareVolume && !mixerCtrl.empty();
            hwInfo.mixerControlName = mixerCtrl;
            probeAlsaCapabilities(hwId, hwInfo.supportedRates, hwInfo.supportedFormats);
            for (SampleFormat f : hwInfo.supportedFormats) {
                if (f == SampleFormat::DsdU32BE || f == SampleFormat::DsdU32LE) {
                    hwInfo.supportsNativeDsd = true;
                }
            }
            devices.push_back(std::move(hwInfo));

            char plugId[32];
            std::snprintf(plugId, sizeof(plugId), "plughw:%d,%d", card, dev);
            AudioDeviceInfo plugInfo;
            plugInfo.id = plugId;
            plugInfo.name = label + " (PlugHW)";
            plugInfo.backend = "ALSA";
            plugInfo.isExclusiveHardware = false;
            plugInfo.alsaCardIndex = card;
            plugInfo.usbVidPid = profile.usbVidPid;
            plugInfo.dacModel = profile.modelName;
            plugInfo.dacChip = profile.dacChip;
            plugInfo.dacTransport = profile.transport;
            plugInfo.hasHardwareVolume = !mixerCtrl.empty();
            plugInfo.mixerControlName = mixerCtrl;
            plugInfo.supportedRates = {44100, 48000, 88200, 96000, 176400, 192000};
            plugInfo.supportedFormats = {SampleFormat::S32LE, SampleFormat::Float32, SampleFormat::S16LE};
            devices.push_back(std::move(plugInfo));
        }

        snd_ctl_close(ctl);
    }

    return devices;
}

bool AlsaOutput::open(const std::string& deviceId,
                      const StreamFormat& desired,
                      StreamFormat& actual,
                      uint32_t bufferMs,
                      std::string* error) {
    close();

    deviceId_ = deviceId.empty() ? "default" : deviceId;
    int err = snd_pcm_open(&pcm_, deviceId_.c_str(), SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0) {
        if (error) *error = std::string("ALSA open failed (") + deviceId_ + "): " + snd_strerror(err);
        pcm_ = nullptr;
        return false;
    }

    snd_pcm_hw_params_t* hw = nullptr;
    snd_pcm_hw_params_alloca(&hw);
    if ((err = snd_pcm_hw_params_any(pcm_, hw)) < 0) {
        if (error) *error = std::string("ALSA hw_params_any failed: ") + snd_strerror(err);
        close();
        return false;
    }

    if ((err = snd_pcm_hw_params_set_access(pcm_, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0) {
        if (error) *error = std::string("ALSA set_access failed: ") + snd_strerror(err);
        close();
        return false;
    }

    // Format preference list: keep highest precision without truncation
    std::vector<SampleFormat> fmtPrefs;
    if (desired.sampleFormat == SampleFormat::DsdU32BE || desired.sampleFormat == SampleFormat::DsdU32LE) {
        fmtPrefs = {desired.sampleFormat, SampleFormat::DsdU32BE, SampleFormat::DsdU32LE};
    } else if (desired.sampleFormat == SampleFormat::S16LE) {
        fmtPrefs = {SampleFormat::S16LE, SampleFormat::S24_3LE, SampleFormat::S24LE, SampleFormat::S32LE, SampleFormat::Float32};
    } else if (desired.sampleFormat == SampleFormat::S24_3LE || desired.sampleFormat == SampleFormat::S24LE) {
        fmtPrefs = {SampleFormat::S24_3LE, SampleFormat::S24LE, SampleFormat::S32LE, SampleFormat::Float32, SampleFormat::S16LE};
    } else if (desired.sampleFormat == SampleFormat::Float32) {
        fmtPrefs = {SampleFormat::Float32, SampleFormat::S32LE, SampleFormat::S24_3LE, SampleFormat::S24LE, SampleFormat::S16LE};
    } else {
        fmtPrefs = {SampleFormat::S32LE, SampleFormat::S24_3LE, SampleFormat::S24LE, SampleFormat::Float32, SampleFormat::S16LE};
    }

    SampleFormat chosenFmt = SampleFormat::Unknown;
    for (SampleFormat f : fmtPrefs) {
        if (snd_pcm_hw_params_set_format(pcm_, hw, toAlsaFormat(f)) >= 0) {
            chosenFmt = f;
            break;
        }
    }
    if (chosenFmt == SampleFormat::Unknown) {
        if (error) *error = "No compatible ALSA sample format supported by device.";
        close();
        return false;
    }

    unsigned int channels = desired.channels > 0 ? desired.channels : 2;
    if ((err = snd_pcm_hw_params_set_channels_near(pcm_, hw, &channels)) < 0) {
        if (error) *error = std::string("ALSA set_channels failed: ") + snd_strerror(err);
        close();
        return false;
    }

    // Disable ALSA internal resampling for bit-perfect hardware devices when possible
    snd_pcm_hw_params_set_rate_resample(pcm_, hw, 0);

    unsigned int rate = desired.sampleRate > 0 ? desired.sampleRate : 48000;
    int dir = 0;
    if (snd_pcm_hw_params_test_rate(pcm_, hw, rate, 0) == 0) {
        snd_pcm_hw_params_set_rate(pcm_, hw, rate, 0);
    } else {
        snd_pcm_hw_params_set_rate_near(pcm_, hw, &rate, &dir);
    }

    unsigned int bufferUs = std::clamp(bufferMs, 20u, 1000u) * 1000u;
    unsigned int periodUs = bufferUs / 4;
    snd_pcm_hw_params_set_buffer_time_near(pcm_, hw, &bufferUs, &dir);
    snd_pcm_hw_params_set_period_time_near(pcm_, hw, &periodUs, &dir);

    if ((err = snd_pcm_hw_params(pcm_, hw)) < 0) {
        if (error) *error = std::string("ALSA hw_params commit failed: ") + snd_strerror(err);
        close();
        return false;
    }

    snd_pcm_uframes_t bufFrames = 0;
    snd_pcm_hw_params_get_buffer_size(hw, &bufFrames);
    const int sbits = snd_pcm_hw_params_get_sbits(hw);
    latencyMs_ = rate > 0 ? (static_cast<double>(bufFrames) * 1000.0 / static_cast<double>(rate)) : 0.0;

    if ((err = snd_pcm_prepare(pcm_)) < 0) {
        if (error) *error = std::string("ALSA prepare failed: ") + snd_strerror(err);
        close();
        return false;
    }

    const uint32_t fmtBits = sampleFormatBitDepth(chosenFmt);
    actualFormat_.sampleRate = rate;
    actualFormat_.channels = channels;
    actualFormat_.sampleFormat = chosenFmt;
    actualFormat_.bitsPerSample = fmtBits;
    // Record real hardware significant bits (e.g. 24 for UAC2 S32_LE 24-in-32 DACs).
    actualFormat_.significantBits = (sbits > 0 && static_cast<uint32_t>(sbits) <= fmtBits)
        ? static_cast<uint32_t>(sbits) : fmtBits;
    actualFormat_.codecName = "ALSA";
    actual = actualFormat_;
    deviceLost_ = false;
    xrunCount_ = 0;

    const int cardIdx = parseAlsaCardIndex(deviceId_);
    activeCardIndex_ = cardIdx;
    if (cardIdx >= 0) {
        const DacProfile prof = dac::detectAlsaCardProfile(cardIdx);
        openHardwareMixer(cardIdx, prof.preferredMixerControl);
    }
    return true;
}

bool AlsaOutput::openHardwareMixer(int cardIndex, const std::string& preferredControl) {
    closeHardwareMixer();
    if (cardIndex < 0) return false;
    if (snd_mixer_open(&mixer_, 0) < 0) {
        mixer_ = nullptr;
        return false;
    }
    char ctl[32];
    std::snprintf(ctl, sizeof(ctl), "hw:%d", cardIndex);
    if (snd_mixer_attach(mixer_, ctl) < 0
        || snd_mixer_selem_register(mixer_, nullptr, nullptr) < 0
        || snd_mixer_load(mixer_) < 0) {
        closeHardwareMixer();
        return false;
    }
    snd_mixer_elem_t* chosen = nullptr;
    int bestRank = -1;
    std::string chosenName;
    for (snd_mixer_elem_t* el = snd_mixer_first_elem(mixer_); el; el = snd_mixer_elem_next(el)) {
        if (!snd_mixer_selem_has_playback_volume(el)) continue;
        const char* name = snd_mixer_selem_get_name(el);
        if (!name) continue;
        const int rank = mixerControlRank(name, preferredControl);
        if (rank > bestRank) {
            bestRank = rank;
            chosen = el;
            chosenName = name;
        }
    }
    if (!chosen) {
        closeHardwareMixer();
        return false;
    }
    mixerElem_ = chosen;
    mixerName_ = chosenName;
    snd_mixer_selem_get_playback_volume_range(mixerElem_, &mixerMinVol_, &mixerMaxVol_);
    mixerHasDb_ = (snd_mixer_selem_get_playback_dB_range(mixerElem_, &mixerMinDb_, &mixerMaxDb_) == 0
                   && mixerMaxDb_ > mixerMinDb_);
    mixerHasSwitch_ = snd_mixer_selem_has_playback_switch(mixerElem_) != 0;
    return true;
}

void AlsaOutput::closeHardwareMixer() {
    mixerElem_ = nullptr;
    mixerName_.clear();
    if (mixer_) {
        snd_mixer_close(mixer_);
        mixer_ = nullptr;
    }
    mixerHasDb_ = false;
    mixerHasSwitch_ = false;
}

bool AlsaOutput::setHardwareVolumeDb(double db, bool muted) {
    if (!mixer_ || !mixerElem_) return false;
    if (mixerHasSwitch_) {
        snd_mixer_selem_set_playback_switch_all(mixerElem_, muted ? 0 : 1);
    }
    if (muted) {
        if (!mixerHasSwitch_) {
            snd_mixer_selem_set_playback_volume_all(mixerElem_, mixerMinVol_);
        }
        return true;
    }
    if (mixerHasDb_) {
        // Shift logical [-60..0 dB] relative to mixerMaxDb_ so positive-range UAC2 firmwares (e.g. 0..+255 dB) work cleanly.
        const long cDb = std::clamp<long>(mixerMaxDb_ + static_cast<long>(std::llround(db * 100.0)),
                                          mixerMinDb_, mixerMaxDb_);
        return snd_mixer_selem_set_playback_dB_all(mixerElem_, cDb, 0) >= 0;
    }
    const double norm = std::clamp((db + 60.0) / 60.0, 0.0, 1.0);
    const long v = mixerMinVol_ + static_cast<long>(std::llround(norm * (mixerMaxVol_ - mixerMinVol_)));
    return snd_mixer_selem_set_playback_volume_all(mixerElem_, v) >= 0;
}

bool AlsaOutput::getHardwareVolumeDb(double& db, bool& muted) const {
    if (!mixer_ || !mixerElem_) return false;
    snd_mixer_handle_events(mixer_);
    if (mixerHasSwitch_) {
        int sw = 1;
        snd_mixer_selem_get_playback_switch(mixerElem_, SND_MIXER_SCHN_FRONT_LEFT, &sw);
        muted = (sw == 0);
    } else {
        muted = false;
    }
    if (mixerHasDb_) {
        long val = 0;
        if (snd_mixer_selem_get_playback_dB(mixerElem_, SND_MIXER_SCHN_FRONT_LEFT, &val) >= 0) {
            db = static_cast<double>(val - mixerMaxDb_) / 100.0;
            return true;
        }
    }
    long val = mixerMaxVol_;
    if (snd_mixer_selem_get_playback_volume(mixerElem_, SND_MIXER_SCHN_FRONT_LEFT, &val) >= 0
        && mixerMaxVol_ > mixerMinVol_) {
        const double norm = static_cast<double>(val - mixerMinVol_) / static_cast<double>(mixerMaxVol_ - mixerMinVol_);
        db = norm * 60.0 - 60.0;
        return true;
    }
    return false;
}

size_t AlsaOutput::write(const void* data, size_t frames) {
    if (!pcm_ || !data || frames == 0) return 0;

    const size_t frameBytes = actualFormat_.channels * bytesPerSample(actualFormat_.sampleFormat);
    const auto* ptr = static_cast<const uint8_t*>(data);
    size_t remaining = frames;
    size_t writtenTotal = 0;

    while (remaining > 0) {
        const snd_pcm_sframes_t n = snd_pcm_writei(pcm_, ptr, static_cast<snd_pcm_uframes_t>(remaining));
        if (n >= 0) {
            writtenTotal += static_cast<size_t>(n);
            remaining -= static_cast<size_t>(n);
            ptr += static_cast<size_t>(n) * frameBytes;
        } else if (n == -EPIPE) {
            ++xrunCount_;
            snd_pcm_prepare(pcm_);
        } else if (n == -ESTRPIPE) {
            while (snd_pcm_resume(pcm_) == -EAGAIN) {
                usleep(5000);
            }
            snd_pcm_prepare(pcm_);
        } else if (n == -EAGAIN) {
            snd_pcm_wait(pcm_, 50);
        } else if (n == -ENODEV) {
            deviceLost_ = true;
            break; // USB DAC unplugged cleanly
        } else {
            break;
        }
    }

    return writtenTotal;
}

void AlsaOutput::pause(bool paused) {
    if (!pcm_) return;
    if (snd_pcm_pause(pcm_, paused ? 1 : 0) < 0 && paused) {
        snd_pcm_drop(pcm_);
        snd_pcm_prepare(pcm_);
    }
}

void AlsaOutput::drain() {
    if (!pcm_) return;
    snd_pcm_drain(pcm_);
    snd_pcm_prepare(pcm_);
}

void AlsaOutput::flush() {
    if (!pcm_) return;
    snd_pcm_drop(pcm_);
    snd_pcm_prepare(pcm_);
}

void AlsaOutput::close() {
    closeHardwareMixer();
    if (pcm_) {
        snd_pcm_drop(pcm_);
        snd_pcm_close(pcm_);
        pcm_ = nullptr;
    }
    actualFormat_ = {};
    latencyMs_ = 0.0;
    activeCardIndex_ = -1;
    deviceLost_ = false;
}

} // namespace harmonious
