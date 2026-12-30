#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include <entt/entity/entity.hpp>

#include <raylib.h>
#include <raymath.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/core/Players.hpp"
#include "engine/render/PostSettings.hpp"
#include "engine/physics/PhysicsWorld.hpp"
#include "engine/scene/EntityId.hpp"
#include "engine/script/ScriptValue.hpp"

// Components are plain data. Serialized ones declare kName; to add one, define it here,
// add it to SerializedComponents in SceneSerializer.cpp and give it a write/read overload.
namespace eng {

/// Runtime only (never saved): something listens to this entity's collisions (`when me.hit`), so its
/// physics body reports them. The script system adds and removes it; bodies created later read it.
struct ContactEvents {};

struct Tag {
    static constexpr const char* kName = "Tag";
    std::string name = "Entity";
};

struct TransformComponent {
    static constexpr const char* kName = "Transform";
    Vector3 position{0, 0, 0};
    Quaternion rotation{0, 0, 0, 1};
    Vector3 scale{1, 1, 1};

    [[nodiscard]] Matrix matrix() const noexcept {
        return MatrixMultiply(MatrixMultiply(MatrixScale(scale.x, scale.y, scale.z), QuaternionToMatrix(rotation)),
                              MatrixTranslate(position.x, position.y, position.z));
    }
};

/// Which players' views draw a mesh (split screen). Hidden meshes still cast shadows.
enum class Visibility : uint8_t {
    Everyone,
    Owner,  ///< only its owner's view: a waypoint or marker for one player
    Others, ///< everyone but its owner: your own first-person body, seen by the other players
    Debug,  ///< only in debug views (the editor, the debug overlay): markers, waypoints, notes. Casts no shadow
};

struct MeshRenderer {
    static constexpr const char* kName = "MeshRenderer";
    ModelHandle model;
    Color tint = WHITE;
    std::string material; // .mat.json / .material.glsl key; "" = MasterLit defaults
    bool isStatic = false; // never moves: part of the static geometry GI rays hit (StaticGeometry.hpp)
    Visibility visibleTo = Visibility::Everyone; // by owner (Owner, inherited); shared views draw everything
    bool castShadow = true; // in shadow maps (cascades, far shadows) and as a blob (Blob Shadows)
    Vector3 pivot{};        // the point of the model (its own space) that is the entity's origin: pivot.center / .bottom
};

/// Where a MeshRenderer's model is drawn: its own transform, moved so `pivot` sits at the entity's origin, then `world`.
[[nodiscard]] inline Matrix meshMatrix(const Model& model, const MeshRenderer& mr, const Matrix& world) {
    return MatrixMultiply(MatrixMultiply(model.transform, MatrixTranslate(-mr.pivot.x, -mr.pivot.y, -mr.pivot.z)), world);
}
/// The model's meshes' box in their own space: what meshMatrix() places. (raylib's GetModelBoundingBox already applies
/// model.transform, which meshMatrix applies too: a centred cylinder's box would sit half its height too low.)
[[nodiscard]] inline BoundingBox meshBounds(const Model& model) {
    if (model.meshCount <= 0) return {};
    BoundingBox b = GetMeshBoundingBox(model.meshes[0]);
    for (int i = 1; i < model.meshCount; ++i) {
        const BoundingBox m = GetMeshBoundingBox(model.meshes[i]);
        b = {Vector3Min(b.min, m.min), Vector3Max(b.max, m.max)};
    }
    return b;
}

struct RigidBody {
    static constexpr const char* kName = "RigidBody";
    BodyType type = BodyType::Dynamic;
    float density = 1.0f;
    float friction = 0.6f;
    float restitution = 0.0f;
    bool lockRotation = false; // stays upright: players, characters (and a camera attached to them)
};

/// Collider size is in local units and gets multiplied by TransformComponent::scale.
struct Collider {
    static constexpr const char* kName = "Collider";
    ColliderShape shape = ColliderShape::Box;
    Vector3 halfExtents{0.5f, 0.5f, 0.5f};
    float radius = 0.5f;
    bool trigger = false; // overlap events (`when me.enter`) instead of collisions
};

/// A Swag program driving this entity. `me` in the script is this entity.
struct Script {
    static constexpr const char* kName = "Script";
    std::string path; // relative to assets/scripts, e.g. "player.swag"
    /// Values for the script's `arg`s set in the inspector (only the ones changed from the default).
    std::map<std::string, ScriptValue> args;
};

/// Which local player controls this entity and everything attached under it: its scripts' `input`
/// reads that player's controls, its HUD draws in that player's part of a split screen, and its
/// camera is that player's view. Without an Owner anywhere above it an entity is shared (kAnyPlayer):
/// it reads anyone's input and its HUD covers the whole screen. Saved as "player": 1..kMaxPlayers.
struct Owner {
    static constexpr const char* kName = "Owner";
    PlayerId player = 0;
};

/// Where a joining player's character appears (World Settings > Player Prefab): one for a given
/// player, or for anyone. Saved as "player": 0 (anyone) or 1..kMaxPlayers.
struct PlayerStart {
    static constexpr const char* kName = "PlayerStart";
    PlayerId player = kAnyPlayer;
};

/// This flat mesh mirrors the scene on its top side (local +Y, at the top of the mesh's bounds):
/// floors, water, mirrors (stand one up). Needs Project Settings > Rendering > Planar Reflections on;
/// how sharp it is follows the material's roughness. Meshes on the same plane share one reflection.
struct PlanarReflection {
    static constexpr const char* kName = "PlanarReflection";
    float strength = 1.0f;     // 0..1: how much of the sky reflection it replaces
    float distortion = 0.02f;  // how much bumpy materials (bump strength) ripple it
};

/// How the world partition (World Settings > Partition) treats this entity during Play. Without
/// this, a top-level entity with a mesh or physics body is put away when every player is far from
/// its cell and comes back (fresh, from how it was) when someone nears.
struct Streaming {
    static constexpr const char* kName = "Streaming";
    bool alwaysLoaded = true; // never put away (a boss, a quest giver, anything scripts must always reach)
};

/// Play renders through the primary camera (looking down the entity's local -Z). Physical, it's a
/// cine camera (Unreal's): a sensor (filmback) and a lens set the view, and with depth of field on,
/// the lens's aperture and focus blur what's in front of and behind the focus distance
/// (scene/CameraLens.hpp has the maths).
struct CameraComponent {
    static constexpr const char* kName = "Camera";
    float fov = 60.0f; // vertical degrees (when not physical)
    bool primary = true;
    bool physical = false;
    float sensorWidth = 36.0f, sensorHeight = 24.0f; // mm: full frame
    float focalLength = 35.0f;                        // mm
    float aperture = 2.8f;                            // f-stop: lower = blurrier
    float focusDistance = 5.0f;                       // metres
    bool depthOfField = false; // a non-physical camera uses its fov as the lens (sensor size still counts)
    bool autoFocus = false;    // focus on whatever's in the middle of the view
    float maxBlur = 2.0f;      // the widest blur, % of the view's height (the cost grows with it)
};

/// Attached to another entity: this entity's TransformComponent is then relative to it.
/// Serialized by SceneSerializer as an index (entity ids aren't stable across loads).
/// Change it with hierarchy::attach, which keeps the world pose and refuses cycles.
struct Parent {
    entt::entity id = entt::null;
};

/// Keeps this entity (a camera) on an arm behind its parent, like Unreal's spring arm: at `length`
/// from a pivot point on the parent, aimed by yaw/pitch, smoothed (lag) and pulled in when
/// something gets between the pivot and the camera. Active during Play; scripts steer yaw/pitch.
struct CameraArm {
    static constexpr const char* kName = "CameraArm";
    Vector3 offset{0.0f, 1.2f, 0.0f}; // pivot, relative to the parent (e.g. head height)
    float length = 5.0f;
    float yaw = 0.0f;    // degrees around the up axis, 0 = looking north (-Z)
    float pitch = -15.0f; // degrees, negative looks down
    bool followParentYaw = false; // turn with the parent (else the body can turn under the camera)
    float lag = 12.0f;   // how quickly the camera catches up (0 = rigid)
    float probeRadius = 0.25f;
    bool collide = true;
};

/// A point or spot light: lights surfaces around it (the lit shader's lights, the 16 that matter most
/// to each view) and global illumination bounces it. Shines from the entity's position; a spot along
/// the entity's forward (-Z, like a camera).
struct Light {
    static constexpr const char* kName = "Light";
    enum class Type : uint8_t { Point, Spot };
    /// Light functions (Unreal's): change it over time (Pulse, Strobe, Siren: a turning beam) or
    /// pattern it on what it lights (Blinds, Leaves: dappled shade, Caustics: light through water).
    enum class Function : uint8_t { None, Pulse, Strobe, Siren, Blinds, Leaves, Caustics };
    Color color{255, 214, 170, 255}; // warm white
    float intensity = 6.0f;          // brightness 1 m away
    float range = 8.0f;              // metres: it fades to nothing there
    float radius = 0.1f;             // the bulb's size: closer than this it gets no brighter
    float flicker = 0.0f;            // 0 steady .. 1 a lot (fire, candles)
    Type type = Type::Point;
    float innerAngle = 20.0f, outerAngle = 35.0f; // spot: degrees off its axis, full inside, fading to the outer
    Function function = Function::None;
    float functionScale = 1.0f, functionSpeed = 1.0f; // the pattern's size (metres-ish) / how fast it moves
    float functionIntensity = 1.0f;                   // 0 = no effect .. 1 = full (pattern depth, pulse/strobe depth)
};

/// Sprays camera-facing particles (Particles.hpp simulates and draws them; the editor previews them).
/// Everything is here: no separate effect asset yet. Spawned along the entity's local +Y.
struct ParticleEmitter {
    static constexpr const char* kName = "ParticleEmitter";
    static constexpr const char* kUnlit = "engine:materials/ParticleUnlit.material.glsl"; // additive glow
    static constexpr const char* kLit = "engine:materials/ParticleLit.material.glsl";     // lit, see-through puffs
    static constexpr const char* kDithered = "engine:materials/ParticleDithered.material.glsl"; // masked dither: no sorting, writes depth
    enum class Mode : uint8_t { Continuous, Burst };
    enum class Shape : uint8_t { Point, Sphere, Box };

    bool playing = true;               // emits (off: what's alive finishes)
    Mode mode = Mode::Continuous;
    float rate = 40.0f;                // particles per second (Continuous)
    int burstCount = 60;               // per burst (Burst)
    float burstInterval = 2.0f;        // seconds between bursts; 0 = one burst (Reset fires it again)
    int maxParticles = 1000;           // alive at once
    Shape shape = Shape::Point;
    float radius = 0.25f;              // sphere radius / box half size (local, times the entity's scale)
    float spread = 20.0f;              // degrees off local +Y (180: every direction)
    float speed = 3.0f, speedRandom = 0.3f; // m/s, +- fraction
    float lifetime = 1.5f, lifetimeRandom = 0.25f; // seconds, +- fraction
    float gravity = 0.0f;              // times 9.81 m/s^2 down (negative rises)
    float drag = 0.0f;                 // velocity lost per second
    float sizeStart = 0.25f, sizeEnd = 0.05f, sizeRandom = 0.2f; // metres (times the entity's scale), +- fraction
    Color colorStart{255, 200, 80, 255}, colorEnd{255, 60, 20, 255}; // over its life
    float fadeIn = 0.1f, fadeOut = 0.5f; // seconds to appear / disappear
    float spin = 0.0f;                 // radians per second, random +- this
    bool worldSpace = true;            // left behind when the emitter moves (off: they move with it)
    float duration = 0.0f;             // seconds it emits for after starting (0: forever)
    bool destroyWhenDone = false;      // Play: the entity goes once it has stopped emitting and its last particle died
    std::string material = kUnlit;     // a particle material (instance), see content/materials/Particle*
};

/// Components a file has that no code here knows: a game component whose C++ isn't built into this
/// editor, or one from a newer engine. Kept as JSON text and written back unchanged, so opening and
/// saving a level never loses them.
struct UnknownComponents {
    std::map<std::string, std::string> json; // name -> its JSON
};

// --- Runtime-only (never serialized) -----------------------------------------

/// Forces a script asked for this tick (me.push / me.accelerate), applied on every physics step
/// until the script's next tick: the same push does the same thing at any script or physics rate.
struct HeldForce {
    Vector3 force{};        // newtons (heavier things move less)
    Vector3 acceleration{}; // m/s^2 (the same for any mass)
};

/// Where a camera arm actually is (after lag and collision).
struct ArmState {
    Vector3 position{};
};

/// Camera shake: trauma 0..1 from impacts (script: cam.shake(0.3)), decays over time. The view
/// shakes by trauma squared, so small bumps are subtle and big hits are strong.
struct CameraShake {
    float trauma = 0.0f;
};

/// Live Box3D body. Removing it destroys the body; Scene recreates it next fixed step.
struct PhysicsBody {
    BodyId id = 0;
};

/// Runtime: no physics body while it's on (a pickup in a hand). Its RigidBody and Collider stay, and
/// the body comes back where it is when this goes.
struct PhysicsOff {};

/// Post Process (Unreal's Post Process Volume): rendering and post processing for this level, on top
/// of the project's. Each ticked section replaces the project's; unbound, it applies everywhere,
/// else only while the camera is inside its box (a 1 m cube scaled by the entity's Transform). Of
/// those that apply, the highest priority wins (ties: the newest).
struct PostProcess {
    static constexpr const char* kName = "PostProcess";
    int priority = 0;
    bool unbound = true;
    struct Overrides {
        bool tonemap = false, bloom = false, reflections = false, lightShafts = false, effects = false, exposure = false;
        friend bool operator==(const Overrides&, const Overrides&) = default;
    } overrides;
    PostSettings settings; // the ticked sections come from here
    float exposure = 1.0f; // replaces World Settings' exposure (when ticked)
};

/// Plays a sequence (scene/Sequence.hpp) in the game: from the start of Play, or when a script says
/// (`me.playSequence()`). Bindings by name resolve from this entity, so a prefab carries its own.
struct SequencePlayer {
    static constexpr const char* kName = "SequencePlayer";
    std::string sequence;    // asset key: sequences/Intro.sequence.json
    bool playOnStart = true;
    bool loop = false;
    float speed = 1.0f;
    bool cameraCuts = true;  // its camera cut track takes over the view while it plays
    // Playing now (not saved):
    bool playing = false, started = false;
    float time = 0.0f;
};

/// The camera a playing sequence cuts to: playerCamera looks through it (runtime only).
struct SequenceCamera {};

/// Switched off: not drawn, no physics body, its script paused (`me.active = false`, pooled entities).
struct Inactive {};

/// Made by the game while it runs (debris, effects): never saved or copied (with everything under it), and
/// removed when the simulation stops.
struct Transient {};

/// Hidden in the editor's view (H, the Hierarchy's eye): not drawn, lit by or picked, but otherwise
/// all there (physics, scripts). The editor sets it; never saved, and never on during Play.
struct Hidden {};

/// Came from world.take("Prefab"): me.recycle() returns it to that prefab's pool.
struct Pooled {
    std::string prefab; // lowercase prefab name
};

/// Pose at the previous fixed step, used to interpolate rendering between steps.
struct PreviousPose {
    Vector3 position;
    Quaternion rotation;
};

/// -Z rotated by `rotation`: where an entity (or camera) faces.
[[nodiscard]] inline Vector3 forwardOf(Quaternion rotation) noexcept { return Vector3RotateByQuaternion({0, 0, -1}, rotation); }
/// Forward relative to the parent; hierarchy::worldPose gives the world rotation.
[[nodiscard]] inline Vector3 forwardOf(const TransformComponent& t) noexcept { return forwardOf(t.rotation); }

} // namespace eng
