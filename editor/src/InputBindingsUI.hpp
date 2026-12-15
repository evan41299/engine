#pragma once
#include <engine/core/InputMap.hpp>

namespace editor {

/// Project Settings > Input: actions and the controls bound to them. True when the map changed.
bool inputBindings(eng::InputMap& map);

} // namespace editor
