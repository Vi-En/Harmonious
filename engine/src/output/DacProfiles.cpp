#include "harmonious/output/DacProfiles.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace harmonious::dac {

namespace {

std::string trimLower(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) ++start;
    s.erase(0, start);
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string readTextFile(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

} // namespace

const std::vector<DacProfile>& knownProfiles() {
    static const std::vector<DacProfile> kProfiles = {
        {
            "2fc6:f823",
            "Fosi Audio DS1",
            "ES9038Q2M",
            "USB Audio Class 2.0 Async",
            "Balanced 4.4mm / 3.5mm dongle DAC · Native DSD_U32_BE (DSD64–512) · ALSA hardware volume control.",
            768000,
            true,
            true,
            "PCM",
            true
        },
        {
            "2fc6:f824",
            "Fosi Audio DS2",
            "CS43131 ×2",
            "USB Audio Class 2.0 Async",
            "Dual Cirrus Logic dongle DAC · Native DSD · Hardware volume.",
            384000,
            true,
            true,
            "PCM",
            true
        },
        {
            "05ac:110a",
            "Apple USB-C to 3.5mm",
            "Cirrus Logic 46L06",
            "USB Audio Class 2.0",
            "Low-noise dongle DAC · 24-bit / 48 kHz PCM · Hardware volume.",
            48000,
            false,
            true,
            "Headphone",
            true
        },
        {
            "2972:0056",
            "FiiO KA3",
            "ES9038Q2M",
            "USB Audio Class 2.0 Async",
            "Portable balanced DAC/amp · Native DSD · Hardware volume.",
            768000,
            true,
            true,
            "PCM",
            true
        },
        {
            "2972:0065",
            "FiiO KA13",
            "CS43131 ×2",
            "USB Audio Class 2.0 Async",
            "Desktop-mode USB DAC/amp · Native DSD · Hardware volume.",
            384000,
            true,
            true,
            "PCM",
            true
        },
        {
            "20b1:3008",
            "iFi Audio ZEN DAC",
            "Burr-Brown DSD1793",
            "USB Audio Class 2.0 Async",
            "Desktop True Native DSD DAC/amp · Direct ALSA hw: recommended.",
            384000,
            true,
            false,
            "PCM",
            true
        },
        {
            "152a:8750",
            "Topping D10s / E30",
            "ES9038Q2M / AK4493",
            "USB Audio Class 2.0 Async (XMOS)",
            "Reference desktop DAC · Native DSD_U32_BE up to DSD256/512.",
            384000,
            true,
            false,
            "PCM",
            true
        },
        {
            "2fc6:f06c",
            "Moondrop Dawn Pro",
            "CS43131 ×2",
            "USB Audio Class 2.0 Async",
            "Dual CS43131 USB DAC · Native DSD · Hardware volume.",
            384000,
            true,
            true,
            "PCM",
            true
        }
    };
    return kProfiles;
}

bool lookupByVidPid(const std::string& vidPid, DacProfile& out) {
    const std::string key = trimLower(vidPid);
    if (key.empty()) return false;
    for (const auto& p : knownProfiles()) {
        if (trimLower(p.usbVidPid) == key) {
            out = p;
            return true;
        }
    }
    return false;
}

DacProfile detectAlsaCardProfile(int cardIndex) {
    DacProfile prof;
    if (cardIndex < 0) return prof;

    const std::string base = "/proc/asound/card" + std::to_string(cardIndex);
    const std::string usbid = trimLower(readTextFile(base + "/usbid"));
    if (!usbid.empty()) {
        if (lookupByVidPid(usbid, prof)) {
            return prof;
        }
        prof.usbVidPid = usbid;
        prof.transport = "USB Audio";
    }

    const std::string stream0 = readTextFile(base + "/stream0");
    if (!stream0.empty()) {
        if (stream0.find("ASYNC") != std::string::npos) {
            prof.transport = "USB Audio Class 2.0 Async";
        }
        if (stream0.find("DSD_U32_BE") != std::string::npos || stream0.find("DSD_U32_LE") != std::string::npos) {
            prof.supportsNativeDsd = true;
        }
        for (uint32_t r : {768000u, 705600u, 384000u, 352800u, 192000u, 176400u, 96000u, 88200u, 48000u, 44100u}) {
            if (stream0.find(std::to_string(r)) != std::string::npos) {
                prof.maxPcmRate = r;
                break;
            }
        }
        const auto nl = stream0.find('\n');
        if (nl != std::string::npos) {
            std::string firstLine = stream0.substr(0, nl);
            const auto colon = firstLine.find(" at usb-");
            if (colon != std::string::npos) firstLine = firstLine.substr(0, colon);
            prof.modelName = firstLine;
        }
    }
    return prof;
}

} // namespace harmonious::dac
