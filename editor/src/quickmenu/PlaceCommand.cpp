#include <cstdio>
#include <algorithm>
#include <cctype>
#include <regex>

#include "quickmenu/QuickMenuSettings.hpp"

namespace quickmenu {

std::optional<PlaceCommand> parsePlace(std::string_view command) {
    static const std::regex plain(R"re(^\s*editor\.place\(\s*"([^"]*)"\s*\)\s*$)re");
    static const std::regex scaled(R"re(^\s*editor\.placeScaled\(\s*"([^"]*)"\s*,\s*([-0-9.eE]+)\s*,\s*([-0-9.eE]+)\s*,\s*([-0-9.eE]+)\s*\)\s*$)re");
    std::cmatch m;
    const std::string text(command);
    if (std::regex_match(text.c_str(), m, plain)) return PlaceCommand{m[1].str(), {1.0f, 1.0f, 1.0f}};
    if (std::regex_match(text.c_str(), m, scaled))
        return PlaceCommand{m[1].str(), {std::stof(m[2].str()), std::stof(m[3].str()), std::stof(m[4].str())}};
    return std::nullopt;
}

std::optional<std::string> parsePlaceVfx(std::string_view command) {
    static const std::regex vfx(R"re(^\s*editor\.placeVfx\(\s*"([^"]*)"\s*\)\s*$)re");
    std::cmatch m;
    const std::string text(command);
    if (std::regex_match(text.c_str(), m, vfx)) return m[1].str();
    return std::nullopt;
}

std::span<const LightPreset> lightPresets() {
    static const LightPreset presets[]{
        {"Warm", {{255, 190, 125, 255}, 6.0f, 8.0f, 0.1f, 0.0f}},
        {"Cool", {{160, 195, 255, 255}, 6.0f, 8.0f, 0.1f, 0.0f}},
        {"Bright", {{255, 246, 232, 255}, 25.0f, 18.0f, 0.2f, 0.0f}},
        {"Candle", {{255, 165, 80, 255}, 1.5f, 3.5f, 0.05f, 0.3f}},
        {"Torch", {{255, 140, 60, 255}, 6.0f, 8.0f, 0.15f, 0.35f}, true},
        {"Neon", {{255, 60, 200, 255}, 8.0f, 6.0f, 0.1f, 0.0f}},
        {"Spot", {{255, 240, 220, 255}, 30.0f, 14.0f, 0.1f, 0.0f, eng::Light::Type::Spot, 18.0f, 30.0f}},
        {"Leafy", {{255, 236, 200, 255}, 20.0f, 14.0f, 0.1f, 0.0f, eng::Light::Type::Spot, 30.0f, 50.0f, eng::Light::Function::Leaves, 1.0f, 1.0f}},
        {"Siren", {{255, 50, 30, 255}, 25.0f, 12.0f, 0.1f, 0.0f, eng::Light::Type::Point, 20.0f, 30.0f, eng::Light::Function::Siren, 1.0f, 0.8f}},
    };
    return presets;
}

const LightPreset* lightPreset(std::string_view name) {
    for (const LightPreset& p : lightPresets())
        if (p.name.size() == name.size() && std::equal(name.begin(), name.end(), p.name.begin(), [](char a, char b) { return std::tolower(a) == std::tolower(b); }))
            return &p;
    return nullptr;
}

std::optional<std::string> parsePlaceLight(std::string_view command) {
    static const std::regex light(R"re(^\s*editor\.placeLight\(\s*"([^"]*)"\s*\)\s*$)re");
    std::cmatch m;
    const std::string text(command);
    if (std::regex_match(text.c_str(), m, light)) return m[1].str();
    return std::nullopt;
}

std::string placeLightCommand(std::string_view preset) { return "editor.placeLight(\"" + std::string(preset) + "\")"; }

std::string placeVfxCommand(std::string_view effect) { return "editor.placeVfx(\"" + std::string(effect) + "\")"; }

std::string placeCommand(const PlaceCommand& p) {
    if (p.scale.x == 1.0f && p.scale.y == 1.0f && p.scale.z == 1.0f) return "editor.place(\"" + p.asset + "\")";
    char buf[256];
    std::snprintf(buf, sizeof buf, "editor.placeScaled(\"%s\", %g, %g, %g)", p.asset.c_str(), static_cast<double>(p.scale.x),
                  static_cast<double>(p.scale.y), static_cast<double>(p.scale.z));
    return buf;
}

} // namespace quickmenu
