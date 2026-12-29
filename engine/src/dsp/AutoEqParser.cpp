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
    const std::regex reFilter(R"(^\s*Filter\s*\d*\s*:\s*(ON|OFF)\s+([A-Za-z]+)\s+Fc\s+(\d+(?:\.\d+)?)\s*(?:Hz)?(.*)$)",
                              std::regex::icase);
    const std::regex reGain(R"(Gain\s+([+-]?\d+(?:\.\d+)?)\s*(?:dB)?)", std::regex::icase);
    const std::regex reQ(R"(Q\s+(\d+(?:\.\d+)?))", std::regex::icase);

    std::istringstream iss(text);
    std::string line;
    bool foundAny = false;

    while (std::getline(iss, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;

        std::smatch m;
        if (std::regex_search(line, m, rePreamp)) {
            result.preampDb = std::clamp(std::stod(m[1].str()), -36.0, 24.0);
            foundAny = true;
            continue;
        }

        if (std::regex_search(line, m, reFilter)) {
            if (result.bands.size() >= kMaxEqBands) continue;
            EqBandConfig band;
            band.enabled = (toUpper(m[1].str()) == "ON");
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
    for (size_t i = 0; i < config.bands.size() && i < kMaxEqBands; ++i) {
        const auto& b = config.bands[i];
        oss << "Filter " << (i + 1) << ": "
            << (b.enabled ? "ON" : "OFF") << " "
            << filterTypeApoCode(b.type) << " "
            << "Fc " << std::setprecision(1) << b.freqHz << " Hz "
            << "Gain " << std::setprecision(2) << b.gainDb << " dB "
            << "Q " << std::setprecision(3) << b.q << "\n";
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

    return presets;
}

} // namespace harmonious
