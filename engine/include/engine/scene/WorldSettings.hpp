#pragma once
#include <string>
#include <raylib.h>

#include "engine/render/Environment.hpp"
#include <type_traits>

namespace eng {

/// Procedural sky with a real sun and moon for a place on Earth and a moment in time.
struct SkySettings {
    bool enabled = true;
    bool drivesLight = true;              // sun/moon set the light, ambient and fog (else Environment's)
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

/// Volumetric clouds: a ray-marched layer between two altitudes (content/shaders/clouds.fs), lit by the sun
/// and the sky. The shape is tiling noise broken up by the coverage; CloudShape entities add their own.
struct CloudSettings {
    bool enabled = false;         // volumetric clouds at all (the layer and CloudBank entities)
    bool layer = true;            // the sky layer (off: only CloudBank entities)
    float bottom = 1500.0f;       // m: the layer's base altitude
    float thickness = 2500.0f;    // m: from base to the highest tops
    float coverage = 0.45f;       // 0 clear .. 1 overcast
    float density = 1.0f;         // how opaque the clouds are inside
    float type = 0.6f;            // 0 flat, layered .. 1 towering cumulus
    float shapeSize = 4500.0f;    // m: the size the big shapes repeat at
    float detailSize = 1100.0f;   // m: the wisps eroding their edges
    float detail = 0.55f;         // 0 smooth blobs .. 1 ragged edges
    Vector3 wind{10.0f, 0.0f, 4.0f}; // m/s: how they drift
    float ambient = 1.0f;         // sky light inside them
    float powder = 0.6f;          // darker edges towards the sun
    float distance = 60000.0f;    // m: where they've faded into the haze
    int quality = 1;              // 0 low, 1 medium, 2 high (ray-march steps)
    bool shadows = true;          // shadows on the ground (the sun through the clouds)
    float shadowStrength = 0.85f; // 0..1
    float shadowArea = 3000.0f;   // m: the square around the camera they fall in
};

template <class T, class F>
    requires std::is_same_v<std::remove_const_t<T>, CloudSettings>
void visitFields(T& c, F&& f) {
    f("enabled", c.enabled), f("layer", c.layer), f("bottom", c.bottom), f("thickness", c.thickness), f("coverage", c.coverage);
    f("density", c.density), f("type", c.type), f("shapeSize", c.shapeSize), f("detailSize", c.detailSize), f("detail", c.detail);
    f("wind", c.wind), f("ambient", c.ambient), f("powder", c.powder), f("distance", c.distance), f("quality", c.quality);
    f("shadows", c.shadows), f("shadowStrength", c.shadowStrength), f("shadowArea", c.shadowArea);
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
    // Plugins keep their own per-level settings (SceneSubsystem), saved beside these.
};

} // namespace eng
