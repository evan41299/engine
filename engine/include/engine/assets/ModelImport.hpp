#pragma once
// How a model file is turned as it loads: its sidecar <file>.import.json ({"up": "z", "turn": 180, "scale": 0.01}).
// For files whose axes or units aren't glTF's (Y up, meters): a Z-up export, a character facing the wrong way, an FBX
// round trip at 100x. Applied as the model's transform, so meshes, colliders, skeletons and bounds all follow; animation
// retargeting compares skeletons in this turned space (anim::Skeleton::facing).
#include <filesystem>

#include <raylib.h>

namespace eng {

struct ModelImport {
    bool zUp = false;   // the file is Z-up: turned to Y-up
    int turn = 0;       // then degrees about up (90 steps): 180 turns a glTF character (facing +Z) to face the engine's forward (-Z)
    float scale = 1.0f; // 0.01: centimetres to metres

    [[nodiscard]] bool identity() const noexcept { return !zUp && turn % 360 == 0 && scale == 1.0f; }
    [[nodiscard]] Matrix matrix() const;
    [[nodiscard]] Quaternion rotation() const;
    [[nodiscard]] static ModelImport read(const std::filesystem::path& modelFile);
    bool write(const std::filesystem::path& modelFile) const; // removes the sidecar when identity()
};

} // namespace eng
