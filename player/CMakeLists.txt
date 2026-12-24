# The shipped game: runs a project's startup scene with its scripts, through its camera. No editor.
# ENGINE_PROJECT (cmake/GameModule.cmake) is the project it runs and packages.
file(READ "${ENGINE_PROJECT}/project.json" _project_json)
string(JSON GAME_NAME GET "${_project_json}" name)
string(MAKE_C_IDENTIFIER "${GAME_NAME}" GAME_ID)
# Not a configure dependency: the editor saves project.json on every settings change, and each save
# re-ran CMake on the next build. A renamed game gets its new exe name at the next configure (Package
# Game always configures).

add_executable(player src/main.cpp)
set_target_properties(player PROPERTIES OUTPUT_NAME ${GAME_ID})
target_compile_definitions(player PRIVATE ENGINE_GAME_ID="${GAME_ID}")
# Development builds fall back to the project's source folder; release builds only run a packaged
# game (project.json beside them), and don't carry this machine's path.
if(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    target_compile_definitions(player PRIVATE ENGINE_PLAYER_PROJECT="${ENGINE_PROJECT}")
endif()
# A released Windows game opens without a console window (its log goes to the log file).
if(WIN32 AND CMAKE_BUILD_TYPE STREQUAL "Release")
    set_target_properties(player PROPERTIES WIN32_EXECUTABLE ON)
    if(MSVC)
        target_link_options(player PRIVATE /ENTRY:mainCRTStartup) # keep main() as the entry point
    endif()
endif()
target_link_libraries(player PRIVATE eng::engine eng::game ${ENGINE_RUNTIME_MODULES} eng::warnings)
set_target_properties(player PROPERTIES ENABLE_EXPORTS ON) # -rdynamic: function names in crash stack traces

# `cmake --build --preset release --target dist` -> build/release/dist/<Game>/: the executable next to the
# project's project.json and assets/, plus the engine's content/. The player finds project.json beside itself, so the folder runs anywhere.
set(DIST_DIR ${CMAKE_BINARY_DIR}/dist/${GAME_ID})
engine_plugin_copy_commands(_plugin_copies ${DIST_DIR}) # only the plugins this build has (ENGINE_PLUGINS)
add_custom_target(dist
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${DIST_DIR}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${DIST_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:player> ${DIST_DIR}/
    COMMAND ${CMAKE_COMMAND} -E copy ${ENGINE_PROJECT}/project.json ${DIST_DIR}/
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${ENGINE_PROJECT}/assets ${DIST_DIR}/assets
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/content ${DIST_DIR}/content
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${SWAGGI_SHADER_DIR} ${DIST_DIR}/content/swaggi
    ${_plugin_copies}
    COMMAND ${CMAKE_COMMAND} -E echo "Packaged ${GAME_NAME} in ${DIST_DIR}"
    DEPENDS player
    VERBATIM)
