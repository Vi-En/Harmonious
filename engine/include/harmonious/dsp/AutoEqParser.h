#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <string>
#include <vector>

namespace harmonious {

struct BuiltinEqPreset {
    std::string name;
    std::string description;
    ParametricEqConfig config;
};

class AutoEqParser {
public:
    static bool parseText(const std::string& text, ParametricEqConfig& out, std::string* error = nullptr);
    static bool parseFile(const std::string& path, ParametricEqConfig& out, std::string* error = nullptr);
    static std::string exportText(const ParametricEqConfig& config, const std::string& title = "");
    static bool exportFile(const std::string& path, const ParametricEqConfig& config,
                           const std::string& title = "", std::string* error = nullptr);

    static std::vector<BuiltinEqPreset> builtinPresets();
};

} // namespace harmonious
