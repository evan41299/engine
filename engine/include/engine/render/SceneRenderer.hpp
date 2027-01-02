#pragma once
#include "engine/scene/SceneSubsystem.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include <entt/entity/entity.hpp>
#include <raylib.h>
#include <raymath.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/core/Players.hpp"
#include "engine/render/Environment.hpp"
#include "engine/render/GlobalIllumination.hpp"
#include "engine/render/Instancing.hpp"
#include "engine/render/ViewMode.hpp"
#include "engine/render/Lighting.hpp"
#include "engine/render/PointLights.hpp"
#include "engine/render/LodSelect.hpp"
#include "engine/render/Lods.hpp"
#include "engine/render/Reflections.hpp"
#include "engine/render/ShaderBuild.hpp"
#include "engine/render/Pieces.hpp"
#include "engine/render/Shadows.hpp"
#include "engine/render/Sky.hpp"

namespace eng {

class OcclusionCuller;

class Scene;
class MaterialLibrary;
struct MeshRenderer;

struct RenderStats {
    uint32_t drawCalls = 0;
    uint32_t shadowDrawCalls = 0;
    uint32_t culled = 0; // meshes outside the view (still cast shadows)
    uint32_t occluded = 0; // meshes hidden behind others (occlusion culling; still cast shadows)
    uint32_t reflections = 0; // planar reflections rendered
    uint32_t blobs = 0;       // blob shadows cast
    uint32_t lodFading = 0;   // meshes cross-fading between LOD levels this frame
    std::array<uint32_t, 8> lodLevels{}; // visible meshes drawn at each level
    uint32_t farShadowRedraws = 0; // times the cached far shadow map has been redrawn (ever)
    uint32_t reflectionDrawCalls = 0;
    uint32_t instancedDrawCalls = 0;       // of drawCalls: instanced ones (each draws many meshes)
    uint32_t instances = 0;                // meshes those drew
    uint32_t shadowInstancedDrawCalls = 0; // of shadowDrawCalls
};

/// One planar reflection this frame (SceneRenderer::reflections): for stats and tests.
struct ReflectionInfo {
    Plane plane;
    float distance = 0.0f; // camera to the nearest point of its meshes
    int width = 0, height = 0; // 0: not rendered (too far, off screen, over the plane budget, camera behind it)
};

/// Player one's camera (playerCamera(scene, 0)) as a raylib camera, interpolated like rendering;
/// nullopt if the scene has none. With no Owners anywhere: the primary camera, else any.
[[nodiscard]] std::optional<Camera3D> primaryCamera(const Scene& scene, float alpha);
/// The camera a player looks through: one they own (Owner, inherited), else a shared one, else
/// anyone's; primary first in each group. kAnyPlayer: a shared one first (a shared-screen view).
/// `aspect` (the view's width / height; 0 unknown) fits a physical camera's sensor to the view.
[[nodiscard]] std::optional<Camera3D> playerCamera(const Scene& scene, PlayerId player, float alpha, float aspect = 0.0f);
/// The camera entity playerCamera looks through (entt::null: none).
[[nodiscard]] entt::entity playerCameraEntity(const Scene& scene, PlayerId player);

/// Draws every TransformComponent + MeshRenderer with its material, interpolating physics
/// bodies between fixed steps. A frame is two calls:
///
///   renderer.prepare(scene, alpha, cam, aspect); // outside any render target: lighting passes
///   BeginTextureMode(...); BeginMode3D(cam);
///   renderer.draw(scene, cam);                    // sky + meshes; add grids/gizmos after
class SceneRenderer {
public:
    explicit SceneRenderer(MaterialLibrary& materials) : materials_(materials), sky_(materials), gi_(materials), emitters_(materials) {}
    ~SceneRenderer();
    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;

    /// The project's illumination method and its settings.
    void setLighting(const LightingSettings& lighting);
    [[nodiscard]] const LightingSettings& lighting() const noexcept { return lighting_; }

    /// Collects what to draw and runs the illumination method's passes (shadow maps...). Binds
    /// its own framebuffers, so call it before BeginTextureMode. `aspect` = target width / height.
    void prepare(const Scene& scene, float alpha, const Camera3D& view, float aspect, int height = 0); // height: the view's, in pixels (what's too small to see)
    /// Planar reflections (LightingSettings::reflections) for what prepare collected: the nearest
    /// PlanarReflection planes are re-rendered from mirrored cameras. After prepare, outside any render
    /// target; `w` x `h` is the view's render size.
    void renderReflections(const Scene& scene, const Camera3D& view, int w, int h);
    /// This frame's reflective planes, nearest first (after renderReflections).
    [[nodiscard]] std::vector<ReflectionInfo> reflections() const;
    /// Draws what prepare collected from `view` (the same camera). Call inside BeginMode3D.
    RenderStats draw(const Scene& scene, const Camera3D& view);

    /// Draw depth first so the lit shader runs once per pixel (see depth.vs).
    void setDepthPrepass(bool on) noexcept { prepass_ = on; }
    /// What's hidden behind what for this view (null: no occlusion culling); its meshes stay out of the prepass and the main pass.
    void setOcclusion(const OcclusionCuller* culler) noexcept { occlusion_ = culler; }
    [[nodiscard]] bool depthPrepass() const noexcept { return prepass_; }
    /// The prepass into a G-buffer (normals; its depth shared with the target draw() goes to), inside
    /// BeginMode3D(view). draw() then skips its own. Without this call draw() does a depth-only
    /// prepass itself (when enabled).
    void drawPrepass(const Camera3D& view);
    /// The matrices drawPrepass drew with (for passes that rebuild positions from its depth).
    [[nodiscard]] const Matrix& prepassView() const noexcept { return prepassView_; }
    [[nodiscard]] const Matrix& prepassProjection() const noexcept { return prepassProjection_; }
    /// This frame's half-resolution GI for the next draw() (ViewBuffers::resolveGI).
    void setGIBuffer(const GIBuffer& buffer) noexcept { giBuffer_ = buffer; }
    /// This frame's contact shadows for the next draw() (ViewBuffers::resolveContactShadows).
    void setContactShadows(const AOFrame& ao) noexcept { ao_ = ao; }
    /// This frame's volumetric cloud shadow for the next draw() (CloudRenderer::shadow).
    void setCloudShadow(const CloudShadowFrame& s) noexcept { cloudShadow_ = s; }
    /// World Settings > Weather for the next draw() (WeatherRenderer::prepare): wet surfaces, the shelter map.
    void setWeather(const WeatherFrame& w) noexcept { weather_ = w; }
    /// The engine's own meshes that aren't entities (the snow caps), drawn like plugins' draws next draw(); kept by the caller.
    void setEngineDraws(const std::vector<SubsystemDraw>* draws) noexcept { engineDraws_ = draws; }
    /// This frame's prepass G-buffer for depth-aware materials in the next draw() (soft particles).
    void setSceneDepth(unsigned gbuffer) noexcept { sceneDepth_ = gbuffer; }
    /// Write linear HDR (for a post chain to tonemap) instead of display colors.
    void setHdrOutput(bool hdr) noexcept { hdr_ = hdr; }
    /// Debug view mode and show flags for this view (meshes left out, sky, fog). The lighting
    /// flags are applied by RenderPipeline through setLighting.
    void setView(const ViewOptions& v) noexcept { view_ = v; }
    [[nodiscard]] const ViewOptions& view() const noexcept { return view_; }
    /// This frame's lighting (after the sky), valid after prepare.
    [[nodiscard]] const Environment& environment() const noexcept { return env_; }
    /// ...with the sun above the clouds (their own lighting): environment() has it dimmed by an overcast.
    [[nodiscard]] Environment environmentAboveClouds() const noexcept {
        Environment e = env_;
        e.lightIntensity /= std::max(sunThrough_, 1e-4f);
        return e;
    }
    /// This view's point and spot lights (the nearest, at most kMaxPointLights), as last prepared.
    [[nodiscard]] const std::vector<PointLight>& pointLights() const noexcept { return pointLights_; }
    [[nodiscard]] MaterialLibrary& materials() noexcept { return materials_; }
    [[nodiscard]] const ShadowRenderer& shadows() const noexcept { return shadows_; }
    /// The GI this view draws with: its own, or the one it borrows.
    [[nodiscard]] const GlobalIllumination& gi() const noexcept { return borrowedGI_ ? *borrowedGI_ : gi_; }

    // ---- split screen: several views sharing one GI (GameView) ----
    /// Draw with another view's GI instead of updating one of our own (nullptr: our own again).
    /// That view must prepare() first each frame: it updates the GI the others read.
    void borrowGI(const GlobalIllumination* gi) noexcept { borrowedGI_ = gi; }
    /// Centre our GI's probe windows here instead of on our camera (the players' midpoint).
    void setGIFocus(std::optional<Vector3> focus) noexcept { giFocus_ = focus; }
    /// Our GI's share of the probe budget (GlobalIllumination::setBudgetShare).
    void setGIBudgetShare(int ways) noexcept { gi_.setBudgetShare(ways); }
    /// Whose view this is: MeshRenderer::visibleTo hides meshes from it. kAnyPlayer (default: the
    /// editor, a shared screen) draws everything.
    void setViewer(PlayerId player) noexcept { viewer_ = player; }
    /// Level-of-detail switching (LodSettings) and the view's height in pixels it measures against.
    void setLod(const LodSettings& lod) noexcept { lod_ = lod; }
    void setInstancing(const InstancingSettings& s) noexcept { instancing_ = s, shadows_.setInstancing(s); }
    void setViewHeight(int pixels) noexcept { viewHeight_ = std::max(pixels, 1); }

private:
    struct Draw {
        const MeshRenderer* renderer;
        const Model* model;
        Matrix transform;
        bool visible = true; // in the view frustum and shown to this viewer (shadow casters use every draw)
        entt::entity entity = entt::null;
        Vector3 center{}, extent{}; // world bounding box
        bool inMirrors = true;      // shown in this viewer's reflections (their own "others only" body is)
        int reflector = -1;         // index into reflections_ when it's a PlanarReflection mesh
        const Model* base = nullptr;   // LOD0 (bounds, reflector planes); `model` is the level drawn
        const LodChain* chain = nullptr;
        int lod = 0;
        float lodFade = 0.0f;       // dither threshold while cross-fading (LodSelect.hpp), 0 = whole
        bool fadingOut = false;     // the outgoing level's extra draw: not a caster, blob or reflector
        bool ownBounds = false;     // center/extent given (plugins' draws: meshes that change in place), not measured
        uint64_t revision = 0;      // ...and changes when they do
        const std::vector<Instance>* particles = nullptr; // a particle emitter's cards: one instanced draw of them (Particles.hpp)
        std::span<const Matrix> pieces{}; // a broken thing's pieces: one draw of them all (SubsystemDraw::pieces)
        int pieceBase = -1;               // ...their matrices' place in this frame's PieceMatrices
        bool skinned = false;             // pieces is a skeleton's palette (SkinPose): four weighted bones a vertex
        bool shadowOnly = false, noShadow = false; // SubsystemDraw's
        uint8_t shadowCascades = 255;
        /// The level shadows and reflections use: one coarser (`farthest`: the coarsest).
        [[nodiscard]] const Model* coarse(bool farthest = false) const noexcept {
            return chain && chain->count() > 1 ? &chain->level(farthest ? chain->count() - 1 : lod + 1) : model;
        }
    };
    struct LodState {
        int level = -1, from = -1;
        float t = 1.0f;       // fade progress 0..1
        uint64_t seen = 0;    // last frame this entity was drawn
    };
    void selectLods(const Scene& scene, const Camera3D& view);
    /// What the main pass and the prepass draw, in order: a single draw, or a run of draws with the
    /// same LOD mesh and material as instances [first, first + count) of instances_.
    struct Batch {
        uint32_t draw;   // draws_ index (the run's first)
        uint32_t first = 0, count = 1;
        bool instanced = false;
        shader::Blend blend = shader::Blend::Opaque; // blended batches come last
    };
    void buildBatches();
    void drawBatches(bool depthOnly, RenderStats* stats);
    struct Reflection {
        Plane plane;
        BoundingBox box{};          // world bounds of its meshes
        float distance = 0.0f;
        float strength = 1.0f, distortion = 0.0f;
        bool onScreen = false;      // any of its meshes visible
        int width = 0, height = 0;
        ReflectionFrame frame;      // empty when not rendered this frame
    };
    void collectReflectors(const Scene& scene, const Camera3D& view);
    void gatherBlobs(const Camera3D& view);
    void drawReflection(const Scene& scene, const Camera3D& view, size_t index, RenderTexture2D& target);
    void depthOnlyPrepass();
    void drawDepth();
    MaterialLibrary& materials_;
    SkyRenderer sky_;
    ShadowRenderer shadows_;
    GlobalIllumination gi_;
    const GlobalIllumination* borrowedGI_ = nullptr;
    std::optional<Vector3> giFocus_;
    PlayerId viewer_ = kAnyPlayer;
    EmitterLights emitters_;
    std::vector<PointLight> pointLights_; // this view's, at most kMaxPointLights
    LightingSettings lighting_;
    Environment env_;
    std::optional<SkyState> skyState_;
    bool shadowed_ = false, hdr_ = false, prepass_ = true;
    const OcclusionCuller* occlusion_ = nullptr;
    PieceMatrices pieces_; // this frame's pieces draws' matrices: one upload, every pass reads them
    uint32_t occluded_ = 0;
    ViewOptions view_; // debug view mode + show flags
    Shader depthShader_{}, depthInstancedShader_{}, depthPiecesShader_{};
    Material depthMaterial_{}, depthInstancedMaterial_{}, depthPiecesMaterial_{};
    InstancingSettings instancing_;
    std::vector<Batch> batches_;
    InstanceBuffer instances_; // this view's, shared by the prepass and the main pass
    std::vector<uint32_t> run_;  // scratch
    ModelHandle quad_{};         // builtin:quad, what particles are drawn with
    Vector3 eye_{};              // this frame's camera (back-to-front order of see-through particles)
    bool depthTried_ = false, prepassDone_ = false;
    Matrix prepassView_ = MatrixIdentity(), prepassProjection_ = MatrixIdentity();
    GIBuffer giBuffer_;
    unsigned sceneDepth_ = 0;
    AOFrame ao_;
    CloudShadowFrame cloudShadow_;
    WeatherFrame weather_;
    const std::vector<SubsystemDraw>* engineDraws_ = nullptr;
    float sunThrough_ = 1.0f; // the sun's share through an overcast this frame (cloudSunThrough)
    std::vector<Draw> draws_;                      // reused every frame
    std::unordered_map<const Model*, BoundingBox> bounds_; // model space, for culling
    uint64_t boundsRevision_ = 0;                          // AssetManager::modelRevision() they were made at
    std::vector<SubsystemDraw> extraDraws_; // plugins' (SceneSubsystem::collectDraws)
    uint32_t culled_ = 0;
    std::vector<ShadowRenderer::Caster> casters_;  // ditto
    BlobFrame blobs_;                              // Illumination::BlobShadows, this frame
    LodSettings lod_;
    int viewHeight_ = 1080;
    std::unordered_map<uint64_t, LodState> lodState_; // per view (each view has its own renderer): by entity, else (plugins' draws) by mesh
    uint64_t lodFrame_ = 0;
    double lodClock_ = -1.0;
    uint32_t lodFading_ = 0;
    std::array<uint32_t, 8> lodLevels_{};
    std::vector<Reflection> reflections_;          // this frame's planes
    std::vector<RenderTexture2D> reflectionTargets_; // one per rendered reflection, reused
    std::unordered_map<int64_t, int> reflectionLevels_; // plane -> size level last frame (hysteresis)
    uint32_t reflectionDraws_ = 0, reflectionCount_ = 0;
};

} // namespace eng
