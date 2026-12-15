#pragma once
#include <string_view>

#include <engine/core/FileNames.hpp>
#include <imgui.h>

namespace editor {

/// Under a name field: why `name` won't work as a file name on every OS (in red). True if it will.
/// An empty name is quietly invalid: nothing typed yet isn't an error worth shouting about.
inline bool portableName(std::string_view name) {
    const std::string_view problem = eng::files::nameProblem(name);
    if (!problem.empty() && !name.empty())
        ImGui::TextColored({1.0f, 0.45f, 0.4f, 1}, "%.*s", static_cast<int>(problem.size()), problem.data());
    return problem.empty();
}

} // namespace editor
