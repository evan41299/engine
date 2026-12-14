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

struct Saved {
    Theme theme = Theme::Engine;
    ImVec4 accent = kDefaultAccent;
};

/// style.ini: [Meta] theme + accent, [Style] sizes, [Colors] every ImGuiCol by name.
/// Unknown keys are ignored, so files survive ImGui updates.
bool save(const std::filesystem::path& file, const Saved& meta);
/// Applies the file to ImGui::GetStyle(); false (style untouched) if missing.
bool load(const std::filesystem::path& file, Saved& meta);

} // namespace editor_style
