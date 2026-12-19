#pragma once
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace eng {

/// How a level's ground is shaped: noise, then shaping (valleys, plateaus, terraces, dunes, an island
/// edge). Deterministic: the same settings give the same terrain on every machine, so only these are
/// saved (World Settings), never the heights. Lengths are meters.
struct TerrainGenerator {
    std::string preset = "Hills"; // the preset last applied (what the window shows)
    int seed = 1;
    float height = 80.0f;         // relief: deepest valley to highest peak
    float baseHeight = 0.0f;      // the middle of that range
    float scale = 500.0f;         // size of the biggest hills and mountains
    int octaves = 7;              // layers of detail, each half the size of the last
    float roughness = 0.5f;       // how strong each finer layer is (0.3 smooth .. 0.65 craggy)
    float ridges = 0.1f;          // 0 rolling .. 1 sharp mountain ridges
    float warp = 0.3f;            // twists the shapes so nothing looks like a grid
    float erosion = 0.5f;         // smooths detail on slopes: worn mountainsides, flat valley floors
    float valleys = 0.0f;         // carves winding canyons
    float valleyWidth = 0.12f;    // how wide those are (0.02 slot canyon .. 0.4 broad valley)
    float plateau = 0.0f;         // flattens tops into mesas
    float terraces = 0.0f;        // steps the slopes
    int terraceSteps = 8;
    float island = 0.0f;          // sinks the edges of the terrain into the sea
    float seaLevel = -60.0f;      // beaches start here (and the island edge sinks to it)
    float dunes = 0.0f;           // wind-blown ridges
    float duneSize = 60.0f;       // their spacing
    float duneDirection = 30.0f;  // degrees: which way the wind blew
};

/// Which ground goes where, from slope and height (painted into the terrain's vertex colors:
/// r grass, g rock, b snow, a sand; the terrain material blends its layers by them).
struct TerrainLayers {
    enum class Ground : int { Grass, Sand };
    Ground ground = Ground::Grass; // what gentle ground away from water, rock and snow is
    float rockSlope = 38.0f;  // degrees: steeper ground is rock
    float snowLine = 0.78f;   // 0..1 of the relief: snow above it, on slopes gentle enough to hold it
    float sandLine = 3.0f;    // meters above sea level: sand below
    float blend = 0.5f;       // 0 hard edges .. 1 wide blends
};

/// A level's terrain (World Settings > Terrain, the Terrain window). Tiles are the world partition's
/// cells (PartitionSettings::cellSize); the terrain covers tilesX x tilesZ of them around the origin.
struct TerrainSettings {
    bool enabled = false;
    int tilesX = 8, tilesZ = 8;
    int resolution = 256;         // height samples along a tile edge (64..512, a power of two)
    std::string material;         // a .mat.json of the terrain material; "" = its defaults
    TerrainGenerator generator;
    TerrainLayers layers;
    float detailDistance = 600.0f; // full-detail tiles within this of the camera (coarser beyond)
    float viewDistance = 4000.0f;  // drawn up to this far
};

/// Every saved field by name: f(name, member). Serialization and the editor share it, so a new
/// field is one line here.
template <class T, class F>
    requires std::is_same_v<std::remove_const_t<T>, TerrainGenerator>
void visitFields(T& g, F&& f) {
    f("preset", g.preset), f("seed", g.seed), f("height", g.height), f("baseHeight", g.baseHeight), f("scale", g.scale);
    f("octaves", g.octaves), f("roughness", g.roughness), f("ridges", g.ridges), f("warp", g.warp), f("erosion", g.erosion);
    f("valleys", g.valleys), f("valleyWidth", g.valleyWidth), f("plateau", g.plateau), f("terraces", g.terraces);
    f("terraceSteps", g.terraceSteps), f("island", g.island), f("seaLevel", g.seaLevel), f("dunes", g.dunes);
    f("duneSize", g.duneSize), f("duneDirection", g.duneDirection);
}
template <class T, class F>
    requires std::is_same_v<std::remove_const_t<T>, TerrainLayers>
void visitFields(T& l, F&& f) {
    f("ground", l.ground), f("rockSlope", l.rockSlope), f("snowLine", l.snowLine), f("sandLine", l.sandLine), f("blend", l.blend);
}
template <class T, class F>
    requires std::is_same_v<std::remove_const_t<T>, TerrainSettings>
void visitFields(T& s, F&& f) {
    f("enabled", s.enabled), f("tilesX", s.tilesX), f("tilesZ", s.tilesZ), f("resolution", s.resolution), f("material", s.material);
    f("detailDistance", s.detailDistance), f("viewDistance", s.viewDistance);
}

/// A named starting point for TerrainGenerator (the Terrain window's preset buttons).
struct TerrainPreset {
    std::string_view name;
    std::string_view description;
    TerrainGenerator generator;
    TerrainLayers layers;
};
[[nodiscard]] std::span<const TerrainPreset> terrainPresets();
/// The preset's shape and its layers (desert presets are sand, ...), keeping the seed. False if unknown.
bool applyTerrainPreset(TerrainSettings& current, std::string_view preset);
/// `preset`'s shape with `current`'s seed (so a preset keeps the variation you rolled). False if unknown.
bool applyTerrainPreset(TerrainGenerator& current, std::string_view preset);

/// The ground height at world (x, z), straight from the generator (no tiles): what tiles sample.
/// `halfX`/`halfZ` are half the terrain's size (for the island edge).
[[nodiscard]] float terrainHeight(const TerrainGenerator& g, float x, float z, float halfX, float halfZ);

} // namespace eng
