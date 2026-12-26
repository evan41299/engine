#pragma once
// Debug view modes and per-view show flags, like Unreal's View Mode and Show menus. A view (the
// editor viewport) can show one part of the lighting or one surface property instead of the
// finished image, and leave kinds of meshes or lighting features out. Nothing here is saved
// with the project: it's how you look at the level, not the level.
#include <array>
#include <string>
#include <vector>
#include <string_view>

namespace eng {

/// The lit shader's `viewMode` uniform: content/shaders/include/debugview.glsl uses these numbers.
enum class ViewMode : int {
    Lit,
    Unlit,
    Wireframe,
    LightingOnly,
    GlobalIllumination,
    Reflections,
    Shadows,
    AmbientOcclusion,
    BaseColor,
    Roughness,
    Metallic,
    Emissive,
    Normals,
    Depth,
    LodColoration,
    Instancing,
    ShadowCascades,
    Count
};

struct ViewModeInfo {
    ViewMode mode;
    const char* name;
    const char* group; // the menu section it's listed under
    const char* tip;
};

inline constexpr std::array<ViewModeInfo, static_cast<size_t>(ViewMode::Count)> kViewModes{{
    {ViewMode::Lit, "Lit", "", "The finished image"},
    {ViewMode::Unlit, "Unlit", "", "Surface colours and glow, no lighting"},
    {ViewMode::Wireframe, "Wireframe", "", "Every triangle's edges, hidden ones too; no sky"},
    {ViewMode::LightingOnly, "Lighting Only", "Lighting", "All the light (sun, lights, GI, sky) on plain grey surfaces"},
    {ViewMode::GlobalIllumination, "Global Illumination", "Lighting", "Only the bounced and sky light (GI probes, or the ambient without GI)"},
    {ViewMode::Reflections, "Reflections", "Lighting", "What surfaces reflect: the sky, and planar reflections where there are some"},
    {ViewMode::Shadows, "Shadows", "Lighting", "Sun visibility: white where the sun reaches, black in shadow (cascades or blobs)"},
    {ViewMode::AmbientOcclusion, "Ambient Occlusion", "Lighting", "Contact shadows and materials' occlusion: dark in creases"},
    {ViewMode::BaseColor, "Base Color", "Buffers", "The surface colour the material outputs (albedo)"},
    {ViewMode::Roughness, "Roughness", "Buffers", "Black = mirror-smooth, white = fully rough"},
    {ViewMode::Metallic, "Metallic", "Buffers", "White = metal"},
    {ViewMode::Emissive, "Emissive", "Buffers", "Glow the material emits"},
    {ViewMode::Normals, "World Normals", "Buffers", "Surface direction as colour (x red, y green, z blue)"},
    {ViewMode::Depth, "Depth", "Buffers", "Distance from the camera: near is dark, far is light"},
    {ViewMode::LodColoration, "LOD Coloration", "Optimization", "Which LOD each mesh draws: white 0, red 1, green 2, blue 3, yellow 4+"},
    {ViewMode::Instancing, "Instancing", "Optimization", "Green: drawn instanced with identical meshes. Grey: drawn on its own"},
    {ViewMode::ShadowCascades, "Shadow Cascades", "Lighting",
     "Which shadow map each pixel reads: red, green, blue, yellow cascades 1-4, purple the far map, grey none (past Shadow distance). "
     "Darker where that map has it in shadow"},
}};

[[nodiscard]] constexpr const ViewModeInfo& viewModeInfo(ViewMode m) { return kViewModes[static_cast<size_t>(m)]; }
/// The mode with this name (as kViewModes lists it), or Lit.
[[nodiscard]] constexpr ViewMode viewModeNamed(std::string_view name) {
    for (const auto& i : kViewModes)
        if (name == i.name) return i.mode;
    return ViewMode::Lit;
}

/// What one view shows. The defaults show everything, lit.
struct ViewOptions {
    ViewMode mode = ViewMode::Lit;
    // Meshes
    bool staticMeshes = true;  // MeshRenderers marked Static
    bool movableMeshes = true; // the others
    // Lighting and effects (off here = off in this view only; Project Settings stay as they are)
    bool sky = true;
    bool fog = true;
    bool shadows = true; // cascades or blobs
    bool globalIllumination = true;
    bool contactShadows = true;
    bool reflections = true; // planar
    bool postProcessing = true;
    bool weather = true;  // World Settings' weather: rain, snow and wetness (falling rain and snow: Lit only)
    bool snowCaps = true; // the raised snow (in every view mode, Wireframe included)
    // Debugging (the debug overlay, Shift+F2 in Play; the editor while not playing)
    bool collision = false;    // colliders as physics builds them
    bool debugDrawing = false; // scene.debug() shapes (C++ and scripts' debug.*)
    bool debugMeshes = false;  // MeshRenderers whose Visible To is "Debug only"
    std::vector<std::string> hiddenChannels = {}; // debug drawing channels left out

    bool operator==(const ViewOptions&) const = default;
    /// Debug modes show raw values: no post processing (tonemapping, bloom) on top of them.
    [[nodiscard]] bool post() const noexcept { return postProcessing && mode == ViewMode::Lit; }
};

} // namespace eng
