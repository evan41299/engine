#pragma once
#include <nlohmann/json.hpp>

#include "engine/render/PostSettings.hpp"

namespace eng {
/// Post processing settings as JSON: the project's (project.json "post"), and Post Process
/// components' (scenes). Reading keeps what the JSON leaves out.
[[nodiscard]] nlohmann::json postToJson(const PostSettings& p);
void postFromJson(const nlohmann::json& j, PostSettings& p);
} // namespace eng
