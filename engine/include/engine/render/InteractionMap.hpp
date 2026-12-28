#pragma once

#include <entt/entity/registry.hpp>
#include <raylib.h>

#include <cstdint>
#include <limits>
#include <unordered_map>
#include <vector>

namespace eng {

class Scene;
class MaterialLibrary;

/// What moving bodies do to the world around the camera, for shaders to read (engine:shaders/include/interaction.glsl):
/// one RGBA32F texture, world-pinned and wrapping as the camera moves, channel packed. Each channel is written only
/// while something asks for it (InteractionRequest), through a colour mask, and a texture exists only while any is
/// asked for: a game that uses none pays nothing.
///
///   R  snow       the lowest bottom of any collider that went through (1e9: none): tracks (min blend; snow refills it)
///   G  water      height of the ripple surface (m): bodies moving through puddles push it, a wave simulation spreads it
///   B  water      its velocity (the simulation's other half)
///   A  free       (grass bending, fog...)
///
/// Every dynamic or kinematic RigidBody with a solid Collider presses in as its shape: a sphere, a capsule or a box
/// (a hull: its box).
enum InteractionChannel : unsigned {
    kInteractSnow = 1u << 0,  // R
    kInteractWater = 1u << 1, // G, B (simulated: the map is double-buffered while it's on)
};

struct InteractionSettings {
    int resolution = 512;   // texels a side (128 .. 2048)
    float coverage = 64.0f; // m a side, centred on the camera
    bool operator==(const InteractionSettings&) const = default;
};

/// What this frame needs written: the channels, and their per-frame parameters.
struct InteractionRequest {
    unsigned channels = 0;
    float snowRefill = 0.0f; // m/s the snow channel's tracks fill back in (falling snow)
    float snowDepth = 0.0f;  // m the snow stands on open ground: bodies lower than that are in it (contacts)
    float wake = 1.0f;       // how hard moving bodies push the water
    float waveSpeed = 1.0f;  // how fast ripples run (times the default)
    float waveFade = 1.0f;   // how long they last (times the default)
    float rippleLook = 1.0f; // how strongly they bend what reads them (interactionRipple)
    bool wetGround = false;  // all ground holds water (rain: puddles anywhere); else only water materials do
};

/// A body moving through the snow or the water this frame (InteractionMap::contacts): what kicks up spray.
struct InteractionContact {
    Vector3 point;    // under it, where it meets the ground (world)
    Vector3 velocity; // m/s
    float size;       // its footprint's radius (m)
    unsigned channel; // kInteractSnow or kInteractWater
};

/// For the lit shaders (MaterialLibrary::setInteraction): the texture, where it lies, which channels hold data.
struct InteractionFrame {
    unsigned texture = 0;
    Vector4 area{};        // texel size (m), its corner in world texels (x, z), resolution
    unsigned channels = 0; // InteractionChannel bits written this frame
    float rippleLook = 1.0f;
    [[nodiscard]] bool active() const noexcept { return texture != 0 && channels != 0; }
};

class InteractionMap {
public:
    explicit InteractionMap(MaterialLibrary& materials) noexcept : materials_(materials) {}
    ~InteractionMap();
    InteractionMap(const InteractionMap&) = delete;
    InteractionMap& operator=(const InteractionMap&) = delete;

    /// A new resolution or coverage drops what's in the map (it starts over).
    void configure(const InteractionSettings& s);
    /// Scrolls the window to the camera and writes the requested channels. Nothing requested: frees the map.
    void update(const Scene& scene, const Camera3D& camera, const InteractionRequest& request);
    void release();

    [[nodiscard]] const InteractionFrame& frame() const noexcept { return frame_; }
    [[nodiscard]] const InteractionSettings& settings() const noexcept { return settings_; }
    /// Water: what a body stands on, or wades in, whose material reads the ripples (interactionRipple: MaterialLibrary::
    /// readsInteraction), or any ground while it's wet (InteractionRequest::wetGround). Wading: a trigger Collider with
    /// a water material is a body of water, its top the surface (a pond, a river: deep water you walk through).
    /// Bodies moving through the snow or water this frame (standing on something, lower than the snow's depth /
    /// in reach of puddles). Needs the physics world (while simulating): it looks for the ground under each.
    [[nodiscard]] const std::vector<InteractionContact>& contacts() const noexcept { return contacts_; }

    /// Read back (slow: tests): the snow channel at p (1e9: nothing pressed, or off the map), the water height.
    [[nodiscard]] float snowCeilingForTest(Vector3 p) const;
    [[nodiscard]] float waterForTest(Vector3 p) const;

private:
    bool ready();
    void quad(int x0, int z0, int x1, int z1) const; // world texels, drawn where they wrap to
    void simulate(float dt);
    [[nodiscard]] Vector4 texelAt(Vector3 p) const;
    [[nodiscard]] bool isWater(const entt::registry& reg, entt::entity e) const; // its material reads the ripples

    MaterialLibrary& materials_;
    InteractionSettings settings_;
    InteractionFrame frame_;
    RenderTexture2D maps_[2]{}; // [cur_]: the current one; the other only while a simulated channel is on
    int cur_ = 0;
    Shader shader_{};
    unsigned vao_ = 0;
    bool tried_ = false;
    unsigned active_ = 0; // channels holding data
    int x_ = std::numeric_limits<int>::min(), z_ = 0;
    double time_ = -1.0;
    float simCarry_ = 0.0f;
    std::unordered_map<uint32_t, Vector3> last_; // each body's position last frame (how far it moved: its wake)
    std::vector<InteractionContact> contacts_;
    Vector2 wave_{1.2f, 0.985f};                 // the simulation: stiffness, damping per step
};

} // namespace eng
