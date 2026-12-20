# The Terrain plugin's tests: generation, seams, presets, collision vs height(), settings through the
# plugin manager (on, off and back on). The render test needs a window (ENGINE_RENDER_TESTS).
add_executable(terrain_tests terrain_test.cpp)
target_link_libraries(terrain_tests PRIVATE plugin_Terrain eng::warnings)
target_compile_definitions(terrain_tests PRIVATE TERRAIN_PLUGINS_DIR="${PROJECT_SOURCE_DIR}/plugins")
add_test(NAME terrain_tests COMMAND terrain_tests)

if(ENGINE_RENDER_TESTS)
    add_executable(terrain_render_tests terrain_render_test.cpp)
    target_link_libraries(terrain_render_tests PRIVATE plugin_Terrain eng::warnings)
    target_compile_definitions(terrain_render_tests PRIVATE TERRAIN_PLUGINS_DIR="${PROJECT_SOURCE_DIR}/plugins")
    add_test(NAME terrain_render_tests COMMAND terrain_render_tests)
endif()
