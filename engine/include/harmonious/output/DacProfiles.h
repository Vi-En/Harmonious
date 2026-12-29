#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace harmonious {

struct DacProfile {
    std::string usbVidPid;             // e.g. "2fc6:f823" (empty for non-USB)
    std::string modelName;             // e.g. "Fosi Audio DS1"
    std::string dacChip;               // e.g. "ES9038Q2M"
    std::string transport;             // e.g. "UAC2 Async"
    std::string notes;                 // concise technical notes
    uint32_t maxPcmRate = 192000;
    bool supportsNativeDsd = false;
    bool preferHardwareVolume = false;
    std::string preferredMixerControl; // e.g. "PCM"
    bool isKnownProfile = false;
};

namespace dac {

const std::vector<DacProfile>& knownProfiles();
bool lookupByVidPid(const std::string& vidPid, DacProfile& out);
DacProfile detectAlsaCardProfile(int cardIndex);

} // namespace dac

} // namespace harmonious
