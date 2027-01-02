#pragma once
#include <array>
#include <string>
#include <raylib.h>

#include "engine/render/Environment.hpp"
#include <type_traits>

namespace eng {

/// Procedural sky with a real sun and moon for a place on Earth and a moment in time.
struct SkySettings {
    bool enabled = true;
    bool drivesLight = true;              // sun/moon set the light, ambient and fog (else Environment's)
    bool physical = true;                 // the real sun for a place and date; off: a simple arc facing sunAzimuth
    float sunAzimuth = 180.0f;            // degrees, compass bearing of the sun at noon (not physical): 0 north, 90 east
    float sunHeight = 60.0f;              // degrees above the horizon at noon (not physical); it rises at 6:00, sets at 18:00
    float latitude = 37.77f;              // degrees, north positive
    float longitude = -122.42f;           // degrees, east positive
    float utcOffset = -7.0f;              // hours: local clock time = UTC + this
    int year = 2026, month = 6, day = 21;
    float timeOfDay = 15.0f;              // local hours 0..24
    bool timeRunning = false;             // time passes during Play
    float timeScale = 60.0f;              // sky seconds per real second (60 = a minute every second)
    float cloudCover = 0.45f;             // 0 clear .. 1 overcast
    float cloudSpeed = 1.0f;
    float sunSize = 1.0f;
    float nightBrightness = 1.0f;         // night sky glow, ambient and fog (0 = pitch black)
    float moonBrightness = 1.0f;          // moonlight, the moon disk and the sky and clouds it lights
};

/// One layer of the volumetric sky: cloud between two altitudes over a curved planet.
struct CloudLayer {
    float bottom = 1500.0f;    // m: base altitude
    float thickness = 2500.0f; // m: from base to the highest tops
    float coverage = 0.45f;    // 0 clear .. 1 overcast
    float type = 0.6f;         // 0 flat, layered .. 1 towering cumulus
    float density = 1.0f;      // how opaque, times the clouds' Density
    float size = 4500.0f;      // m: the size the shapes repeat at
    float anvil = 0.0f;        // 0 .. 1: towering tops spread out flat (cumulonimbus)
};

/// Volumetric clouds: up to three ray-marched layers (content/shaders/clouds.fs), lit by the sun and the sky,
/// plus CloudBank entities. The shapes are tiling noise broken up by coverage and a very large breakup noise.
struct CloudSettings {
    static constexpr int kMaxLayers = 3;
    bool enabled = false;         // volumetric clouds at all (the layers and CloudBank entities)
    int layerCount = 1;           // 0 (only CloudBank entities) .. 3
    std::array<CloudLayer, kMaxLayers> layers{
        CloudLayer{},                                                   // low: cumulus
        CloudLayer{5500.0f, 900.0f, 0.3f, 0.2f, 0.6f, 8000.0f, 0.0f},  // middle: altocumulus
        CloudLayer{9000.0f, 400.0f, 0.3f, 0.0f, 0.35f, 16000.0f, 0.0f} // high: thin sheets
    };
    float breakup = 0.5f;         // 0 .. 1: a vast noise clearing whole regions, so the shapes don't read as tiles
    float breakupSize = 40000.0f; // m: how big those regions are
    float density = 1.0f;         // how opaque the clouds are inside
    float detailSize = 1100.0f;   // m: the wisps eroding their edges (on the lowest layer; others in proportion)
    float detail = 0.55f;         // 0 smooth blobs .. 1 ragged edges
    Vector3 wind{10.0f, 0.0f, 4.0f}; // m/s: how they drift
    float ambient = 0.9f;         // sky light inside them (too much washes out their shading)
    float baseBrightness = 0.6f;  // 0 .. 1: sky light at their bases next to their tops (low: dark, heavy undersides)
    float sunLight = 1.0f;        // 0 .. 3: how bright the sun makes them
    float absorption = 1.0f;      // 0.25 .. 4: how fast sunlight dies inside (higher: deeper shade on bases and far sides)
    float multiScatter = 1.0f;    // 0 .. 2: light bounced around inside reaching the shaded parts (lower: darker backs)
    float silverLining = 1.0f;    // 0 .. 3: the bright rim when looking towards the sun through their edges
    float powder = 0.6f;          // darker edges towards the sun
    float distance = 60000.0f;    // m: where they've faded into the haze
    int quality = 1;              // 0 low, 1 medium, 2 high (ray-march steps)
    bool selfShadows = true;      // the clouds shade themselves (a short march towards the sun per sample); off: cheaper, flatter
    bool shadows = true;          // shadows on the ground (the sun through the clouds)
    float shadowStrength = 0.85f; // 0..1
    float shadowArea = 3000.0f;   // m: the square around the camera they fall in
};

template <class T, class F>
    requires std::is_same_v<std::remove_const_t<T>, CloudSettings>
void visitFields(T& c, F&& f) {
    f("enabled", c.enabled), f("layers", c.layerCount);
    // Layer 1 keeps the names it had before there were three.
    static constexpr const char* kNames[CloudSettings::kMaxLayers][7] = {
        {"bottom", "thickness", "coverage", "type", "layerDensity", "shapeSize", "anvil"},
        {"layer2Bottom", "layer2Thickness", "layer2Coverage", "layer2Type", "layer2Density", "layer2Size", "layer2Anvil"},
        {"layer3Bottom", "layer3Thickness", "layer3Coverage", "layer3Type", "layer3Density", "layer3Size", "layer3Anvil"}};
    for (size_t i = 0; i < c.layers.size(); ++i) {
        auto& l = c.layers[i];
        const auto* n = kNames[i];
        f(n[0], l.bottom), f(n[1], l.thickness), f(n[2], l.coverage), f(n[3], l.type), f(n[4], l.density), f(n[5], l.size), f(n[6], l.anvil);
    }
    f("breakup", c.breakup), f("breakupSize", c.breakupSize);
    f("density", c.density), f("detailSize", c.detailSize), f("detail", c.detail);
    f("wind", c.wind), f("ambient", c.ambient), f("powder", c.powder), f("distance", c.distance), f("quality", c.quality);
    f("selfShadows", c.selfShadows), f("baseBrightness", c.baseBrightness), f("sunLight", c.sunLight), f("absorption", c.absorption);
    f("multiScatter", c.multiScatter), f("silverLining", c.silverLining);
    f("shadows", c.shadows), f("shadowStrength", c.shadowStrength), f("shadowArea", c.shadowArea);
}

/// Weather, world-wide for now: rain (particles around the camera in three density layers, splashes, rain
/// shafts under distant clouds) and how wet the ground is. Materials that include engine:shaders/include/
/// weather.glsl (MasterLit does) get wet where the sky can reach them; roofs keep what's under them dry.
struct WeatherSettings {
    bool enabled = false;
    float rain = 0.6f;          // 0 .. 1 (a downpour)
    bool underClouds = true;    // only where there's cloud overhead (the volumetric layers; raining CloudBanks always rain)
    float wetness = 0.7f;       // 0 dry .. 1 soaked: how wet surfaces look (global for now)
    Vector2 slant{1.5f, 0.5f};  // m/s: wind pushing the rain sideways (x, z)
    float dropSize = 1.0f;      // scales the streaks
    float gravity = 1.0f;       // how fast it falls: 1 a raindrop's real ~9 m/s (lower: floaty, heavier: a hammering downpour)
    float snow = 0.0f;          // 0 .. 1: snowfall (flakes around the camera; they fall ~8x slower than rain)
    float snowCover = 0.0f;     // 0 .. 1: how much snow lies on what faces the sky (scripts can pile it up while it snows)
    float flakeDensity = 2.5f;  // 0.25 .. 4: how many flakes at full snowfall (times the base count)
    float flakeSizeVariation = 0.5f; // 0 .. 1: flakes from all one size to a mix of small and big
    float windStreaks = 0.6f;   // 0 .. 1: thin streaks of blown snow along Wind near the ground (while it snows, with wind)
    float snowDepth = 0.15f;    // m: how high it stands at full cover (low-poly caps on static meshes)
    float snowPatchScale = 1.0f; // tiling of the noise breaking it into patches (larger: bigger patches)
    float snowPatchEdge = 0.12f; // how gradually a patch edge goes from bare to white (dithered)
    float snowSides = 0.6f;     // 0 .. 2: Side Snow: how much sticks to walls and ledges (painted), thickest windward
    float snowSideIntensity = 1.0f; // 0 .. 1: how solid Side Snow's patches are (a thin dithered speckle .. solid white)
    float snowLumps = 0.5f;     // 0 .. 1: how lumpy the snow's surface is (smooth mounds)
    float snowLumpSize = 1.7f;  // m: about how far apart the mounds are
    float snowRim = 0.35f;      // m in from an edge over which it rounds down to it
    float snowDrifts = 1.0f;    // 0 .. 2: how much it piles up in the lee of walls and against them (along Wind)
    int snowShading = 2;        // 0 faceted (each triangle flat), 1 smooth, 2 pixel bands (smooth, lit in dithered steps)
    int snowBands = 4;          // 2 .. 8: the steps of light with pixel bands
    Color trampleColor{168, 178, 194, 255}; // sRGB: packed snow where something went through (tracks)
    float trampleEdge = 0.3f;   // m: how far a track's edge blends from packed into fresh snow (0: crisp to the trail map's 12.5 cm)
    bool trampleDither = true;  // blend the edge with a dither pattern (pixel art); off: a smooth gradient
    float trampleThinning = 0.6f; // 0 .. 1: how much painted snow thins where trampled (the ground showing through)
    float meltWater = 0.8f;     // 0 .. 1: how wet snow melting leaves the ground (puddles fill where it lay longest)
    float meltDrySeconds = 120.0f; // s: how long that takes to dry off
    // Ripples: bodies moving through water (puddles; materials reading interactionRipple) push it, and it ripples out.
    float rippleWake = 1.0f;    // 0 .. 4: how hard moving bodies push the water
    float rippleSpeed = 1.0f;   // 0.25 .. 1.6: how fast ripples run outward
    float rippleFade = 1.0f;    // 0.1 .. 4: how long they last (1: about a second and a half)
    float rippleLook = 1.0f;    // 0 .. 4: how strongly they bend reflections
    // Spray: puffs of snow / splashes of water kicked up by bodies moving through them (one particle pool).
    float sprayAmount = 1.0f;   // 0 .. 4 (0: none)
    float spraySize = 1.0f;     // 0.25 .. 4: times the puffs' size
    float sprayWind = 1.0f;     // 0 .. 2: how much the wind (Slant) carries it
    float sprayTurbulence = 1.0f; // 0 .. 2: eddies swirling it (curl noise)
    Color snowSprayColor{235, 240, 250, 255};
    Color waterSprayColor{170, 195, 215, 200};
    float shafts = 1.0f;        // 0 .. 2: how visible rain curtains under distant clouds are
};

template <class T, class F>
    requires std::is_same_v<std::remove_const_t<T>, WeatherSettings>
void visitFields(T& w, F&& f) {
    f("enabled", w.enabled), f("rain", w.rain), f("underClouds", w.underClouds), f("wetness", w.wetness), f("slant", w.slant);
    f("dropSize", w.dropSize), f("shafts", w.shafts), f("gravity", w.gravity);
    f("snow", w.snow), f("snowCover", w.snowCover), f("snowDepth", w.snowDepth);
    f("flakeDensity", w.flakeDensity), f("flakeSizeVariation", w.flakeSizeVariation), f("windStreaks", w.windStreaks);
    f("snowPatchScale", w.snowPatchScale), f("snowPatchEdge", w.snowPatchEdge), f("snowLumps", w.snowLumps),
      f("snowLumpSize", w.snowLumpSize), f("snowRim", w.snowRim), f("snowSides", w.snowSides), f("snowSideIntensity", w.snowSideIntensity), f("snowDrifts", w.snowDrifts), f("snowShading", w.snowShading), f("snowBands", w.snowBands);
    f("trampleColor", w.trampleColor), f("trampleEdge", w.trampleEdge), f("trampleDither", w.trampleDither), f("trampleThinning", w.trampleThinning);
    f("meltWater", w.meltWater), f("meltDrySeconds", w.meltDrySeconds);
    f("rippleWake", w.rippleWake), f("rippleSpeed", w.rippleSpeed), f("rippleFade", w.rippleFade), f("rippleLook", w.rippleLook);
    f("sprayAmount", w.sprayAmount), f("spraySize", w.spraySize), f("sprayWind", w.sprayWind), f("sprayTurbulence", w.sprayTurbulence), f("snowSprayColor", w.snowSprayColor), f("waterSprayColor", w.waterSprayColor);
}

/// World partition: the level is a grid of cells (the terrain's tiles); during Play, entities in cells
/// far from every player (or the camera, without players) are put away and come back when someone
/// nears. In the editor everything stays loaded.
struct PartitionSettings {
    bool enabled = false;
    float cellSize = 256.0f;      // meters: a cell's side (and a terrain tile's)
    float loadRange = 512.0f;     // cells within this of a streaming source are loaded
    float unloadMargin = 128.0f;  // ...and stay loaded until this much further (no thrashing at the edge)
    int cellsPerFrame = 2;        // at most this many cells loaded or unloaded in a frame
};

template <class T, class F>
    requires std::is_same_v<std::remove_const_t<T>, PartitionSettings>
void visitFields(T& p, F&& f) {
    f("enabled", p.enabled), f("cellSize", p.cellSize), f("loadRange", p.loadRange), f("unloadMargin", p.unloadMargin);
    f("cellsPerFrame", p.cellsPerFrame);
}

/// A level's own player setup over Project Settings' (World Settings > Players > Override): a
/// split-screen level and a shared-camera party level in one project.
struct PlayerSettings {
    bool override = false;
    int localPlayers = 1;
    int maxPlayers = 4;
    bool splitScreen = true;
    bool allowLeaving = true;
};
template <class T, class F>
    requires std::is_same_v<std::remove_const_t<T>, PlayerSettings>
void visitFields(T& p, F&& f) {
    f("override", p.override), f("localPlayers", p.localPlayers), f("maxPlayers", p.maxPlayers), f("splitScreen", p.splitScreen);
    f("allowLeaving", p.allowLeaving);
}

/// Per-level settings (Unreal's World Settings), saved in the scene file under "world".
struct WorldSettings {
    SkySettings sky;
    Environment environment;               // sun, sky/ground ambient, fog, exposure (when the sky doesn't drive them)
    Color background{24, 24, 28, 255};     // what's behind everything
    Vector3 gravity{0.0f, -9.81f, 0.0f};   // m/s^2
    /// Spawned for every player who joins during Play (prefabs/<name>.prefab.json), at a PlayerStart,
    /// owned by that player. Empty: the level places its own characters.
    std::string playerPrefab;
    PlayerSettings players;
    PartitionSettings partition;
    CloudSettings clouds;
    WeatherSettings weather;
    // Plugins keep their own per-level settings (SceneSubsystem), saved beside these.
};

} // namespace eng
