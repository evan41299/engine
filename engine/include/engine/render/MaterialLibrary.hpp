#pragma once
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <raylib.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/render/InteractionMap.hpp"
#include "engine/render/Environment.hpp"
#include "engine/render/GIFrame.hpp"
#include "engine/render/BlobShadows.hpp"
#include "engine/render/PointLights.hpp"
#include "engine/render/Reflections.hpp"
#include "engine/render/MaterialParams.hpp"
#include "engine/render/ShaderBuild.hpp"
#include "engine/render/Shadows.hpp"
#include "engine/scene/SceneSubsystem.hpp"

namespace eng {

inline constexpr size_t kGlobalCount = 34;

/// Unbinds the texture units materials keep their engine textures on (7..9, 12..15: GI, AO,
/// reflections). Call before rendering into a target one of them may be: sampling a texture while
/// drawing into it is a feedback loop, which some drivers (Intel on Windows) don't forgive.
void releaseEngineTextureUnits(); // engine uniforms every material may use (MaterialLibrary.cpp)

/// A compiled material ("master material"): the material's GLSL put into the lit template.
struct MaterialProgram {
    std::string key;
    Shader shader{};
    bool valid = false;                          // has a working shader (maybe from an earlier compile)
    bool failed = false;                         // the latest compile failed
    bool clips = false;                          // its code can discard pixels (alphaClip, discard): kept out of the depth prepass
    shader::Blend blend = shader::Blend::Opaque; // `#pragma blend`: drawn after solid meshes, without writing depth
    std::vector<material::ParamDesc> params;     // of the working shader
    std::vector<shader::Diagnostic> diagnostics; // of the latest compile
    std::vector<std::string> files;              // every file it's built from (hot reload)
    uint64_t revision = 0;                       // bumps on every successful compile
    bool instancedVariant = false;               // compiled with INSTANCED (per-instance model, tint, LOD fade)
    bool piecesVariant = false;
    bool warmed = false;                         // the driver finished it (warm(): its first draw done)                  // compiled with PIECES (a broken thing's pieces: a matrix each, one draw)
    bool depthVariant = false;                   // its vertex section in the shadow depth template (shadow.vs/.fs)
    bool movesVertices = false;                  // has a vertex section (`#pragma vertex`)
    unsigned interaction = 0;                    // interaction map channels its own code reads (InteractionChannel bits)

    // internal
    std::vector<int> locs;  // per param
    std::vector<int> slots; // per param: material map slot for textures, else -1
    std::vector<std::filesystem::file_time_type> stamps;
    std::array<int, kGlobalCount> globals{};
    const void* boundInstance = nullptr;
    uint64_t boundRevision = 0, boundFrame = 0, boundReflection = 0;
    float boundLodFade = 0.0f;
    float boundLodLevel = 0.0f;
    std::unique_ptr<MaterialProgram> instanced; // the INSTANCED variant, compiled on first instanced use
    uint64_t instancedFrom = 0;                 // the revision it was compiled from (stale after a recompile)
    std::unique_ptr<MaterialProgram> depth;     // the depth variant (shadow maps), compiled on first use
    uint64_t depthFrom = 0;
    std::unique_ptr<MaterialProgram> pieces;    // the PIECES variant, compiled on first use
    uint64_t piecesFrom = 0;
};

/// Parameter overrides of a material (a .mat.json, or an implicit one for a bare material).
struct MaterialInstance {
    std::string key;
    std::string material = std::string(material::kDefaultMaterial);
    std::unordered_map<std::string, material::ParamValue> overrides;
    material::GIOverride gi; // custom GI colours (else derived from the parameters)
    bool dirty = false;    // edited since load/save
    uint64_t revision = 1; // bump after editing overrides so the next bind re-uploads

    [[nodiscard]] const material::ParamValue& value(const material::ParamDesc& d) const {
        const auto it = overrides.find(d.name);
        return it == overrides.end() ? d.value : it->second;
    }
    void set(const std::string& name, material::ParamValue v) {
        overrides[name] = std::move(v);
        dirty = true;
        ++revision;
    }
    void reset(const std::string& name) {
        if (overrides.erase(name)) dirty = true, ++revision;
    }

    // internal
    std::filesystem::file_time_type stamp{};
    std::vector<std::pair<int, Texture2D>> textures; // slot -> texture, filled on upload
};

/// Compiles materials, loads instances, hot-reloads both when files change, and binds them
/// for drawing. Needs a GL context for compile()/bind(); everything compiles lazily.
class MaterialLibrary {
public:
    static constexpr std::string_view kVertexTemplate = "engine:shaders/lit.vs";
    static constexpr std::string_view kFragmentTemplate = "engine:shaders/lit.fs";
    static constexpr std::string_view kPostVertexTemplate = "engine:shaders/post.vs";   // for *.post.glsl
    static constexpr std::string_view kPostFragmentTemplate = "engine:shaders/post.fs";
    static constexpr size_t kPostTextures = 2; // texture params per post effect (raylib binds 4 extra; 2 are the engine's)

    explicit MaterialLibrary(AssetManager& assets);
    ~MaterialLibrary();
    MaterialLibrary(const MaterialLibrary&) = delete;
    MaterialLibrary& operator=(const MaterialLibrary&) = delete;

    /// The program for a material key, compiled on first use. Never null.
    MaterialProgram& program(std::string_view materialKey);
    /// Instance by key: a .mat.json, a bare material (no overrides), or "" (MasterLit defaults).
    /// Null only if a .mat.json can't be read.
    MaterialInstance* instance(std::string_view key);

    /// Recompiles; `source` replaces the material file's text (live editing an unsaved buffer).
    /// On failure the previous shader keeps drawing. Returns the new diagnostics.
    const std::vector<shader::Diagnostic>& compile(std::string_view materialKey,
                                                   const std::optional<std::string>& source = {});
    /// Recompiles every loaded program built from `fileKey` (e.g. an edited include), with
    /// `source` as that file's text. Returns diagnostics in that file across them.
    std::vector<shader::Diagnostic> compileDependents(std::string_view fileKey, const std::optional<std::string>& source = {});
    /// Programs compiled so far.
    [[nodiscard]] std::vector<const MaterialProgram*> programs() const;

    /// Checks files for changes (throttled): recompiles materials, reloads unedited instances.
    void poll();

    bool save(MaterialInstance& inst);
    /// Writes a new .mat.json of `materialKey`. False if the file exists or can't be written.
    bool createInstance(std::string_view key, std::string_view materialKey);

    void setEnvironment(const Environment& env) noexcept;
    [[nodiscard]] const Environment& environment() const noexcept { return env_; }
    /// Call once per rendered view, before binding: camera position/forward and shader time.
    /// Clears shadows and GI: a view with them calls setShadows / setGI after this.
    void beginFrame(Vector3 viewPos, Vector3 viewForward, float time) noexcept;
    /// This view's shadow maps (copied; the texture must live until the view is drawn).
    void setShadows(const ShadowFrame& frame) noexcept;
    /// This view's global illumination probes (the texture must live until the view is drawn).
    void setGI(const GIFrame& frame) noexcept;
    /// This view's contact shadows: materials in the prepass darken their indirect light by them.
    /// This view's weather (WeatherRenderer::prepare), until the next beginFrame.
    void setWeather(const WeatherFrame& weather) noexcept;
    /// The interaction map (InteractionMap): tracks in the snow, ripples in puddles. Kept until changed.
    void setInteraction(const InteractionFrame& frame) noexcept;
    /// Retro Precision (include/retro.glsl): vertex snap (px tall, 0 off), world snap (m, 0 off), affine textures (0..1),
    /// and the view's aspect. Kept until changed.
    void setRetro(Vector4 retro) noexcept;
    /// The Frame uniform block, when anything in it moved on since the last upload (before drawing with shaders that read
    /// it but aren't materials: the depth prepass).
    void uploadFrame();
    /// Interaction map channels the materials drawn since the last call read in their own code (interactionRipple,
    /// interactionWater..., interactionSnow...), then starts over: what to ask the map for next frame.
    [[nodiscard]] unsigned takeInteractionUse() noexcept { return std::exchange(interactionUse_, 0u); }
    /// This view's cloud shadow on the ground (CloudRenderer::shadow), until the next beginFrame.
    void setCloudShadow(const CloudShadowFrame& shadow) noexcept;
    void setContactShadows(const AOFrame& ao) noexcept;
    /// This view's half-resolution GI (needs setGI too): materials in the prepass upsample it.
    void setGIBuffer(const GIBuffer& buffer) noexcept;
    /// This view's prepass G-buffer for depth-aware materials (soft particles: softParticle() in
    /// lighting.glsl). The same size as the target being drawn; 0 = none.
    void setSceneDepth(unsigned gbuffer) noexcept;
    /// A material's roughness and metallic (its "roughness" / "metallic" parameters, else 0.6 / 0):
    /// the prepass keeps them for screen-space reflections.
    [[nodiscard]] Vector2 reflectivity(std::string_view instanceKey);
    /// This view's point lights (the first kMaxPointLights).
    void setPointLights(const std::vector<PointLight>& lights) noexcept;
    /// The LOD cross-fade dither for the next binds (LodSelect.hpp): 0 draws every pixel. Per draw.
    void setLodFade(float fade) noexcept { lodFade_ = fade; }
    /// Debug view mode (ViewMode.hpp) for this frame's draws; 0 = the normal lit image.
    void setViewMode(int mode) noexcept { viewMode_ = mode; }
    /// The LOD the next draws use (only the LOD Coloration view reads it).
    void setLodLevel(float level) noexcept { lodLevel_ = level; }
    /// Blob shadows for this frame (Illumination::BlobShadows). Cleared by beginFrame.
    void setBlobShadows(const BlobFrame& blobs) noexcept;
    /// The planar reflection the next binds draw with (null: none, the sky reflection). Per draw: set it
    /// before bind() for each mesh. Cleared by beginFrame.
    void setReflection(const ReflectionFrame* reflection) noexcept;
    /// Materials output linear HDR (a post chain tonemaps) instead of display colors. Cleared by beginFrame.
    void setHdrOutput(bool hdr) noexcept;
    /// A post effect (.post.glsl) with `inst`'s parameters uploaded; null while it has never compiled.
    /// Its texture params are in inst.textures as (slot, texture); slot -> shader.locs[SHADER_LOC_MAP_DIFFUSE + slot].
    MaterialProgram* post(std::string_view effectKey, MaterialInstance& inst);

    /// Its pixels are all solid (it never discards), so the depth prepass may draw it.
    [[nodiscard]] bool opaque(std::string_view instanceKey);
    /// Its back faces are drawn too: a bool parameter twoSided (MasterLit's Two Sided) that's on.
    [[nodiscard]] bool twoSided(std::string_view instanceKey);
    /// How it blends (`#pragma blend`); a broken one draws with MasterLit (opaque).
    [[nodiscard]] shader::Blend blend(std::string_view instanceKey);
    /// Ready to pass to DrawMesh: the instance's shader, uniforms and textures, tinted.
    /// The returned material is shared scratch: valid until the next bind.
    const Material& bind(std::string_view instanceKey, Color tint, bool instanced = false);
    /// The same for a draw of pieces (PIECES: the mesh's vertices name their piece, mesh.boneMatrices move them).
    /// Falls back to the plain program when the variant doesn't compile.
    const Material& bindPieces(std::string_view instanceKey, Color tint);
    /// Compiles that variant of the instance's material now and has the driver finish it (one empty draw), so its
    /// first real draw doesn't hitch. Plain also compiles its shadow depth variant when it moves vertices. Done
    /// already: nothing. Returns whether it did any work.
    bool warm(std::string_view instanceKey, MaterialVariant variant);
    /// Whether draws with this material instance can be instanced: its INSTANCED variant compiles
    /// (it does unless the material's code relies on per-draw uniforms). Compiles it on first ask.
    bool instanceable(std::string_view instanceKey);
    /// Its vertex section moves vertices (`#pragma vertex`): shadow maps must draw it with bindDepth, not a plain depth shader.
    [[nodiscard]] bool movesVertices(std::string_view instanceKey);
    /// Interaction map channels its own code reads (InteractionChannel bits): kInteractWater makes it water (ripples, splashes).
    [[nodiscard]] unsigned readsInteraction(std::string_view instanceKey);
    /// For shadow maps: the instance's vertex section in the depth template, its uniforms and engine textures bound (as
    /// bind). Null if it has no vertex section or that variant doesn't compile. Shared scratch, as bind's.
    const Material* bindDepth(std::string_view instanceKey);

    /// What GI sees on surfaces using this material or instance: its own override, else derived from
    /// the material's parameters (material::deriveGI). Not yet multiplied by a MeshRenderer tint.
    [[nodiscard]] material::GISurface giSurface(std::string_view instanceKey);
    /// The derived surface, ignoring any override (to show next to it in the editor).
    [[nodiscard]] material::GISurface derivedGISurface(std::string_view instanceKey);

    [[nodiscard]] AssetManager& assets() noexcept { return assets_; }
    [[nodiscard]] std::optional<std::string> read(std::string_view key) const;

private:
    MaterialProgram& compileInto(MaterialProgram& p, const std::unordered_map<std::string, std::string>& overlay);
    MaterialProgram* variant(MaterialProgram& p); // its INSTANCED variant if that works, else null
    MaterialProgram* depthVariant(MaterialProgram& p); // its depth variant if it has a vertex section and that works
    MaterialProgram* piecesVariant(MaterialProgram& p); // its PIECES variant if that works, else null
    const Material& bindProgram(MaterialProgram* p, MaterialInstance* inst, Color tint);
    MaterialProgram& resolve(std::string_view instanceKey, MaterialInstance*& inst);
    void upload(MaterialProgram& p, MaterialInstance& inst);
    bool loadInstance(MaterialInstance& inst);
    void checkGeneration();
    Texture2D fallback(const std::string& name);

    AssetManager& assets_;
    uint32_t generation_ = 0;
    uint64_t textureRevision_ = 0; // AssetManager::textureRevision() the instances' textures were bound at
    std::unordered_map<std::string, std::unique_ptr<MaterialProgram>> programs_;
    std::unordered_map<std::string, std::unique_ptr<MaterialInstance>> instances_;
    std::unordered_map<std::string, Texture2D> fallbacks_;
    Material scratch_{};
    Environment env_;
    uint64_t frame_ = 1;
    [[nodiscard]] std::string withParamIncludes(const std::string& source) const;
    unsigned frameBuffer_ = 0;
    uint64_t uploadedFrame_ = 0;
    static constexpr int kFrameBlockSlot = 0; // include/frame.glsl: binding = 0
    Vector3 viewPos_{}, viewForward_{0, 0, -1};
    ShadowFrame shadows_;
    GIFrame gi_;
    GIBuffer giBuffer_;
    unsigned sceneDepth_ = 0;
    AOFrame ao_;
    CloudShadowFrame cloudShadow_;
    WeatherFrame weather_;
    InteractionFrame interaction_;
    unsigned interactionUse_ = 0;
    Vector4 retro_{};
    unsigned weatherTex_ = 0; // sampler2DArray: ripples, drops, drips, puddle noise (weather.glsl)
    bool weatherTexTried_ = false;
    [[nodiscard]] bool shelterOn() const noexcept;
    [[nodiscard]] bool interactionOn() const noexcept; // the interaction map is bound (include/interaction.glsl)
    [[nodiscard]] bool weatherTexOn(); // weather's on and the surface textures are (loaded lazily, once)
    ReflectionFrame reflection_;
    BlobFrame blobs_;
    float lodFade_ = 0.0f;
    float lodLevel_ = 0.0f;
    int viewMode_ = 0;
    uint64_t reflectionSerial_ = 1; // bumps whenever reflection_ changes: programs re-upload it
    int pointCount_ = 0;
    std::array<Vector4, kMaxPointLights> pointPos_{}, pointColor_{}; // xyz + radius, rgb + range
    std::array<Vector4, kMaxPointLights> pointSpot_{}, pointFn_{};   // direction + cos outer, cos inner + pattern + scale + speed
    bool hdr_ = false;
    float time_ = 0.0f;
    double nextPoll_ = 0.0;
};

} // namespace eng
