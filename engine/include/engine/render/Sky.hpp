#pragma once
#include <array>
#include <filesystem>
#include <vector>

#include <raylib.h>

#include "engine/render/Astronomy.hpp"
#include "engine/render/Environment.hpp"
#include "engine/scene/WorldSettings.hpp"

namespace eng {

class MaterialLibrary;

/// The sky at one moment: where the sun and moon are and how full the moon is.
struct SkyState {
    astro::Date date;          // local date (after time has rolled past midnight)
    float localHours = 12;     // 0..24
    astro::Horizontal sun, moon;
    Vector3 sunDir{0, 1, 0}, moonDir{0, -1, 0}; // toward them, world space
    astro::MoonPhase moonPhase;
    float overcast = 0.0f; // 0 .. 1: how much the volumetric clouds shut out the sun (cloudOvercast), set by the
                           // renderer each frame: the sky's glow and sun disk grey over with it, to the horizon
};

/// `settings` plus `extraHours` of passing time (Scene::skyClock), dates rolling over.
[[nodiscard]] SkyState evaluateSky(const SkySettings& settings, double extraHours);
/// Light, ambient and fog that match the sky (sunlight by day, moonlight at night).
/// `settings`: night and moon brightness.
[[nodiscard]] Environment skyEnvironment(const Environment& base, const SkyState& sky, const SkySettings& settings = {});

/// Draws the procedural sky (content/shaders/sky.vs/.fs) behind everything: a cube around the
/// camera with depth off. Recompiles when the shader files change.
/// Fog over the sky (skyfog.glsl): color linear.
struct SkyFog {
    Vector3 color{};
    float density = 0.0f, height = 0.0f;
};

class SkyRenderer {
public:
    explicit SkyRenderer(MaterialLibrary& materials) noexcept : materials_(materials) {}
    ~SkyRenderer();
    SkyRenderer(const SkyRenderer&) = delete;
    SkyRenderer& operator=(const SkyRenderer&) = delete;

    /// Call inside BeginMode3D, before the scene.
    /// `hdr`: write linear HDR (a post chain tonemaps) instead of display colors.
    /// `bodies`: false leaves out the sun and moon (for GI, which adds them as lights).
    void draw(const Camera3D& camera, const SkySettings& settings, const SkyState& state, float exposure, float seconds, bool hdr = false,
              bool bodies = true, const SkyFog& fog = {});

private:
    void compile();

    MaterialLibrary& materials_;
    Shader shader_{};
    bool valid_ = false, tried_ = false;
    Mesh cube_{};
    Material material_{};
    std::array<int, 16> locs_{}; // one per uniform (Sky.cpp kUniforms)
    std::vector<std::filesystem::path> files_;
    std::vector<std::filesystem::file_time_type> stamps_;
    double nextPoll_ = 0;
};

} // namespace eng
