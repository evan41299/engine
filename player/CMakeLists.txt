# The shipped game: runs assets/scenes/main.scene.json (or a scene passed on the command line) with its
# scripts, through the scene's primary camera. No editor.
set(ENGINE_GAME_NAME "Game" CACHE STRING "Window title of the shipped game")
string(MAKE_C_IDENTIFIER "${ENGINE_GAME_NAME}" GAME_ID)

add_executable(player src/main.cpp)
set_target_properties(player PROPERTIES OUTPUT_NAME ${GAME_ID})
target_compile_definitions(player PRIVATE ENGINE_GAME_NAME="${ENGINE_GAME_NAME}")
target_link_libraries(player PRIVATE eng::engine eng::warnings)

# `cmake --build --preset release --target dist` -> build/release/dist/<Game>/ with the executable and
# assets side by side. The player finds assets next to itself, so the folder runs anywhere.
set(DIST_DIR ${CMAKE_BINARY_DIR}/dist/${GAME_ID})
add_custom_target(dist
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${DIST_DIR}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${DIST_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:player> ${DIST_DIR}/
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/assets ${DIST_DIR}/assets
    COMMAND ${CMAKE_COMMAND} -E echo "Packaged ${ENGINE_GAME_NAME} in ${DIST_DIR}"
    DEPENDS player
    VERBATIM)
set_target_properties(player PROPERTIES ENABLE_EXPORTS ON) # -rdynamic: function names in crash stack traces
