#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json_fwd.hpp>
#include <raylib.h>

namespace eng {

class Scene;
class MaterialLibrary;
struct MeshRenderer;
struct StaticMesh;
struct Instance;
struct StaticMesh;
struct ProjectSettings;

/// Something a subsystem draws that isn't an entity (terrain chunks): culled, shadowed and lit like
/// any mesh. `revision` changes when the model's contents change in place (its address doesn't).
struct SubsystemDraw {
    const MeshRenderer* renderer;
    const Model* model;
    Matrix transform;
    Vector3 center, extent; // world bounds
    uint64_t revision = 0;
    const std::vector<Instance>* particles = nullptr; // set: particle cards (model and transform unused: builtin:quad, one instanced draw)
    /// Set: the model's vertices name their piece (bone id 0) and each piece moves by its matrix here (in the draw's
    /// space), meshes in turn taking kPiecesPerMesh each. One draw for all of a broken thing's pieces (PIECES variant).
    /// A zero matrix hides a piece. Must stay valid until the frame is drawn.
    std::span<const Matrix> pieces{};
    bool shadowOnly = false; // only cast its shadow (views draw it in parts instead: noShadow draws)
    bool noShadow = false;   // drawn in views, no shadow (a shadowOnly draw casts it)
    uint8_t shadowCascades = 255; // casts into only the nearest this many shadow cascades (moving debris: the far ones don't see it)
};
inline constexpr int kPiecesPerMesh = 128; // pieces a mesh of a pieces model (each vertex names its piece in a byte)

/// A material's shader variant something will draw with (shaders compiled up front, behind the loading screen:
/// ShaderWarmup).
enum class MaterialVariant : uint8_t { Plain, Instanced, Pieces, Depth };
struct MaterialUse {
    std::string material; // a material instance key ("": the default)
    MaterialVariant variant = MaterialVariant::Plain;
};

/// What a view asks subsystems to draw (SceneSubsystem::collectDraws).
struct DrawRequest {
    Vector3 viewer{};
    bool staticMeshes = true;  // the view shows static meshes (Show flags)
    bool movableMeshes = true; // ...and movable ones
    float alpha = 1.0f;        // between the last two physics steps (moving things are drawn interpolated)
    float pixelAngle = 0.0f;   // radians a pixel of this view covers (0: unknown): what's smaller can be left out
};

/// A per-level system a plugin adds to every Scene (Unreal's world subsystems): the terrain is one.
/// It keeps its own settings (saved in the scene's "world" under settingsKey(), undoable like the rest)
/// and plugs into the frame through the hooks below. Register a factory from a plugin module's
/// startup() with scene_subsystems::add, remove it in shutdown().
///
/// While its plugin is off, a level's settings for it are kept as they were and saved back unchanged.
class SceneSubsystem {
public:
    explicit SceneSubsystem(Scene& scene) : scene_(scene) {}
    virtual ~SceneSubsystem() = default;
    SceneSubsystem(const SceneSubsystem&) = delete;
    SceneSubsystem& operator=(const SceneSubsystem&) = delete;

    // ---- settings ----
    /// Its key in the scene file's "world" object.
    [[nodiscard]] virtual const char* settingsKey() const = 0;
    virtual void readSettings(const nlohmann::json& j) = 0;
    virtual void writeSettings(nlohmann::json& j) const = 0;
    /// Back to defaults (a new or cleared scene).
    virtual void resetSettings() = 0;

    // ---- simulation (main thread) ----
    /// Every physics step while simulating, before Box3D steps (bodies of new entities already exist).
    virtual void beforePhysicsStep(float /*dt*/) {}
    /// Every physics step while simulating, after Box3D stepped and moved bodies were written back (its
    /// events, such as hits, are this step's).
    virtual void afterPhysicsStep(float /*dt*/) {}
    /// A blast (Scene::explode, world.explode), before it pushes the bodies around it.
    virtual void explosion(Vector3 /*at*/, float /*radius*/, float /*energy*/) {}
    /// Play starts with these Project Settings (its plugins' own are in settings.plugins).
    virtual void configure(const ProjectSettings& /*settings*/) {}
    /// Simulation stopped (or the scene was cleared): drop what it made in the physics world.
    virtual void stoppedSimulating() {}
    /// Play starts (Scene::setSimulating(true)): before any body is made (dynamic bodies leave their parents then).
    virtual void startedSimulating() {}

    // ---- rendering (render thread, GL current) ----
    /// What this view should draw.
    virtual void collectDraws(const DrawRequest& /*view*/, std::vector<SubsystemDraw>& /*out*/) {}
    /// Shader variants it will draw with that the level's entities don't show (compiled at load: no hitch later).
    virtual void materialsUsed(std::vector<MaterialUse>& /*out*/) const {}
    /// Triangles global illumination bounces light off, and a hash that changes when they do.
    virtual void appendStaticGeometry(MaterialLibrary& /*materials*/, std::vector<StaticMesh>& /*out*/) const {}
    [[nodiscard]] virtual uint64_t staticGeometryHash(MaterialLibrary& /*materials*/) const { return 0; }
    /// The same for things made of many parts that come and go one by one (a broken wall's standing pieces): GI then
    /// re-traces only around the parts that changed. Visit each with an id (stable while it's the same part), a key that
    /// changes when it looks or sits different, and its triangles (only asked for when the key is new).
    using StaticPartVisitor = std::function<void(uint64_t id, uint64_t key, const std::function<StaticMesh()>& mesh)>;
    virtual void visitStaticParts(MaterialLibrary& /*materials*/, const StaticPartVisitor& /*visit*/) const {}

    // ---- queries ----
    /// Ground height at (x, z) if this subsystem has ground there (scripts' world.groundHeight).
    [[nodiscard]] virtual std::optional<float> groundHeight(float /*x*/, float /*z*/) const { return std::nullopt; }
    /// Where a ray first meets its ground (editor drops and placement).
    [[nodiscard]] virtual std::optional<Vector3> raycastGround(Vector3 /*from*/, Vector3 /*direction*/, float /*maxDistance*/) const {
        return std::nullopt;
    }

protected:
    Scene& scene_;
};

namespace scene_subsystems {
using Factory = std::function<std::unique_ptr<SceneSubsystem>(Scene&)>;
/// Every Scene gets one of these (now and from now on). `name` identifies the registration.
void add(std::string name, Factory factory);
/// Scenes drop theirs (keeping its settings in the level, unchanged).
void remove(std::string_view name);
struct Entry {
    std::string name;
    Factory factory;
};
[[nodiscard]] const std::vector<Entry>& all();
/// Changes on every add/remove (Scenes catch up when they next look).
[[nodiscard]] uint64_t generation();
} // namespace scene_subsystems

} // namespace eng
