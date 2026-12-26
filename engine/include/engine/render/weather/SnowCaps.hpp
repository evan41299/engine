#pragma once
#include <cstdint>
#include <vector>

#include <raylib.h>

namespace eng {

/// Raised snow, from a height grid: snow falls from above, so only the first surface each flake's path meets holds
/// any. Seen along the falling snow (like the shelter map), the static meshes' tops over an 8 m tile make a grid of
/// heights; the snow is that grid lifted, one quad a cell. So its cost is the tile's cells, however dense the meshes
/// under it, there's nothing under a roof or a wall upwind (it isn't the top there: the painted snow's shelter, the
/// same way), and neighbouring cells always meet (no cracks, no slivers).
///  1. The grid (SnowTileGrid): the GPU renders the meshes over the tile from above into it (WeatherRenderer), or the
///     CPU rasterizes their triangles (rasterSnowTops).
///  2. buildSnowTile: per point its distance to the edge of the surface it's on (a drop to another surface, or
///     nothing), then the snow there (rounded down toward edges, lumps, drifts, sliding off steep slopes, none on
///     surfaces narrower than Snow Min Size) and how much it stands (dithered out where it thins: the painted snow takes
///     over), then the mesh: two triangles a cell, skirts only along the tile's border (where a neighbour at another
///     level of detail meets it). content/weather/shaders/snowtile.comp is the same, step for step, on the GPU (tests compare).

/// How the snow stands (World Settings > Weather > Snow; Snow Min Size from Project Settings).
struct SnowShape {
    float depth = 0.15f;    // m in the middle of a surface, before lumps and drifts
    float rim = 0.35f;      // m from a surface's edge over which it rounds down to nothing
    float lumps = 0.5f;     // 0..1: smooth mounds and hollows
    float lumpScale = 0.6f; // their tiling: mounds per m (0.6: about one every 1.7 m)
    float drifts = 1.0f;    // 0..2: piled up in the lee of what stands upwind, and against it
    Vector2 wind{0, 0};     // m/s, xz: which way the drifts lie (none below ~0.1 m/s)
    Vector2 slope{0, 0};    // the falling snow's drift per m fallen (xz): the grid is seen along it
    float minSize = 1.0f;   // m: surfaces narrower than this (a crate's top, a bench) get no raised snow, only painted
    /// The most it can stand anywhere (bounds): lumps and drifts at their highest.
    [[nodiscard]] float maxHeight() const noexcept { return depth * (1.0f + 0.6f * lumps) * (1.0f + 1.6f * drifts); }
};

/// What stands where, for drifts: the highest static surface over each cell of a coarse top-down grid (from the
/// meshes' boxes: walls and crates are what matter, not their detail).
struct DriftField {
    float originX = 0.0f, originZ = 0.0f, cell = 0.5f;
    int nx = 0, nz = 0;
    std::vector<float> top; // nx * nz: the highest top over each cell (-1e9 where nothing)
    [[nodiscard]] float at(float x, float z) const noexcept;
    [[nodiscard]] bool empty() const noexcept { return top.empty(); }
};
[[nodiscard]] DriftField buildDriftField(const std::vector<BoundingBox>& obstacles, float cell = 0.5f, int maxCells = 1024);

/// One tile's height grid, seen along the falling snow: point (i, j) is at u = x0 + (i - apron) cell, v = z0 + (j -
/// apron) cell in "fall space" (u = x + slope.x y, v = z + slope.y y: one falling flake's path is one point), holding
/// the height of the first surface on that path (-1e9: none). The tile is points apron .. apron + n; the apron around
/// it is for the edges and Snow Min Size near its border (its neighbours' snow then matches at the seam).
struct SnowTileGrid {
    float x0 = 0.0f, z0 = 0.0f, cell = 0.5f;
    int n = 16, apron = 2;
    Vector2 slope{0, 0};
    std::vector<float> top; // side() x side(), row by row (j: v)
    [[nodiscard]] int side() const noexcept { return n + 1 + 2 * apron; }
    void reset() { top.assign(static_cast<size_t>(side()) * static_cast<size_t>(side()), -1e9f); }
};
/// The apron a tile needs at a cell size: the farthest an edge or Snow Min Size reaches, and one more for normals.
[[nodiscard]] int snowTileApron(const SnowShape& shape, float cell) noexcept;
/// Triangles a tile has at n cells a side (fixed: 2 a cell, 2 per border segment; unused ones degenerate).
[[nodiscard]] constexpr size_t snowTileTriangles(int n) noexcept { return static_cast<size_t>(2 * n * n + 8 * n); }

/// The CPU's way to the grid: the tops of these triangles (world space, 9 floats each), the highest on each point's
/// path (a point inside a triangle or on its edge).
void rasterSnowTops(SnowTileGrid& grid, const float* triangles, size_t count);

struct SnowCap {
    std::vector<float> positions, normals; // xyz per vertex, triangles (no index buffer)
    std::vector<unsigned char> colors;     // RGBA per vertex: white, alpha how much it stands (the Snow material
                                           // dithers it out where it thins, the painted snow below shows)
};
/// The snow on a tile: snowTileTriangles(n) triangles in the fixed order the compute shader writes them.
[[nodiscard]] SnowCap buildSnowTile(const SnowTileGrid& grid, const SnowShape& shape, const DriftField& drift);

/// Smooth value noise in [0, 1] on integer lattice points (the mounds: lumps).
[[nodiscard]] float snowValueNoise(Vector3 p) noexcept;

} // namespace eng
