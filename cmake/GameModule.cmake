# The game project's own C++: every .cpp under <project>/code/ is compiled into this build's editor
# and player (target game_module, an object library so every file's ENGINE_COMPONENT/ENGINE_SYSTEM
# registrations are linked in). An optional <project>/code/CMakeLists.txt can add libraries:
#     target_link_libraries(game_module PRIVATE some::lib)
# One build holds one project's code: -DENGINE_PROJECT=<folder> picks it (default: projects/Demo).
# The editor still opens other projects, and warns when one has C++ that isn't this build's.
set(ENGINE_PROJECT "${PROJECT_SOURCE_DIR}/projects/Demo" CACHE PATH
    "The game project: the player runs it, and its code/ folder is built into the editor and player")
file(REAL_PATH "${ENGINE_PROJECT}" ENGINE_PROJECT_REAL)

file(GLOB_RECURSE GAME_SOURCES CONFIGURE_DEPENDS "${ENGINE_PROJECT_REAL}/code/*.cpp")
add_library(game_module OBJECT ${PROJECT_SOURCE_DIR}/engine/src/game/ModuleInfo.cpp ${GAME_SOURCES})
add_library(eng::game ALIAS game_module)
target_link_libraries(game_module PUBLIC eng::engine PRIVATE eng::warnings)
target_include_directories(game_module PRIVATE "${ENGINE_PROJECT_REAL}/code")
list(LENGTH GAME_SOURCES GAME_SOURCE_COUNT)
# The project's path is for the editor (which project's code it carries); release builds leave it out.
target_compile_definitions(game_module PRIVATE ENGINE_GAME_PROJECT="$<IF:$<CONFIG:Release>,,${ENGINE_PROJECT_REAL}>" ENGINE_GAME_SOURCES=${GAME_SOURCE_COUNT})
if(EXISTS "${ENGINE_PROJECT_REAL}/code/CMakeLists.txt")
    add_subdirectory("${ENGINE_PROJECT_REAL}/code" "${CMAKE_BINARY_DIR}/game_code")
endif()
message(STATUS "Game project: ${ENGINE_PROJECT_REAL} (${GAME_SOURCE_COUNT} C++ files in code/)")
