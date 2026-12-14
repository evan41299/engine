#pragma once
#include <array>
#include <filesystem>

#include <imgui.h>

/// The editor's look: themes, an accent color, and saving the whole ImGuiStyle (sizes + every
/// color) so your tweaks come back next session.
namespace editor_style {

enum class Theme : int { Engine, Dark, Light, Classic };
inline constexpr std::array<const char*, 4> kThemeNames{"Engine", "ImGui Dark", "ImGui Light", "ImGui Classic"};

inline constexpr ImVec4 kDefaultAccent{0.26f, 0.55f, 0.96f, 1.0f};

/// Replaces colors and sizes with a theme (keeps your text size).
void applyTheme(Theme theme, ImVec4 accent = kDefaultAccent);
/// Recolors everything that highlights (selection, active tabs, checks, sliders, drop targets).
void setAccent(ImVec4 accent);

/// A few colors that set every color: change these to re-theme the whole editor, or turn the
/// palette off and fine-tune individual colors.
struct Palette {
    bool enabled = false;
    ImVec4 background{0.135f, 0.140f, 0.160f, 1}; // panels
    ImVec4 surface{0.180f, 0.185f, 0.210f, 1};    // fields, buttons, headers
    ImVec4 text{0.88f, 0.89f, 0.92f, 1};
    ImVec4 accent = kDefaultAccent;               // selection, highlights, sliders
};

struct PalettePreset {
    const char* name;
    Palette palette;
};
/// Starting points: Charcoal (the Engine theme), Midnight, Nord, Forest, Ember, Paper (light), Sand (light).
[[nodiscard]] const std::array<PalettePreset, 7>& palettePresets();

/// Derives every ImGuiCol from the palette (works for dark and light backgrounds; sizes untouched).
void applyPalette(const Palette& p);

struct Saved {
    Theme theme = Theme::Engine;
    ImVec4 accent = kDefaultAccent;
    Palette palette;
};

/// style.ini: [Meta] theme, accent and palette, [Style] sizes, [Colors] every ImGuiCol by name.
/// Unknown keys are ignored, so files survive ImGui updates.
bool save(const std::filesystem::path& file, const Saved& meta);
/// Applies the file to ImGui::GetStyle(); false (style untouched) if missing.
bool load(const std::filesystem::path& file, Saved& meta);

} // namespace editor_style
