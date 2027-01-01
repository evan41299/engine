#pragma once
// The Unreal Engine 5 mannequin's skeleton (Manny / Quinn, SK_Mannequin): its bone names and hierarchy.
// A mesh rigged to these names plays clips made for that skeleton (clips bind bones by name), and RigTools
// builds it. Only the names and structure are here: no Epic content (mesh, animations) ships with the engine
// (Epic's content license keeps their assets to Unreal Engine; bring clips you may use, or make your own).
#include <span>
#include <string>
#include <vector>

#include "engine/anim/Skeleton.hpp"

namespace eng::anim {

struct BoneSpec {
    const char* name;
    const char* parent; // "" for the root
    bool core;          // what body animation needs (fingers, twist and IK helper bones are optional)
};
/// 89 bones, parents before children.
[[nodiscard]] std::span<const BoneSpec> mannequinBones();

struct Compatibility {
    std::vector<std::string> missing;   // core bones it lacks (their animation is lost)
    std::vector<std::string> optional;  // optional bones it lacks (fine: twist/finger/IK helpers)
    std::vector<std::string> misplaced; // has the bone, under another parent
    std::vector<std::string> extra;     // its own (kept at rest by mannequin clips: tails, capes, props)
    [[nodiscard]] bool compatible() const noexcept { return missing.empty() && misplaced.empty(); }
};
/// How well `skeleton` matches the mannequin's names and hierarchy.
[[nodiscard]] Compatibility checkMannequin(const Skeleton& skeleton);

} // namespace eng::anim
