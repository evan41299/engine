#pragma once
#include <array>
#include <functional>
#include <string_view>
#include <span>
#include <vector>
#include <unordered_map>

#include <raylib.h>

#include "engine/render/Instancing.hpp"
#include "engine/render/Lighting.hpp"
#include "engine/render/ShaderBuild.hpp"

namespace eng {

/// One cascade: the light's view of a slice of the camera frustum.
struct Cascade {
    Matrix view{}, proj{}; // for rendering the map (raylib convention: clip = p * view * proj)
    Matrix receiver{};     // world -> clip with the depth bias baked in, for lookups
    float splitFar = 0.0f; // view depth where this cascade ends
    float texel = 0.0f;    // world size of one shadow texel
    Vector3 center{};      // bounding sphere of the slice (and the map's square)
    float radius = 0.0f;
};

inline constexpr int kMaxShadowTiles = ShadowSettings::kMaxCascades + 1; // + the far map

/// What materials need to look shadows up this frame. count == 0: unshadowed.
struct ShadowFrame {
    int count = 0;   // cascades
    int far = 0;     // 1: the far map is tile `count` (matrices/atlas index count)
    Texture2D map{}; // depth atlas, one tile per cascade (+ the far map)
    std::array<Matrix, kMaxShadowTiles> matrices{};
    std::array<Vector4, kMaxShadowTiles> atlas{}; // tile offset.xy, scale.zw
    std::array<float, ShadowSettings::kMaxCascades> splits{}, texels{}; // far view depth / texel world size per cascade
    Vector4 params{};    // x blend, y normal bias (texels), z filter radius, w strength
    Vector4 farParams{}; // x on, y fade-out start, z texel size, w fade-out end (view depth)
};

/// Stable cascade fit: each slice gets a bounding sphere (rotation-invariant) and the light's
/// view snaps to whole texels (translation-invariant), so edges don't shimmer as the camera
/// moves. Pure math: no GL. Returns how many cascades were filled.
int fitCascades(const Camera3D& view, float aspect, Vector3 lightDir, const ShadowSettings& s,
                std::span<Cascade, ShadowSettings::kMaxCascades> out);

/// The light view's right and up axes (world space) for light travelling along `dir`, as
/// MatrixLookAt builds them: the plane cascades snap and cull in.
[[nodiscard]] std::array<Vector3, 2> lightBasis(Vector3 dir) noexcept;
/// The far shadow map: a square of half-size `radius` around `center` (snapped to its texels), as a Cascade.
[[nodiscard]] Cascade fitFar(Vector3 center, Vector3 lightDir, float radius, int resolution, float bias) noexcept;

/// Where cascade i of n sits in the atlas (offset.xy, scale.zw in 0..1), and the atlas grid.
[[nodiscard]] Vector4 atlasTile(int i, int n) noexcept;
[[nodiscard]] std::array<int, 2> atlasGrid(int n) noexcept;

/// Renders cascaded shadow maps into one depth texture. Needs a GL context. Must be used outside
/// BeginTextureMode/BeginMode3D (it binds its own framebuffer and restores the screen's).
class ShadowRenderer {
public:
    struct Caster {
        const Model* model;
        Matrix transform; // includes the model's own transform
        bool isStatic = false; // only these go in the (cached) far map
        const Model* farModel = nullptr; // what the far map draws (a coarse LOD); null: `model`
        Vector4 sphere{0.0f, 0.0f, 0.0f, -1.0f}; // the model's bounding sphere if known (w >= 0); else measured once per mesh
        uint64_t revision = 0;                    // bumped when the model's contents change in place (terrain): redraws the far map
        std::string_view material{}; // a material instance whose vertex section moves its vertices (snow sinking into tracks, wind): drawn with its depth variant
        int pieceBase = -1; // >= 0: a pieces model, its matrices from here in PieceMatrices (one draw, the PIECES shadow shader)
        uint8_t cascades = 255; // only into the nearest this many cascades
    };
    /// The depth material for a caster's `material` (MaterialLibrary::bindDepth), or null for the plain depth shader.
    using DepthMaterials = std::function<const Material*(std::string_view)>;

    ShadowRenderer() = default;
    ~ShadowRenderer();
    ShadowRenderer(const ShadowRenderer&) = delete;
    ShadowRenderer& operator=(const ShadowRenderer&) = delete;

    /// Fits cascades and draws every caster into them; `read` loads engine:shaders/shadow.vs/.fs.
    /// Returns the frame for MaterialLibrary::setShadows (count 0 when nothing could be drawn).
    const ShadowFrame& render(std::span<const Caster> casters, const Camera3D& view, float aspect, Vector3 lightDir,
                              const ShadowSettings& s, const shader::Reader& read, const DepthMaterials& depthMaterials = {});
    /// Identical casters in a map draw as one instanced call (on by default).
    void setInstancing(const InstancingSettings& s) noexcept { instancing_ = s; }
    /// Frees the atlas (e.g. when shadows are switched off).
    void release();

    [[nodiscard]] const ShadowFrame& frame() const noexcept { return frame_; }
    [[nodiscard]] std::span<const Cascade> cascades() const noexcept { return {cascades_.data(), static_cast<size_t>(frame_.count)}; }
    [[nodiscard]] uint32_t drawCalls() const noexcept { return drawCalls_; }
    [[nodiscard]] uint32_t instancedDrawCalls() const noexcept { return instancedDrawCalls_; }
    /// How many times the far map has been redrawn (it's cached: see ShadowSettings::farShadows).
    [[nodiscard]] uint32_t farRedraws() const noexcept { return farRedraws_; }

private:
    void compile(const shader::Reader& read);
    bool ensureTarget(int width, int height);
    Vector4 bounds(const Model& m); // local bounding sphere, cached

    struct Placed {
        const Caster* caster;
        Vector3 center;
        float radius;
    };

    Shader shader_{}, instancedShader_{}, piecesShader_{};
    Material material_{}, instancedMaterial_{}, piecesMaterial_{};
    InstancingSettings instancing_;
    InstanceBuffer instances_; // every tile's casters, uploaded once per render
    /// Consecutive casters of one tile with the same model: instances [first, first + count).
    struct Run {
        int tile;
        const Model* model;
        uint32_t first, count;
        std::string_view material; // non-empty: drawn one by one with its depth material
        int pieceBase = -1; // >= 0: a pieces draw (count 1)
    };
    std::vector<Run> runs_;
    struct Picked {
        const Model* model;
        const Matrix* transform;
        std::string_view material;
        int pieceBase = -1;
    };
    std::vector<Picked> picked_; // scratch: one tile's casters
    bool tried_ = false, valid_ = false;
    unsigned fbo_ = 0;
    Texture2D depth_{};
    ShadowFrame frame_;
    std::array<Cascade, ShadowSettings::kMaxCascades> cascades_{};
    std::unordered_map<const void*, Vector4> bounds_; // by mesh vertex data: changes on reload
    std::vector<Placed> placed_; // reused every frame
    uint32_t drawCalls_ = 0, instancedDrawCalls_ = 0;
    struct FarCache {
        bool valid = false;
        Cascade cascade;
        Vector3 focus{}, dir{0, -1, 0}; // camera position and light direction it was drawn for
        float radius = 0.0f;
        int tile = -1, resolution = 0;
        uint64_t statics = 0; // signature of the Static casters (moved, added, removed: redraw)
    } far_;
    uint32_t farRedraws_ = 0;
    void gather(int tile, const Cascade& cs, bool staticOnly, Vector3 dir); // into runs_/instances_
    void drawRuns(std::span<const Cascade* const> tiles, int tileCount, int res, const DepthMaterials& depthMaterials);
};

} // namespace eng
