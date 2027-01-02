#pragma once
// Plays skeletal animation on a MeshRenderer whose model is rigged (a glTF with a skin): the Animator
// component says what plays; anim::update() poses the skeleton each frame and hands the renderer the
// bone matrices (SkinPose), which the PIECES shader variants skin on the GPU in every pass.
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <entt/entity/fwd.hpp>
#include <raylib.h>

#include "engine/anim/AnimAsset.hpp"
#include "engine/anim/Skeleton.hpp"

namespace eng {

class Fields;
class Scene;

struct Animator {
    static constexpr const char* kName = "Animator";
    enum class Moves : uint8_t { Auto, AsRecorded, KeepProportions };
    std::string clip;       ///< what plays (a clip of the model's file or of `animations`)
    std::string animations; ///< a file of more clips (an animation pack, .glb); its bones matched by name
    float speed = 1.0f;
    bool loop = true;
    bool playOnStart = true;
    float blendTime = 0.2f; ///< s to crossfade when the clip changes
    Moves moves = Moves::Auto; ///< clips from another file: keep this mesh's bone lengths (Auto) or take every move as recorded
    float lodDistance = 25.0f; ///< m: posed every frame within this of the nearest viewer, every 2nd out to twice it, every 4th past (0: always)
    void fields(Fields& f);
};

/// A pose set by hand (Unreal's Control Rig, FK): bones turned (and moved) over whatever the clip does, by Weight. The
/// Sequencer keys it ("bones.thigh_l.rotation" is a rotation track), the pose tools in the viewport edit it, and
/// anim::bake() turns the result into a clip. Saved with the level, so it also poses a character that plays nothing.
struct BonePose {
    static constexpr const char* kName = "BonePose";
    struct Bone {
        Quaternion rotation{0, 0, 0, 1}; // relative to its parent, like the skeleton's own
        bool moved = false;              // translation set too (hips, root)
        Vector3 translation{};
    };
    std::map<std::string, Bone> bones;
    float weight = 1.0f; // 0: the clip as it is, 1: these bones as set
};

/// An Animator's state while playing (not saved): the pose the renderer skins with.
struct SkinPose {
    struct Layer {
        std::shared_ptr<const anim::Asset> from; // keeps the clip alive through reloads
        const anim::Clip* clip = nullptr;
        anim::Binding binding;
        float time = 0.0f;
    };
    std::shared_ptr<const anim::Asset> model; // the mesh's file: its skeleton
    std::shared_ptr<const anim::Asset> extra; // Animator::animations
    std::string modelKey, extraKey;
    Layer now, before;              // before: fading out
    float fade = 1.0f, fadeTime = 0.0f; // 0..1 into the crossfade
    bool playing = false, started = false, ended = false;
    std::string requested;          // set by play(): switched to at the next update
    float requestedBlend = -1.0f;
    float sequenceTime = -1.0f;     // >= 0: a Sequencer clip section holds it at this time this frame
    std::string sequenceClip;
    anim::Pose local;               // per bone, relative to its parent: this frame's pose
    std::vector<Matrix> palette;    // per bone: rest -> now, in model space (what the GPU skins with)
    std::vector<Matrix> bones;      // per bone in model space (sockets, debug)
    uint8_t interval = 1;           // posed every this many updates (far: 2 or 4); clips still advance every update
    Vector3 min{}, max{};           // model-space bounds of the posed mesh
};

namespace anim {

/// Poses every Animator's skeleton (Play): advances clips, crossfades, fills SkinPose. `ended(e, clip)`: a clip
/// that doesn't loop reached its end. `viewers` (cameras, players): far from all of them, skeletons are posed less
/// often (Animator::lodDistance); none given: every frame.
void update(Scene& scene, float dt, void (*ended)(void* user, entt::entity e, const std::string& clip) = nullptr, void* user = nullptr,
            std::span<const Vector3> viewers = {});
/// Poses every how many updates at `distance` from the nearest viewer: 1, 2 or 4.
[[nodiscard]] uint8_t poseInterval(float lodDistance, float distance) noexcept;
/// Starts a clip on an entity with an Animator (crossfading over `blend` s; < 0: its blendTime). False: no such clip.
bool play(Scene& scene, entt::entity e, std::string_view clip, float blend = -1.0f);
void stop(Scene& scene, entt::entity e);
/// The clip names an entity's Animator can play (its model's, then its animations file's).
[[nodiscard]] std::vector<std::string> clips(Scene& scene, entt::entity e);
/// The Sequencer's clip sections (seq::setClipEvaluator): hold `clip` at `time` on `target`.
void evaluateClip(Scene& scene, entt::entity target, const std::string& clip, float time);
/// Outside Play (the editor): poses every Animator / BonePose where it stands (clips don't advance; the Sequencer's
/// clip sections and BonePose tracks show). Cheap: call once a frame.
void refresh(Scene& scene);
/// One entity's pose now (as refresh() does it). False: it has no rigged model.
bool refresh(Scene& scene, entt::entity e);

/// A bone's place in the world (sockets: attach a sword to "hand_r"). False: not posed / no such bone.
[[nodiscard]] bool boneWorld(Scene& scene, entt::entity e, std::string_view bone, Matrix& out);

} // namespace anim
} // namespace eng
