#pragma once
#include <functional>
#include <optional>

#include <engine/scene/Components.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <raylib.h>

#include <engine/project/QuickMenu.hpp>

namespace eng {
class AssetManager;
struct ScriptMessage;
} // namespace eng

/// Project Settings > Quick Menu: sections (name, color, hidden, a prefab folder) and their items.
/// Shapes and prefabs are picked with pickers that write the item's Swag; actions are typed.
namespace quickmenu {

struct SettingsContext {
    eng::AssetManager& assets;
    std::function<std::vector<eng::ScriptMessage>(const std::string& command)> check; // its errors
    std::function<void(const std::string& command, const std::string& label)> test;   // run it now
};
/// True when an edit finished (save the project).
bool drawSettings(eng::QuickMenu& menu, const SettingsContext& ctx);

/// editor.place("x") / editor.placeScaled("x", sx, sy, sz): what it places and at what size.
struct PlaceCommand {
    std::string asset;
    Vector3 scale{1.0f, 1.0f, 1.0f};
};
[[nodiscard]] std::optional<PlaceCommand> parsePlace(std::string_view command);
[[nodiscard]] std::string placeCommand(const PlaceCommand& p);
/// The Lights section's presets (editor.placeLight): Warm, Cool, Bright, Candle, Torch (with a flame), Neon.
struct LightPreset {
    std::string_view name;
    eng::Light light;
    bool flame = false; // a small Fire emitter on it too
};
[[nodiscard]] std::span<const LightPreset> lightPresets();
[[nodiscard]] const LightPreset* lightPreset(std::string_view name); // any case
[[nodiscard]] std::optional<std::string> parsePlaceLight(std::string_view command);
[[nodiscard]] std::string placeLightCommand(std::string_view preset);

/// editor.placeVfx("Fire"): the effect it places (a built-in one, or a prefab with emitters).
[[nodiscard]] std::optional<std::string> parsePlaceVfx(std::string_view command);
[[nodiscard]] std::string placeVfxCommand(std::string_view effect);

} // namespace quickmenu
