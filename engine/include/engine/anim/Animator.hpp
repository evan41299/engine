#pragma once
// Plays skeletal animation on a MeshRenderer whose model is rigged (a glTF with a skin): the Animator
// component says what plays; anim::update() poses the skeleton each frame and hands the renderer the
// bone matrices (SkinPose), which the PIECES shader variants skin on the GPU in every pass.
#include <memory>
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
    void fields(Fields& f);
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
    std::vector<Matrix> palette;    // per bone: rest -> now, in model space (what the GPU skins with)
    std::vector<Matrix> bones;      // per bone in model space (sockets, debug)
    Vector3 min{}, max{};           // model-space bounds of the posed mesh
};

namespace anim {

/// Poses every Animator's skeleton (Play): advances clips, crossfades, fills SkinPose. `ended(e, clip)`: a clip
/// that doesn't loop reached its end.
void update(Scene& scene, float dt, void (*ended)(void* user, entt::entity e, const std::string& clip) = nullptr, void* user = nullptr);
/// Starts a clip on an entity with an Animator (crossfading over `blend` s; < 0: its blendTime). False: no such clip.
bool play(Scene& scene, entt::entity e, std::string_view clip, float blend = -1.0f);
void stop(Scene& scene, entt::entity e);
/// The clip names an entity's Animator can play (its model's, then its animations file's).
[[nodiscard]] std::vector<std::string> clips(Scene& scene, entt::entity e);
/// The Sequencer's clip sections (seq::setClipEvaluator): hold `clip` at `time` on `target`.
void evaluateClip(Scene& scene, entt::entity target, const std::string& clip, float time);
/// A bone's place in the world (sockets: attach a sword to "hand_r"). False: not posed / no such bone.
[[nodiscard]] bool boneWorld(Scene& scene, entt::entity e, std::string_view bone, Matrix& out);

} // namespace anim
} // namespace eng
