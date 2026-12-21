#pragma once
#include <raylib.h>

#include "engine/render/PostSettings.hpp"
#include "engine/scene/Components.hpp"

namespace eng {
class Scene;

/// The Post Process component that applies to a camera at `eye`: unbound ones, and bounded ones
/// whose box it's inside; the highest priority (then the newest entity). Null: none.
[[nodiscard]] const PostProcess* activePostProcess(const Scene& scene, Vector3 eye);
/// `base` (the project's) with `volume`'s ticked sections in place.
[[nodiscard]] PostSettings applyPostProcess(PostSettings base, const PostProcess& volume);
/// Whether `eye` is inside a bounded volume's box (`world`: its entity's world matrix).
[[nodiscard]] bool insideVolume(const Matrix& world, Vector3 eye);

} // namespace eng
