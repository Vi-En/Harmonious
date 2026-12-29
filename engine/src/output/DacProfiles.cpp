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

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) ++start;
    s.erase(0, start);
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
        // Fosi Audio
        {"2fc6:f823", "Fosi Audio DS1", "ES9038Q2M", "USB Audio Class 2.0 Async", "Balanced dongle DAC · Native DSD_U32_BE (DSD64–512) · ALSA hardware volume.", 768000, true, true, "PCM", true},
        {"2fc6:f824", "Fosi Audio DS2", "CS43131 ×2", "USB Audio Class 2.0 Async", "Dual Cirrus Logic dongle DAC · Native DSD · Hardware volume.", 384000, true, true, "PCM", true},
        {"2fc6:f821", "Fosi Audio K5 Pro", "AK4493 / CM6642", "USB Audio Class 2.0", "Desktop DAC/amp · PCM up to 192 kHz.", 192000, false, false, "PCM", true},
        {"2fc6:f825", "Fosi Audio SK02", "ES9039Q2M", "USB Audio Class 2.0 Async", "Desktop balanced DAC/amp · Native DSD · Hardware volume.", 384000, true, true, "PCM", true},
        // FiiO
        {"2972:0054", "FiiO KA1", "ES9281AC Pro", "USB Audio Class 2.0", "Compact dongle DAC · Native DSD.", 384000, true, true, "PCM", true},
        {"2972:0056", "FiiO KA3", "ES9038Q2M", "USB Audio Class 2.0 Async", "Balanced dongle DAC/amp · Native DSD · Hardware volume.", 768000, true, true, "PCM", true},
        {"2972:0058", "FiiO KA5", "CS43198 ×2", "USB Audio Class 2.0 Async", "Dual Cirrus Logic OLED dongle DAC · Native DSD.", 768000, true, true, "PCM", true},
        {"2972:0065", "FiiO KA13", "CS43131 ×2", "USB Audio Class 2.0 Async", "Desktop-mode USB DAC/amp · Native DSD · Hardware volume.", 384000, true, true, "PCM", true},
        {"2972:0069", "FiiO KA17", "ES9069Q ×2", "USB Audio Class 2.0 Async", "Dual flagship ESS dongle DAC/amp · XMOS XU316 · Native DSD.", 768000, true, true, "PCM", true},
        {"2972:0061", "FiiO K7", "AK4493SEQ ×2", "USB Audio Class 2.0 Async", "Balanced desktop THX AAA DAC/amp · Native DSD.", 384000, true, false, "PCM", true},
        {"2972:0064", "FiiO K11", "CS43198", "USB Audio Class 2.0 Async", "Slim desktop DAC/amp · Native DSD.", 384000, true, false, "PCM", true},
        {"2972:0055", "FiiO BTR7", "ES9219C ×2", "USB Audio Class 2.0 Async", "Bluetooth / USB DAC/amp · THX AAA-28.", 384000, true, true, "PCM", true},
        {"2972:0047", "FiiO BTR5", "ES9219C ×2", "USB Audio Class 2.0 Async", "Portable Bluetooth / USB DAC/amp.", 384000, true, true, "PCM", true},
        // Moondrop
        {"2fc6:f06c", "Moondrop Dawn Pro", "CS43131 ×2", "USB Audio Class 2.0 Async", "Dual CS43131 USB DAC · Native DSD · Hardware volume.", 384000, true, true, "PCM", true},
        {"2fc6:f068", "Moondrop MoonRiver 2", "CS43198 ×2", "USB Audio Class 2.0 Async", "Balanced flagship dongle DAC · Native DSD.", 384000, true, true, "PCM", true},
        {"2fc6:f06d", "Moondrop Dawn 4.4", "CS43131 ×2", "USB Audio Class 2.0 Async", "Fixed 4.4mm balanced dongle DAC.", 384000, true, true, "PCM", true},
        // Apple / Dongles
        {"05ac:110a", "Apple USB-C to 3.5mm", "Cirrus Logic 46L06", "USB Audio Class 2.0", "Low-noise dongle DAC · 24-bit / 48 kHz PCM · Hardware volume.", 48000, false, true, "Headphone", true},
        {"0d8c:0014", "Generic USB Audio Adapter", "CM108B", "USB Audio Class 1.0", "Standard USB audio class adapter.", 48000, false, true, "Speaker", true},
        // Qudelix
        {"0a12:4010", "Qudelix-5K", "ES9219C ×2", "USB Audio Class 2.0", "USB/Bluetooth PEQ DAC/amp · 24-bit / 96 kHz.", 96000, false, true, "PCM", true},
        // Topping (shared XMOS VID:PID 152a:8750 disambiguated via sysfs product name below)
        {"152a:8750", "Topping D10s / E30 / DX3 Pro+", "ESS / AKM (XMOS)", "USB Audio Class 2.0 Async", "Reference desktop DAC · Native DSD up to DSD256/512.", 768000, true, false, "PCM", true},
        {"152a:8751", "Topping E30 II / E50 / DX5", "AK4493S / ES9068AS", "USB Audio Class 2.0 Async", "Reference balanced desktop DAC · Native DSD512.", 768000, true, false, "PCM", true},
        {"152a:8752", "Topping D90 / D90SE", "AK4499 / ES9038PRO", "USB Audio Class 2.0 Async", "Flagship desktop reference DAC · Native DSD512.", 768000, true, false, "PCM", true},
        // SMSL (also uses XMOS Thesycon VID 152a)
        {"152a:85de", "SMSL SU-1 / C200 / DO100", "AK4493S / ES9038Q2M", "USB Audio Class 2.0 Async", "Desktop balanced DAC · XMOS XU316 · Native DSD512.", 768000, true, false, "PCM", true},
        {"152a:85df", "SMSL SU-9 / DO200", "ES9038PRO / ES9068AS", "USB Audio Class 2.0 Async", "Desktop flagship DAC · Native DSD512.", 768000, true, false, "PCM", true},
        // iFi Audio
        {"20b1:3008", "iFi Audio ZEN DAC", "Burr-Brown DSD1793", "USB Audio Class 2.0 Async", "Desktop True Native DSD DAC/amp · Direct ALSA hw: recommended.", 384000, true, false, "PCM", true},
        {"20b1:300a", "iFi Audio ZEN DAC V2 / Signature", "Burr-Brown DSD1793", "USB Audio Class 2.0 Async", "XMOS 16-core True Native DSD DAC/amp.", 384000, true, false, "PCM", true},
        {"20b1:3020", "iFi Audio Go Link", "ES9219MQ/Q", "USB Audio Class 2.0 Async", "Compact S-Balanced dongle DAC · Native DSD256.", 384000, true, true, "PCM", true},
        // Chord Electronics
        {"245f:0814", "Chord Mojo 2", "FPGA Pulse Array", "USB Audio Class 2.0 Async", "Portable FPGA DAC/amp · PCM 768 kHz / DSD256.", 768000, true, false, "PCM", true},
        {"245f:0815", "Chord Qutest", "FPGA Pulse Array", "USB Audio Class 2.0 Async", "Desktop galvanic-isolated FPGA DAC · PCM 768 kHz.", 768000, true, false, "PCM", true},
        // Schiit Audio
        {"30be:0101", "Schiit Modi+", "ES9018K2M", "USB Audio Class 2.0 Async (Unison)", "Unison USB desktop DAC · 32-bit / 192 kHz PCM.", 192000, false, false, "PCM", true},
        {"30be:0102", "Schiit Modius / Bifrost 2", "ESS / Multibit", "USB Audio Class 2.0 Async (Unison)", "Balanced Unison USB desktop DAC · 192 kHz PCM.", 192000, false, false, "PCM", true},
        // Hidizs / Shanling / Tanchjim / Tempotec
        {"2fc6:f001", "Hidizs S9 Pro", "ES9038Q2M", "USB Audio Class 2.0 Async", "Balanced dongle DAC · Native DSD512.", 768000, true, true, "PCM", true},
        {"3302:3030", "Shanling UA2 / UA3 / UA4", "ES9038Q2M / AK4493SEQ", "USB Audio Class 2.0 Async", "Portable balanced dongle DAC · Native DSD.", 768000, true, true, "PCM", true},
        {"2fc6:f070", "Tanchjim Space", "CS43131 ×2", "USB Audio Class 2.0 Async", "Ultra-low-noise dual CS43131 dongle DAC.", 768000, true, true, "PCM", true},
        {"2fc6:f811", "TempoTec Sonata HD Pro", "CS43131", "USB Audio Class 2.0 Async", "Low-cost reference dongle DAC · Hardware volume.", 384000, true, true, "PCM", true}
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
    const std::string sysProduct = trim(readTextFile("/sys/class/sound/card" + std::to_string(cardIndex) + "/device/product"));

    if (!usbid.empty()) {
        if (lookupByVidPid(usbid, prof)) {
            // Disambiguate shared XMOS/Thesycon VID:PIDs using the real USB iProduct descriptor.
            if (!sysProduct.empty() && (usbid == "152a:8750" || usbid == "152a:8751" || usbid == "152a:85de" || usbid.rfind("20b1:", 0) == 0)) {
                prof.modelName = sysProduct;
            }
            return prof;
        }
        prof.usbVidPid = usbid;
        prof.transport = "USB Audio";
        if (!sysProduct.empty()) prof.modelName = sysProduct;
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
        if (prof.modelName.empty()) {
            const auto nl = stream0.find('\n');
            if (nl != std::string::npos) {
                std::string firstLine = stream0.substr(0, nl);
                const auto colon = firstLine.find(" at usb-");
                if (colon != std::string::npos) firstLine = firstLine.substr(0, colon);
                prof.modelName = firstLine;
            }
        }
    }
    return prof;
}

} // namespace harmonious::dac
