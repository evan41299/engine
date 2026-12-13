#pragma once
#include <filesystem>
#include <string>
#include <string_view>

namespace eng {

class Scene;

/// JSON scene files: {"version":1,"entities":[{"Tag":...,"Transform":{...},...}]}.
/// Runtime-only components (PhysicsBody, PreviousPose) are never written.
namespace scene_io {

[[nodiscard]] std::string toJson(const Scene& scene);
/// Replaces the scene's contents. Throws std::runtime_error on malformed input.
void fromJson(Scene& scene, std::string_view text);

bool save(const Scene& scene, const std::filesystem::path& file);
bool load(Scene& scene, const std::filesystem::path& file);

} // namespace scene_io
} // namespace eng
