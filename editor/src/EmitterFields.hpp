#pragma once
// A ParticleEmitter's settings (spawn, motion, life, look), shared by the Inspector and the Particle System editor.
#include <functional>
#include <string>

namespace eng {
class AssetManager;
struct ParticleEmitter;
} // namespace eng

namespace editor {

/// Its widgets (each through editor::property: the Inspector's multi-selection and resets); true when one changed.
/// `editMaterial` (may be empty) opens its material; `inSystem`: part of a particle system (no Destroy When Done).
bool emitterFields(eng::ParticleEmitter& p, eng::AssetManager& assets, const std::function<void(const std::string&)>& editMaterial, bool inSystem = false);

} // namespace editor
