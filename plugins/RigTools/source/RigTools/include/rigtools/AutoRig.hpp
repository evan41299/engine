#pragma once
// Auto-rigging a humanoid mesh onto the Unreal mannequin's skeleton (engine/anim/Mannequin.hpp), from a few markers
// (Mixamo's: chin, groin, wrists, elbows, knees). The mesh stands Y up, facing +Z (its left is +X) in any pose close
// to A or T; guess() places the markers from its proportions, the user nudges them, skeleton() puts every joint
// inside the body (slice centres), skin() spreads weights by bone heat (Baran & Popovic's Pinocchio: heat diffusion
// over the surface from each bone, so weights don't bleed across gaps), rigged() packs it for anim::save.
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include <raylib.h>

#include <engine/anim/AnimAsset.hpp>
#include <engine/anim/Skeleton.hpp>

namespace rigtools {

namespace anim = eng::anim;

enum class Marker : uint8_t { Chin, Groin, LeftWrist, RightWrist, LeftElbow, RightElbow, LeftKnee, RightKnee };
inline constexpr int kMarkers = 8;
[[nodiscard]] const char* markerName(Marker m);
[[nodiscard]] std::optional<Marker> mirrorOf(Marker m); // its other side (none for chin and groin)

struct Markers {
    std::array<Vector3, kMarkers> at{};
    std::array<bool, kMarkers> placed{};
    [[nodiscard]] Vector3 operator[](Marker m) const { return at[static_cast<size_t>(m)]; }
    [[nodiscard]] bool complete() const;
    void set(Marker m, Vector3 p) { at[static_cast<size_t>(m)] = p, placed[static_cast<size_t>(m)] = true; }
    /// <model>.rig.json: the markers and where the rig was written.
    bool save(const std::filesystem::path& file, const std::string& output) const;
    static std::optional<Markers> load(const std::filesystem::path& file, std::string* output = nullptr);
};

/// The mesh welded into one surface (vertices at the same place merged), in the model's own space through its
/// transform (import turns included): what everything else works on.
struct Surface {
    std::vector<Vector3> points, normals;
    std::vector<uint32_t> triangles;          // 3 a triangle, into points
    std::vector<std::vector<uint32_t>> remap; // per mesh, per vertex: its point
    Vector3 min{}, max{};
    [[nodiscard]] float height() const noexcept { return max.y - min.y; }
    [[nodiscard]] float midX() const noexcept { return (min.x + max.x) * 0.5f; }
};
[[nodiscard]] Surface weld(const Model& model);

/// The middle of the body at p: the centre of the surface's slice there, across `axis`, within `radius` of p
/// (p's own position along the axis kept). p itself if the slice is empty.
[[nodiscard]] Vector3 centre(const Surface& s, Vector3 p, Vector3 axis, float radius);
/// Markers where a humanoid of the mesh's proportions would have them.
[[nodiscard]] Markers guess(const Surface& s);
/// The same point on the body's other side (mirrored across its middle in x).
[[nodiscard]] Vector3 mirrored(const Surface& s, Vector3 p);

/// The mannequin's 89 bones placed in the body (rest rotations identity: bones are offsets).
[[nodiscard]] std::shared_ptr<anim::Skeleton> skeleton(const Surface& s, const Markers& m);

/// Per point: up to four bones and their weights (summing to 1).
struct Weights {
    std::vector<std::array<uint8_t, 4>> joints;
    std::vector<std::array<float, 4>> weights;
};
struct SkinOptions {
    int threads = 0;          // 0: as many as the machine has
    float falloff = 1.0f;     // the heat's pull toward the nearest bone (higher: stiffer, sharper joints)
};
[[nodiscard]] Weights skin(const Surface& s, const anim::Skeleton& skeleton, const SkinOptions& options = {});
/// Bones that carry weight (not root, IK helpers, interaction, center of mass).
[[nodiscard]] bool deforms(std::string_view bone);

/// The rigged model, ready for anim::save: each mesh with its weights, positions and normals through the model's
/// transform (import turns baked in), the source file's main material.
[[nodiscard]] anim::SaveData rigged(const Model& model, const Surface& s, std::shared_ptr<const anim::Skeleton> skeleton, const Weights& w,
                                    const std::filesystem::path& sourceFile, const std::filesystem::path& imageDir);

} // namespace rigtools
