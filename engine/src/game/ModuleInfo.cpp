// Compiled into game_module (cmake/GameModule.cmake), never into the engine library: it says which
// project's code/ this build carries.
#include "engine/core/Platform.hpp"
#include "engine/game/Registry.hpp"

namespace eng::game {

std::filesystem::path builtInProject() { return fromUtf8(ENGINE_GAME_PROJECT); }
int builtInSourceCount() { return ENGINE_GAME_SOURCES; }

} // namespace eng::game
