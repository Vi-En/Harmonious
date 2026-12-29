#include "harmonious/dsp/AutoEqParser.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <regex>
#include <sstream>

namespace harmonious {

namespace {

std::string toUpper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool parseFilterType(const std::string& code, FilterType& out) {
    const std::string u = toUpper(code);
    if (u == "PK" || u == "PEQ") { out = FilterType::Peaking; return true; }
    if (u == "LS" || u == "LSC") { out = FilterType::LowShelf; return true; }
    if (u == "HS" || u == "HSC") { out = FilterType::HighShelf; return true; }
    if (u == "LP" || u == "LPQ") { out = FilterType::LowPass; return true; }
    if (u == "HP" || u == "HPQ") { out = FilterType::HighPass; return true; }
    if (u == "BP")               { out = FilterType::BandPass; return true; }
    if (u == "NO")               { out = FilterType::Notch; return true; }
    if (u == "AP")               { out = FilterType::AllPass; return true; }
    return false;
}

} // namespace

bool AutoEqParser::parseText(const std::string& text, ParametricEqConfig& out, std::string* error) {
    ParametricEqConfig result;
    result.enabled = true;

    const std::regex rePreamp(R"(^\s*Preamp\s*:\s*([+-]?\d+(?:\.\d+)?)\s*(?:dB)?)", std::regex::icase);
    const std::regex reChannel(R"(^\s*Channel\s*:\s*(.+)$)", std::regex::icase);
    const std::regex reFilter(R"(^\s*Filter\s*\d*\s*:\s*(ON|OFF)\s+([A-Za-z]+)\s+Fc\s+(\d+(?:\.\d+)?)\s*(?:Hz)?(.*)$)",
                              std::regex::icase);
    const std::regex reGain(R"(Gain\s+([+-]?\d+(?:\.\d+)?)\s*(?:dB)?)", std::regex::icase);
    const std::regex reQ(R"(Q\s+(\d+(?:\.\d+)?))", std::regex::icase);

    std::istringstream iss(text);
    std::string line;
    bool foundAny = false;
    EqChannel currentChannel = EqChannel::Stereo;

    while (std::getline(iss, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;

        std::smatch m;
        if (std::regex_search(line, m, reChannel)) {
            const std::string chStr = toUpper(trim(m[1].str()));
            if (chStr == "L" || chStr == "LEFT") currentChannel = EqChannel::Left;
            else if (chStr == "R" || chStr == "RIGHT") currentChannel = EqChannel::Right;
            else currentChannel = EqChannel::Stereo;
            continue;
        }

        if (std::regex_search(line, m, rePreamp)) {
            result.preampDb = std::clamp(std::stod(m[1].str()), -36.0, 24.0);
            foundAny = true;
            continue;
        }

        if (std::regex_search(line, m, reFilter)) {
            if (result.bands.size() >= kMaxEqBands) continue;
            EqBandConfig band;
            band.enabled = (toUpper(m[1].str()) == "ON");
            band.channel = currentChannel;
            if (!parseFilterType(m[2].str(), band.type)) {
                continue;
            }
            band.freqHz = std::clamp(std::stod(m[3].str()), 5.0, 40000.0);
            const std::string rest = m[4].str();
            std::smatch mg, mq;
            if (std::regex_search(rest, mg, reGain)) {
                band.gainDb = std::clamp(std::stod(mg[1].str()), -24.0, 24.0);
            }
            if (std::regex_search(rest, mq, reQ)) {
                band.q = std::clamp(std::stod(mq[1].str()), 0.05, 40.0);
            } else if (band.type == FilterType::LowShelf || band.type == FilterType::HighShelf) {
                band.q = 0.707;
            }
            result.bands.push_back(band);
            foundAny = true;
        }
    }

    if (!foundAny) {
        if (error) *error = "No EqualizerAPO/AutoEQ Preamp or Filter lines found.";
        return false;
    }

    out = std::move(result);
    return true;
}

bool AutoEqParser::parseFile(const std::string& path, ParametricEqConfig& out, std::string* error) {
    std::ifstream ifs(path);
    if (!ifs) {
        if (error) *error = "Could not open file: " + path;
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return parseText(oss.str(), out, error);
}

std::string AutoEqParser::exportText(const ParametricEqConfig& config, const std::string& title) {
    std::ostringstream oss;
    oss << std::fixed;
    if (!title.empty()) {
        oss << "# " << title << "\n";
    }
    oss << "Preamp: " << std::setprecision(2) << config.preampDb << " dB\n";
    auto emitFilter = [&](size_t idx, const EqBandConfig& b) {
        oss << "Filter " << idx << ": "
            << (b.enabled ? "ON" : "OFF") << " "
            << filterTypeApoCode(b.type) << " "
            << "Fc " << std::setprecision(1) << b.freqHz << " Hz "
            << "Gain " << std::setprecision(2) << b.gainDb << " dB "
            << "Q " << std::setprecision(3) << b.q << "\n";
    };
    bool hasSplit = false;
    for (const auto& b : config.bands) {
        if (b.channel == EqChannel::Left || b.channel == EqChannel::Right) { hasSplit = true; break; }
    }
    if (!hasSplit) {
        for (size_t i = 0; i < config.bands.size() && i < kMaxEqBands; ++i) {
            emitFilter(i + 1, config.bands[i]);
        }
    } else {
        size_t idx = 1;
        oss << "Channel: ALL\n";
        for (const auto& b : config.bands) {
            if (b.channel == EqChannel::Stereo) emitFilter(idx++, b);
        }
        bool anyL = false, anyR = false;
        for (const auto& b : config.bands) {
            if (b.channel == EqChannel::Left) anyL = true;
            if (b.channel == EqChannel::Right) anyR = true;
        }
        if (anyL) {
            oss << "Channel: L\n";
            for (const auto& b : config.bands) if (b.channel == EqChannel::Left) emitFilter(idx++, b);
        }
        if (anyR) {
            oss << "Channel: R\n";
            for (const auto& b : config.bands) if (b.channel == EqChannel::Right) emitFilter(idx++, b);
        }
    }
    return oss.str();
}

bool AutoEqParser::exportFile(const std::string& path, const ParametricEqConfig& config,
                              const std::string& title, std::string* error) {
    std::ofstream ofs(path);
    if (!ofs) {
        if (error) *error = "Could not write file: " + path;
        return false;
    }
    ofs << exportText(config, title);
    return ofs.good();
}

std::vector<BuiltinEqPreset> AutoEqParser::builtinPresets() {
    std::vector<BuiltinEqPreset> presets;

    {
        BuiltinEqPreset p;
        p.name = "Flat (Reference)";
        p.description = "Bypassed neutral response";
        p.config.enabled = false;
        p.config.preampDb = 0.0;
        p.config.bands = {
            {true, FilterType::LowShelf,  80.0,   0.0, 0.707},
            {true, FilterType::Peaking,   250.0,  0.0, 1.0},
            {true, FilterType::Peaking,   1000.0, 0.0, 1.0},
            {true, FilterType::Peaking,   4000.0, 0.0, 1.4},
            {true, FilterType::HighShelf, 10000.0,0.0, 0.707},
        };
        presets.push_back(std::move(p));
    }

    {
        BuiltinEqPreset p;
        p.name = "Harman Over-Ear 2018";
        p.description = "Gentle sub-bass shelf and airy upper-mid presence";
        p.config.enabled = true;
        p.config.preampDb = -4.5;
        p.config.bands = {
            {true, FilterType::LowShelf,  105.0,  4.0, 0.707},
            {true, FilterType::Peaking,   220.0, -1.2, 1.1},
            {true, FilterType::Peaking,   1800.0, 1.5, 1.6},
            {true, FilterType::Peaking,   3200.0, 2.5, 2.0},
            {true, FilterType::HighShelf, 10000.0,1.2, 0.707},
        };
        presets.push_back(std::move(p));
    }

    {
        BuiltinEqPreset p;
        p.name = "Bass Boost (Clean Sub)";
        p.description = "Focused low-end lift without muddying vocals";
        p.config.enabled = true;
        p.config.preampDb = -5.5;
        p.config.bands = {
            {true, FilterType::LowShelf,  90.0,   5.0, 0.75},
            {true, FilterType::Peaking,   260.0, -1.5, 1.4},
            {true, FilterType::HighShelf, 12000.0,0.5, 0.707},
        };
        presets.push_back(std::move(p));
    }

    {
        BuiltinEqPreset p;
        p.name = "Vocal Presence";
        p.description = "Forward midrange articulation for acoustic & vocals";
        p.config.enabled = true;
        p.config.preampDb = -3.0;
        p.config.bands = {
            {true, FilterType::LowShelf,  120.0, -1.5, 0.707},
            {true, FilterType::Peaking,   1500.0, 2.0, 1.2},
            {true, FilterType::Peaking,   3000.0, 2.5, 1.8},
            {true, FilterType::Peaking,   6500.0,-1.0, 3.0},
        };
        presets.push_back(std::move(p));
    }

    {
        BuiltinEqPreset p;
        p.name = "Studio Warm";
        p.description = "Subtle analog tilt easing treble fatigue";
        p.config.enabled = true;
        p.config.preampDb = -2.5;
        p.config.bands = {
            {true, FilterType::LowShelf,  140.0,  2.2, 0.65},
            {true, FilterType::Peaking,   3200.0,-1.8, 1.5},
            {true, FilterType::HighShelf, 9000.0,-2.0, 0.707},
        };
        presets.push_back(std::move(p));
    }

    {
        BuiltinEqPreset p;
        p.name = "Late Night Loudness";
        p.description = "Equal-loudness contour for low listening volumes";
        p.config.enabled = true;
        p.config.preampDb = -6.0;
        p.config.bands = {
            {true, FilterType::LowShelf,  95.0,   5.5, 0.7},
            {true, FilterType::Peaking,   1000.0,-1.0, 0.8},
            {true, FilterType::HighShelf, 8000.0, 3.5, 0.7},
        };
        presets.push_back(std::move(p));
    }

    // Curated offline Headphone FRC Preset Bank
    auto addFrc = [&](const char* name, const char* desc, double preamp, std::vector<EqBandConfig> bands) {
        BuiltinEqPreset p;
        p.name = name;
        p.description = desc;
        p.config.enabled = true;
        p.config.preampDb = preamp;
        p.config.bands = std::move(bands);
        presets.push_back(std::move(p));
    };

    addFrc("HD 600 (Harman FRC)", "Sennheiser HD 600 sub-bass extension & treble polish", -5.8, {
        {true, FilterType::LowShelf, 105.0, 5.5, 0.71},
        {true, FilterType::Peaking,  195.0,-1.3, 0.90},
        {true, FilterType::Peaking, 3350.0,-2.1, 2.20},
        {true, FilterType::Peaking, 5800.0, 1.8, 3.00},
        {true, FilterType::HighShelf,10000.0,1.2, 0.71},
    });
    addFrc("HD 650 (Harman FRC)", "Sennheiser HD 650 veil lift & linear sub-bass", -5.6, {
        {true, FilterType::LowShelf, 105.0, 5.3, 0.71},
        {true, FilterType::Peaking,  240.0,-1.8, 1.10},
        {true, FilterType::Peaking, 4400.0, 2.2, 2.50},
        {true, FilterType::HighShelf,9500.0, 2.0, 0.71},
    });
    addFrc("HD 800 S (Harman FRC)", "Sennheiser HD 800 S 6 kHz tamer & sub-bass warmth", -5.5, {
        {true, FilterType::LowShelf, 105.0, 5.5, 0.71},
        {true, FilterType::Peaking,  165.0,-1.4, 1.40},
        {true, FilterType::Peaking, 2100.0, 2.4, 1.90},
        {true, FilterType::Peaking, 5850.0,-4.2, 4.00},
        {true, FilterType::HighShelf,10000.0,-1.5, 0.71},
    });
    addFrc("Sundara (Harman FRC)", "HiFiMAN Sundara planar sub-bass & upper-mid balance", -4.8, {
        {true, FilterType::LowShelf, 105.0, 4.6, 0.71},
        {true, FilterType::Peaking, 2000.0, 2.1, 2.20},
        {true, FilterType::Peaking, 4200.0,-1.6, 3.10},
        {true, FilterType::Peaking, 8500.0,-2.0, 4.00},
    });
    addFrc("DT 770 Pro (Harman FRC)", "Beyerdynamic DT 770 Pro treble smoothing & mid clarity", -6.0, {
        {true, FilterType::LowShelf, 105.0, 2.2, 0.71},
        {true, FilterType::Peaking,  210.0,-3.2, 1.60},
        {true, FilterType::Peaking, 3800.0, 2.8, 2.20},
        {true, FilterType::Peaking, 8500.0,-5.0, 3.80},
    });
    addFrc("DT 1990 Pro (Harman FRC)", "Beyerdynamic DT 1990 Pro 8 kHz peak tame", -5.2, {
        {true, FilterType::LowShelf, 105.0, 3.5, 0.71},
        {true, FilterType::Peaking,  220.0,-1.5, 1.30},
        {true, FilterType::Peaking, 8000.0,-5.5, 4.20},
    });
    addFrc("ATH-M50x (Harman FRC)", "Audio-Technica M50x mid-bass & treble balance", -4.5, {
        {true, FilterType::Peaking,  160.0,-3.5, 1.30},
        {true, FilterType::Peaking,  850.0, 1.6, 1.60},
        {true, FilterType::Peaking, 4100.0,-2.4, 3.00},
        {true, FilterType::HighShelf,10000.0,-2.0, 0.71},
    });
    addFrc("AKG K371 (Reference)", "Minor upper-mid & sub-bass refinement", -2.2, {
        {true, FilterType::Peaking,  180.0,-1.2, 1.80},
        {true, FilterType::Peaking, 4200.0, 2.0, 2.80},
        {true, FilterType::HighShelf,11000.0,1.2, 0.71},
    });
    addFrc("WH-1000XM4 (Harman FRC)", "Sony WH-1000XM4 bass cleanup & vocal lift", -5.0, {
        {true, FilterType::LowShelf, 105.0,-2.2, 0.71},
        {true, FilterType::Peaking,  210.0,-4.2, 1.10},
        {true, FilterType::Peaking, 2500.0, 2.8, 1.80},
        {true, FilterType::Peaking, 4000.0, 3.2, 2.20},
        {true, FilterType::HighShelf,10000.0,2.5, 0.71},
    });
    addFrc("Blessing 3 (Harman IEM)", "Moondrop Blessing 3 subtle bass warmth", -3.0, {
        {true, FilterType::LowShelf, 115.0, 2.8, 0.75},
        {true, FilterType::Peaking, 1400.0,-1.2, 2.00},
        {true, FilterType::Peaking, 6200.0,-1.5, 3.50},
    });

    // Extended AutoEQ Over-Ear & On-Ear Bank (Sennheiser, Beyerdynamic, HiFiMAN, Focal, Audeze, AKG, Audio-Technica, Sony, Apple, Bose, Philips, Meze, Koss, Dan Clark, Grado)
    addFrc("HD 560S (Harman FRC)", "Sennheiser HD 560S sub-bass fill & 4.5 kHz tame", -4.6, {
        {true, FilterType::LowShelf, 105.0, 4.4, 0.71}, {true, FilterType::Peaking, 4500.0,-2.6, 3.20},
        {true, FilterType::Peaking, 1750.0, 1.3, 1.80}, {true, FilterType::HighShelf,10000.0,-1.0, 0.71},
    });
    addFrc("HD 6XX (Harman FRC)", "Massdrop x Sennheiser HD 6XX sub-bass & air", -5.5, {
        {true, FilterType::LowShelf, 105.0, 5.2, 0.71}, {true, FilterType::Peaking, 240.0,-1.7, 1.10},
        {true, FilterType::Peaking, 4400.0, 2.0, 2.40}, {true, FilterType::HighShelf,9500.0, 1.8, 0.71},
    });
    addFrc("HD 660S2 (Harman FRC)", "Sennheiser HD 660S2 bass balance & presence", -4.2, {
        {true, FilterType::LowShelf, 105.0, 3.8, 0.71}, {true, FilterType::Peaking, 210.0,-1.5, 1.20},
        {true, FilterType::Peaking, 3900.0, 2.2, 2.10}, {true, FilterType::Peaking, 5800.0,-1.8, 3.50},
    });
    addFrc("HD 58X Jubilee (Harman FRC)", "Sennheiser HD 58X clarity & sub extension", -4.8, {
        {true, FilterType::LowShelf, 105.0, 4.5, 0.71}, {true, FilterType::Peaking, 230.0,-1.9, 1.10},
        {true, FilterType::Peaking, 4500.0, 2.2, 2.60}, {true, FilterType::Peaking, 6200.0,-1.6, 3.20},
    });
    addFrc("HD 599 (Harman FRC)", "Sennheiser HD 599 mid-bass cleanup", -4.4, {
        {true, FilterType::LowShelf, 105.0, 3.6, 0.71}, {true, FilterType::Peaking, 220.0,-3.2, 1.00},
        {true, FilterType::Peaking, 3600.0, 2.2, 2.00}, {true, FilterType::HighShelf,10000.0,1.5, 0.71},
    });
    addFrc("HD 800 (Harman FRC)", "Sennheiser HD 800 classic 6 kHz peak reduction", -5.8, {
        {true, FilterType::LowShelf, 105.0, 5.6, 0.71}, {true, FilterType::Peaking, 2000.0, 2.3, 1.80},
        {true, FilterType::Peaking, 6000.0,-5.4, 3.90}, {true, FilterType::HighShelf,10000.0,-1.8, 0.71},
    });
    addFrc("HD 620S (Harman FRC)", "Sennheiser HD 620S closed-back linear", -3.4, {
        {true, FilterType::LowShelf, 105.0, 1.8, 0.71}, {true, FilterType::Peaking, 320.0,-1.6, 1.50},
        {true, FilterType::Peaking, 4100.0, 2.1, 2.40}, {true, FilterType::Peaking, 8200.0,-1.8, 3.50},
    });
    addFrc("Edition XS (Harman FRC)", "HiFiMAN Edition XS upper-mid fill", -4.8, {
        {true, FilterType::LowShelf, 105.0, 4.5, 0.71}, {true, FilterType::Peaking, 1750.0, 3.2, 1.90},
        {true, FilterType::Peaking, 3800.0,-1.6, 3.00}, {true, FilterType::HighShelf,9500.0,-1.8, 0.71},
    });
    addFrc("Ananda (Harman FRC)", "HiFiMAN Ananda planar balance", -4.5, {
        {true, FilterType::LowShelf, 105.0, 4.2, 0.71}, {true, FilterType::Peaking, 1850.0, 2.2, 2.10},
        {true, FilterType::Peaking, 8200.0,-2.4, 4.00},
    });
    addFrc("Arya Stealth (Harman FRC)", "HiFiMAN Arya Stealth treble refinement", -4.4, {
        {true, FilterType::LowShelf, 105.0, 4.0, 0.71}, {true, FilterType::Peaking, 1800.0, 1.8, 2.00},
        {true, FilterType::Peaking, 5800.0,-2.1, 3.60}, {true, FilterType::HighShelf,10000.0,-1.5, 0.71},
    });
    addFrc("HE400se (Harman FRC)", "HiFiMAN HE400se sub-bass lift & 2 kHz fill", -5.2, {
        {true, FilterType::LowShelf, 105.0, 5.0, 0.71}, {true, FilterType::Peaking, 1900.0, 2.8, 2.00},
        {true, FilterType::Peaking, 4400.0,-2.0, 3.10}, {true, FilterType::Peaking, 8500.0,-2.6, 3.80},
    });
    addFrc("DT 990 Pro (Harman FRC)", "Beyerdynamic DT 990 Pro treble tamer", -6.2, {
        {true, FilterType::LowShelf, 105.0, 4.8, 0.71}, {true, FilterType::Peaking, 190.0,-2.8, 1.20},
        {true, FilterType::Peaking, 3600.0, 2.2, 2.40}, {true, FilterType::Peaking, 8200.0,-6.5, 3.80},
    });
    addFrc("DT 880 Pro (Harman FRC)", "Beyerdynamic DT 880 Pro linear extension", -5.0, {
        {true, FilterType::LowShelf, 105.0, 4.6, 0.71}, {true, FilterType::Peaking, 6200.0,-3.2, 3.50},
        {true, FilterType::HighShelf,9500.0,-2.2, 0.71},
    });
    addFrc("DT 700 Pro X (Harman FRC)", "Beyerdynamic DT 700 Pro X closed studio", -3.8, {
        {true, FilterType::Peaking, 180.0,-2.0, 1.40}, {true, FilterType::Peaking, 3800.0, 2.6, 2.40},
        {true, FilterType::Peaking, 7500.0,-2.2, 3.60},
    });
    addFrc("DT 900 Pro X (Harman FRC)", "Beyerdynamic DT 900 Pro X open studio", -4.2, {
        {true, FilterType::LowShelf, 105.0, 3.8, 0.71}, {true, FilterType::Peaking, 3900.0, 2.1, 2.50},
        {true, FilterType::Peaking, 6800.0,-3.0, 3.80},
    });
    addFrc("AKG K702 (Harman FRC)", "AKG K702 sub-bass & 2 kHz smoothing", -5.6, {
        {true, FilterType::LowShelf, 105.0, 5.4, 0.71}, {true, FilterType::Peaking, 2100.0,-2.8, 2.60},
        {true, FilterType::Peaking, 7200.0,-2.2, 3.50},
    });
    addFrc("AKG K712 Pro (Harman FRC)", "AKG K712 Pro mid clarity & bass control", -4.8, {
        {true, FilterType::LowShelf, 105.0, 4.2, 0.71}, {true, FilterType::Peaking, 220.0,-2.0, 1.30},
        {true, FilterType::Peaking, 2100.0,-2.5, 2.40}, {true, FilterType::Peaking, 4100.0, 2.2, 2.50},
    });
    addFrc("AKG K612 Pro (Harman FRC)", "AKG K612 Pro neutral reference", -4.6, {
        {true, FilterType::LowShelf, 105.0, 4.4, 0.71}, {true, FilterType::Peaking, 2200.0,-1.6, 2.80},
        {true, FilterType::Peaking, 6400.0,-1.8, 3.50},
    });
    addFrc("AKG K361 (Reference)", "AKG K361 gentle upper-mid polish", -2.0, {
        {true, FilterType::Peaking, 180.0,-0.8, 1.60}, {true, FilterType::Peaking, 4100.0, 1.8, 2.50},
        {true, FilterType::HighShelf,10000.0,1.0, 0.71},
    });
    addFrc("ATH-R70x (Harman FRC)", "Audio-Technica R70x sub extension & air", -5.2, {
        {true, FilterType::LowShelf, 105.0, 5.0, 0.71}, {true, FilterType::Peaking, 210.0,-1.8, 1.10},
        {true, FilterType::Peaking, 4200.0, 1.8, 2.50}, {true, FilterType::HighShelf,10000.0,1.4, 0.71},
    });
    addFrc("ATH-M40x (Harman FRC)", "Audio-Technica M40x mid-bass tame", -4.2, {
        {true, FilterType::Peaking, 145.0,-2.8, 1.30}, {true, FilterType::Peaking, 2600.0, 1.8, 2.00},
        {true, FilterType::Peaking, 8000.0,-2.5, 3.20},
    });
    addFrc("Focal Clear (Harman FRC)", "Focal Clear sub-bass & metallic tame", -4.0, {
        {true, FilterType::LowShelf, 105.0, 3.8, 0.71}, {true, FilterType::Peaking, 1300.0,-1.8, 2.40},
        {true, FilterType::Peaking, 5800.0,-2.4, 3.50}, {true, FilterType::HighShelf,10000.0,1.0, 0.71},
    });
    addFrc("Focal Utopia (Harman FRC)", "Focal Utopia reference balance", -4.2, {
        {true, FilterType::LowShelf, 105.0, 4.0, 0.71}, {true, FilterType::Peaking, 1400.0,-1.6, 2.20},
        {true, FilterType::Peaking, 6000.0,-2.8, 3.80},
    });
    addFrc("Focal Elegia (Harman FRC)", "Focal Elegia closed-back presence", -4.8, {
        {true, FilterType::LowShelf, 105.0, 4.4, 0.71}, {true, FilterType::Peaking, 850.0,-2.2, 2.00},
        {true, FilterType::Peaking, 3600.0, 3.2, 2.20}, {true, FilterType::Peaking, 8000.0,-2.0, 3.50},
    });
    addFrc("Audeze LCD-2C (Harman FRC)", "Audeze LCD-2 Classic upper-mid restoration", -5.8, {
        {true, FilterType::LowShelf, 105.0, 3.8, 0.71}, {true, FilterType::Peaking, 1000.0,-2.0, 1.80},
        {true, FilterType::Peaking, 3600.0, 5.5, 1.90}, {true, FilterType::HighShelf,9000.0, 1.8, 0.71},
    });
    addFrc("Audeze LCD-X (Harman FRC)", "Audeze LCD-X 2021 studio linearity", -5.4, {
        {true, FilterType::LowShelf, 105.0, 4.0, 0.71}, {true, FilterType::Peaking, 1100.0,-1.8, 1.80},
        {true, FilterType::Peaking, 3800.0, 4.8, 2.00}, {true, FilterType::Peaking, 5800.0,-2.2, 3.60},
    });
    addFrc("Audeze Maxwell (Reference)", "Audeze Maxwell flat planar tuning", -2.0, {
        {true, FilterType::Peaking, 180.0,-0.8, 1.50}, {true, FilterType::Peaking, 3400.0, 1.2, 2.20},
        {true, FilterType::Peaking, 8500.0,-1.2, 3.50},
    });
    addFrc("Philips SHP9500 (Harman FRC)", "Philips SHP9500 sub-bass & 5.5 kHz tame", -5.8, {
        {true, FilterType::LowShelf, 105.0, 5.6, 0.71}, {true, FilterType::Peaking, 5500.0,-3.4, 3.50},
        {true, FilterType::HighShelf,10000.0,-1.8, 0.71},
    });
    addFrc("Philips Fidelio X2HR (Harman FRC)", "Philips X2HR bass tightening & vocal lift", -4.5, {
        {true, FilterType::Peaking, 175.0,-2.8, 1.10}, {true, FilterType::Peaking, 3400.0, 2.6, 2.10},
        {true, FilterType::Peaking, 5600.0,-2.8, 3.50},
    });
    addFrc("Koss Porta Pro (Harman FRC)", "Koss Porta Pro clarity & mud reduction", -5.0, {
        {true, FilterType::LowShelf, 105.0, 2.0, 0.71}, {true, FilterType::Peaking, 210.0,-3.8, 1.10},
        {true, FilterType::Peaking, 3600.0, 3.8, 2.00}, {true, FilterType::HighShelf,9000.0, 2.5, 0.71},
    });
    addFrc("Koss KSC75 (Harman FRC)", "Koss KSC75 sub-bass extension", -5.6, {
        {true, FilterType::LowShelf, 105.0, 5.5, 0.71}, {true, FilterType::Peaking, 3500.0,-1.6, 2.50},
        {true, FilterType::Peaking, 6200.0,-2.2, 3.50},
    });
    addFrc("Meze 99 Classics (Harman FRC)", "Meze 99 Classics warm bass cleanup", -5.8, {
        {true, FilterType::Peaking, 165.0,-5.4, 0.90}, {true, FilterType::Peaking, 1200.0, 1.8, 1.60},
        {true, FilterType::Peaking, 3600.0, 3.6, 2.00}, {true, FilterType::HighShelf,9500.0, 1.8, 0.71},
    });
    addFrc("Meze 109 Pro (Harman FRC)", "Meze 109 Pro treble smooth & low balance", -4.2, {
        {true, FilterType::Peaking, 190.0,-1.8, 1.20}, {true, FilterType::Peaking, 3400.0, 2.2, 2.20},
        {true, FilterType::Peaking, 8200.0,-3.2, 3.60},
    });
    addFrc("WH-1000XM5 (Harman FRC)", "Sony WH-1000XM5 ANC bass trim & air", -5.2, {
        {true, FilterType::LowShelf, 105.0,-2.6, 0.71}, {true, FilterType::Peaking, 220.0,-3.8, 1.10},
        {true, FilterType::Peaking, 2600.0, 2.8, 1.80}, {true, FilterType::Peaking, 4800.0, 3.0, 2.20},
        {true, FilterType::HighShelf,10000.0,2.2, 0.71},
    });
    addFrc("MDR-7506 (Harman FRC)", "Sony MDR-7506 studio treble control", -5.0, {
        {true, FilterType::Peaking, 250.0,-1.8, 1.30}, {true, FilterType::Peaking, 3200.0,-2.6, 2.20},
        {true, FilterType::Peaking, 8000.0,-3.8, 3.20},
    });
    addFrc("AirPods Max (Harman FRC)", "Apple AirPods Max presence lift & sub trim", -3.4, {
        {true, FilterType::LowShelf, 105.0,-1.4, 0.71}, {true, FilterType::Peaking, 2600.0, 2.6, 2.00},
        {true, FilterType::Peaking, 4200.0, 2.8, 2.40}, {true, FilterType::HighShelf,10000.0,1.4, 0.71},
    });
    addFrc("Bose QC45 (Harman FRC)", "Bose QuietComfort 45 treble smooth", -4.4, {
        {true, FilterType::Peaking, 220.0,-2.4, 1.20}, {true, FilterType::Peaking, 2800.0, 1.8, 1.90},
        {true, FilterType::Peaking, 7500.0,-3.5, 3.20},
    });
    addFrc("Bose QC Ultra (Harman FRC)", "Bose QC Ultra tonal balance", -4.0, {
        {true, FilterType::LowShelf, 105.0,-1.8, 0.71}, {true, FilterType::Peaking, 230.0,-2.6, 1.15},
        {true, FilterType::Peaking, 3100.0, 2.2, 2.00}, {true, FilterType::HighShelf,10000.0,1.5, 0.71},
    });
    addFrc("DCA Aeon 2 Noire (Reference)", "Dan Clark Aeon 2 Noire slight refinement", -2.4, {
        {true, FilterType::Peaking, 160.0,-1.4, 1.40}, {true, FilterType::Peaking, 3400.0, 1.6, 2.30},
        {true, FilterType::Peaking, 8000.0,-1.4, 3.50},
    });
    addFrc("Grado SR80x (Harman FRC)", "Grado SR80x 2 kHz peak tame & sub fill", -5.8, {
        {true, FilterType::LowShelf, 105.0, 5.5, 0.71}, {true, FilterType::Peaking, 2100.0,-4.6, 2.20},
        {true, FilterType::Peaking, 4800.0,-2.8, 3.00},
    });
    addFrc("FiiO FT1 (Harman FRC)", "FiiO FT1 closed wood mid-bass balance", -3.8, {
        {true, FilterType::Peaking, 165.0,-2.6, 1.20}, {true, FilterType::Peaking, 2900.0, 2.2, 2.00},
        {true, FilterType::Peaking, 6400.0,-1.8, 3.20},
    });
    addFrc("FiiO FT3 (Harman FRC)", "FiiO FT3 open dynamic linear", -4.4, {
        {true, FilterType::LowShelf, 105.0, 4.0, 0.71}, {true, FilterType::Peaking, 240.0,-1.5, 1.30},
        {true, FilterType::Peaking, 5200.0,-2.0, 3.00},
    });

    // Extended AutoEQ IEM Bank (Moondrop, Truthear, 7Hz, Letshuoer, Thieaudio, Kiwi Ears, Tangzu, Etymotic, Shure, Apple, Sony, Samsung)
    addFrc("Aria 2 (Harman IEM)", "Moondrop Aria 2 balanced warmth", -2.5, {
        {true, FilterType::LowShelf, 110.0, 1.8, 0.75}, {true, FilterType::Peaking, 2600.0, 1.0, 2.20},
        {true, FilterType::Peaking, 6500.0,-1.6, 3.60},
    });
    addFrc("Chu II (Harman IEM)", "Moondrop Chu II bass & treble balance", -2.8, {
        {true, FilterType::LowShelf, 110.0, 1.6, 0.75}, {true, FilterType::Peaking, 240.0,-1.4, 1.40},
        {true, FilterType::Peaking, 5800.0,-2.0, 3.50},
    });
    addFrc("Variations (Harman IEM)", "Moondrop Variations mid-bass tuck fill", -2.6, {
        {true, FilterType::Peaking, 190.0, 2.2, 1.20}, {true, FilterType::Peaking, 3600.0,-1.0, 2.50},
        {true, FilterType::HighShelf,10000.0,-1.0, 0.71},
    });
    addFrc("Kato (Harman IEM)", "Moondrop Kato neutral dynamic", -2.2, {
        {true, FilterType::LowShelf, 110.0, 1.8, 0.75}, {true, FilterType::Peaking, 3200.0,-1.0, 2.40},
        {true, FilterType::Peaking, 8000.0,-1.4, 3.60},
    });
    addFrc("Truthear Hexa (Harman IEM)", "Truthear Hexa sub-bass warmth & treble", -3.0, {
        {true, FilterType::LowShelf, 115.0, 2.6, 0.75}, {true, FilterType::Peaking, 3500.0,-1.0, 2.60},
        {true, FilterType::Peaking, 8200.0,-1.6, 3.80},
    });
    addFrc("Truthear Zero:RED (Harman IEM)", "Truthear Zero:RED subtle sub & presence", -2.2, {
        {true, FilterType::LowShelf, 105.0, 1.8, 0.75}, {true, FilterType::Peaking, 2800.0, 1.0, 2.20},
        {true, FilterType::HighShelf,10000.0,-0.8, 0.71},
    });
    addFrc("Truthear Nova (Harman IEM)", "Truthear Nova mid-bass warmth", -2.0, {
        {true, FilterType::Peaking, 200.0, 1.5, 1.30}, {true, FilterType::Peaking, 3400.0,-1.0, 2.50},
    });
    addFrc("7Hz Timeless (Harman IEM)", "7Hz Timeless planar treble tame", -3.4, {
        {true, FilterType::Peaking, 190.0,-1.8, 1.40}, {true, FilterType::Peaking, 3200.0, 1.8, 2.20},
        {true, FilterType::Peaking, 8200.0,-2.6, 3.80},
    });
    addFrc("7Hz Zero 2 (Harman IEM)", "7Hz Salnotes Zero 2 balanced tuning", -2.2, {
        {true, FilterType::Peaking, 210.0,-1.4, 1.30}, {true, FilterType::Peaking, 3500.0, 1.2, 2.20},
        {true, FilterType::Peaking, 7800.0,-1.2, 3.60},
    });
    addFrc("Letshuoer S12 Pro (Harman IEM)", "Letshuoer S12 Pro planar treble smooth", -3.8, {
        {true, FilterType::Peaking, 200.0,-1.8, 1.30}, {true, FilterType::Peaking, 2800.0, 1.6, 2.20},
        {true, FilterType::Peaking, 8200.0,-3.2, 3.80},
    });
    addFrc("Thieaudio Monarch Mk3 (Reference)", "Thieaudio Monarch Mk3 subtle balance", -2.0, {
        {true, FilterType::Peaking, 220.0,-1.0, 1.40}, {true, FilterType::Peaking, 3500.0,-1.0, 2.50},
        {true, FilterType::HighShelf,11000.0,-1.2, 0.71},
    });
    addFrc("Thieaudio Hype 4 (Reference)", "Thieaudio Hype 4 mid-bass control", -2.4, {
        {true, FilterType::Peaking, 180.0,-1.8, 1.30}, {true, FilterType::Peaking, 3200.0, 1.2, 2.20},
    });
    addFrc("Kiwi Ears Cadenza (Harman IEM)", "Kiwi Ears Cadenza clarity & bass trim", -2.6, {
        {true, FilterType::Peaking, 210.0,-1.8, 1.30}, {true, FilterType::Peaking, 4000.0, 1.4, 2.50},
        {true, FilterType::Peaking, 8000.0,-1.6, 3.50},
    });
    addFrc("Kiwi Ears Orchestra Lite (Harman IEM)", "Kiwi Ears Orchestra Lite sub extension", -3.2, {
        {true, FilterType::LowShelf, 110.0, 3.0, 0.75}, {true, FilterType::Peaking, 2800.0, 1.4, 2.20},
        {true, FilterType::HighShelf,10000.0,1.2, 0.71},
    });
    addFrc("Tangzu Wan'er SG (Harman IEM)", "Tangzu Wan'er SG vocal balance", -2.4, {
        {true, FilterType::Peaking, 200.0,-1.6, 1.30}, {true, FilterType::Peaking, 3800.0, 1.5, 2.30},
        {true, FilterType::Peaking, 7500.0,-1.2, 3.40},
    });
    addFrc("Etymotic ER2SE (Harman IEM)", "Etymotic ER2SE bass shelf & DF tame", -4.8, {
        {true, FilterType::LowShelf, 115.0, 4.6, 0.75}, {true, FilterType::Peaking, 2700.0,-2.4, 2.20},
        {true, FilterType::HighShelf,10000.0,1.2, 0.71},
    });
    addFrc("Etymotic ER4SR (Harman IEM)", "Etymotic ER4SR studio reference sub", -4.6, {
        {true, FilterType::LowShelf, 115.0, 4.4, 0.75}, {true, FilterType::Peaking, 2900.0,-2.2, 2.40},
        {true, FilterType::Peaking, 6000.0,-1.2, 3.20},
    });
    addFrc("Shure SE215 (Harman IEM)", "Shure SE215 presence lift & air", -4.5, {
        {true, FilterType::Peaking, 210.0,-2.2, 1.20}, {true, FilterType::Peaking, 3200.0, 3.8, 1.90},
        {true, FilterType::HighShelf,9500.0, 3.2, 0.71},
    });
    addFrc("Sony WF-1000XM5 (Harman IEM)", "Sony WF-1000XM5 midrange lift", -3.4, {
        {true, FilterType::Peaking, 210.0,-2.4, 1.20}, {true, FilterType::Peaking, 3000.0, 2.6, 2.00},
        {true, FilterType::HighShelf,10000.0,1.8, 0.71},
    });
    addFrc("Sony IER-M9 (Reference)", "Sony IER-M9 monitor polish", -2.2, {
        {true, FilterType::LowShelf, 110.0, 1.2, 0.75}, {true, FilterType::Peaking, 3200.0, 1.6, 2.20},
        {true, FilterType::HighShelf,10000.0,1.4, 0.71},
    });
    addFrc("AirPods Pro 2 (Harman IEM)", "Apple AirPods Pro 2 upper-mid clarity", -2.2, {
        {true, FilterType::Peaking, 210.0,-1.0, 1.40}, {true, FilterType::Peaking, 3200.0, 1.8, 2.20},
        {true, FilterType::HighShelf,10000.0,1.0, 0.71},
    });
    addFrc("Galaxy Buds2 Pro (Harman IEM)", "Samsung Galaxy Buds2 Pro treble smooth", -2.6, {
        {true, FilterType::Peaking, 190.0,-1.2, 1.40}, {true, FilterType::Peaking, 5800.0,-2.2, 3.50},
        {true, FilterType::HighShelf,10000.0,-1.4, 0.71},
    });
    addFrc("Sennheiser IE 600 (Harman IEM)", "Sennheiser IE 600 treble refinement", -3.2, {
        {true, FilterType::LowShelf, 115.0, 1.2, 0.75}, {true, FilterType::Peaking, 5800.0,-2.4, 3.40},
        {true, FilterType::Peaking, 8200.0,-2.2, 3.80},
    });
    addFrc("Sennheiser IE 200 (Harman IEM)", "Sennheiser IE 200 balanced bass & air", -2.6, {
        {true, FilterType::LowShelf, 115.0, 1.8, 0.75}, {true, FilterType::Peaking, 4800.0,-1.8, 3.20},
        {true, FilterType::Peaking, 8000.0,-1.4, 3.50},
    });
    addFrc("Dunu DaVinci (Reference)", "Dunu DaVinci mid-bass cleanup", -2.8, {
        {true, FilterType::Peaking, 185.0,-2.2, 1.20}, {true, FilterType::Peaking, 3400.0, 1.5, 2.20},
    });
    addFrc("Simgot EM6L (Harman IEM)", "Simgot EM6L smooth treble", -2.4, {
        {true, FilterType::Peaking, 210.0,-1.0, 1.40}, {true, FilterType::Peaking, 6200.0,-1.8, 3.40},
    });
    addFrc("Simgot EA500 LM (Harman IEM)", "Simgot EA500 LM upper-mid tame", -2.8, {
        {true, FilterType::Peaking, 240.0,-0.8, 1.50}, {true, FilterType::Peaking, 3800.0,-1.8, 2.80},
        {true, FilterType::Peaking, 6500.0,-2.0, 3.60},
    });
    addFrc("Kefine Delci (Harman IEM)", "Kefine Delci sub tighten & vocal air", -2.6, {
        {true, FilterType::Peaking, 175.0,-1.8, 1.30}, {true, FilterType::Peaking, 3400.0, 1.6, 2.20},
        {true, FilterType::HighShelf,10000.0,1.2, 0.71},
    });

    return presets;
}

} // namespace harmonious
