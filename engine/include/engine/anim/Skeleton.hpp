#pragma once
// Skeletons and animation clips (Unreal's Skeleton / AnimSequence): plain data and the math that plays them.
// A clip names its bones, so it plays on any skeleton with those names: every clip made for the Unreal
// mannequin's skeleton plays on a mesh rigged to it (Mannequin.hpp), whoever made the mesh.
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <raylib.h>

namespace eng::anim {

/// A bone's place relative to its parent: translate, rotate, scale (applied scale first).
struct Xform {
    Vector3 t{0, 0, 0};
    Quaternion r{0, 0, 0, 1};
    Vector3 s{1, 1, 1};
};
[[nodiscard]] Matrix toMatrix(const Xform& x);
/// Between a and b (rotation by the shorter way round).
[[nodiscard]] Xform mix(const Xform& a, const Xform& b, float t);

struct Skeleton {
    std::vector<std::string> names;
    std::vector<int> parents;        // -1: a root
    std::vector<Xform> bind;         // at rest, relative to the parent
    std::vector<Matrix> inverseBind; // a vertex, as the mesh has it, into its bone's space
    std::vector<int> order;          // parents before children (model-space passes go in this order)
    Matrix above{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; // above the roots in the file (an "Armature" node's turn/scale)

    [[nodiscard]] size_t size() const noexcept { return names.size(); }
    [[nodiscard]] int find(std::string_view name) const; // -1: none
    /// Fills `order` from `parents` (after building one by hand).
    void sortBones();
};

enum class Path : uint8_t { Translation, Rotation, Scale };
enum class Interp : uint8_t { Step, Linear, Cubic };

/// One bone's translation, rotation or scale over time. Cubic keys are (in-tangent, value, out-tangent).
struct Channel {
    std::string bone;
    Path path = Path::Rotation;
    Interp interp = Interp::Linear;
    std::vector<float> times;    // seconds, rising
    std::vector<Vector4> values; // xyz (+w for rotations)
    bool hasRest = false;        // rotations: its bone's rest rotation on the skeleton it was made on (retargeting)
    Quaternion rest{0, 0, 0, 1};
};

struct Clip {
    std::string name;
    float duration = 0.0f;
    std::vector<Channel> channels;
    float pelvisHeight = 0.0f; // its own skeleton's hip height at rest, if its file had one (retargeting scales moves by it)
};

/// Each bone's place this moment, relative to its parent.
using Pose = std::vector<Xform>;

/// How a clip's moves apply to a skeleton that isn't the one it was made on (Unreal's translation retargeting).
enum class Retarget : uint8_t {
    Animation, // every channel as recorded: right on the skeleton it was made for
    Skeleton,  // rotations only, as turns from the clip skeleton's rest onto this one's (bones keep their own lengths and
               // rest angles); the root and pelvis still move (scaled by hip height)
};

/// Which bone each of a clip's channels drives on a skeleton (by name; -1: it has no such bone or it's left out).
struct Binding {
    std::vector<int> bones;
    std::vector<float> scale;      // per channel: translations scaled by (retargeted root motion)
    std::vector<Quaternion> turn;  // per channel: rotations times this (retargeted: from its rest onto ours)
};
[[nodiscard]] Binding bind(const Clip& clip, const Skeleton& skeleton, Retarget retarget);

/// Writes the clip's bound channels at `time` over `pose` (start it from the bind pose: unanimated bones stay there).
void sample(const Clip& clip, const Binding& binding, float time, Pose& pose);
/// a becomes a..b at t (crossfades).
void blend(Pose& a, const Pose& b, float t);
/// Each bone in the model's space (through `above`).
void modelSpace(const Skeleton& skeleton, const Pose& pose, std::span<Matrix> out);
/// What skinning needs: each bone's move from the mesh's rest to now (model space * inverse bind).
void palette(const Skeleton& skeleton, std::span<const Matrix> model, std::span<Matrix> out);

} // namespace eng::anim
