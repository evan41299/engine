#pragma once
// Baking: whatever poses an entity over a sequence (clip sections, BonePose tracks from the pose tools, its own
// movement as root motion) sampled into one clip, and clips written into animation packs (.glb).
#include <filesystem>
#include <memory>
#include <string>

#include <entt/entity/fwd.hpp>

#include "engine/anim/Skeleton.hpp"

namespace eng {
class Scene;
namespace seq {
struct Sequence;
}
} // namespace eng

namespace eng::anim {

struct BakeOptions {
    std::string name = "Baked";
    float fps = 30.0f;
    float start = 0.0f, end = -1.0f; // seconds of the sequence (end < 0: its length)
    bool rootMotion = false;         // the entity's own movement over the sequence goes into the root bone
    float tolerance = 1e-4f;         // keys that lerping their neighbours gives back within this are dropped
};
/// Plays `s` frame by frame on the scene (it's left at the last frame: re-apply the sequence after) and records
/// the entity's pose. Channels that never leave the rest pose are left out. Empty clip: no rigged model.
[[nodiscard]] Clip bake(Scene& scene, entt::entity e, const seq::Sequence& s, const BakeOptions& options = {});

/// Adds (or replaces, by name) `clip` in the animation pack `file` on `skeleton`, keeping its other clips. False if
/// `file` is a model (has meshes: those would be lost) or can't be written.
bool addToPack(const std::filesystem::path& file, std::shared_ptr<const Skeleton> skeleton, Clip clip);

} // namespace eng::anim
