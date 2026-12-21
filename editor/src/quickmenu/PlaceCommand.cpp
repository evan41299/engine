#include <cstdio>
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

std::string placeVfxCommand(std::string_view effect) { return "editor.placeVfx(\"" + std::string(effect) + "\")"; }

std::string placeCommand(const PlaceCommand& p) {
    if (p.scale.x == 1.0f && p.scale.y == 1.0f && p.scale.z == 1.0f) return "editor.place(\"" + p.asset + "\")";
    char buf[256];
    std::snprintf(buf, sizeof buf, "editor.placeScaled(\"%s\", %g, %g, %g)", p.asset.c_str(), static_cast<double>(p.scale.x),
                  static_cast<double>(p.scale.y), static_cast<double>(p.scale.z));
    return buf;
}

} // namespace quickmenu
