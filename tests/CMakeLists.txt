# Physics is tested headless; swap in doctest/Catch2 via FetchContent as tests grow.
add_executable(engine_tests smoke_test.cpp)
target_link_libraries(engine_tests PRIVATE eng::physics eng::warnings)
add_test(NAME engine_tests COMMAND engine_tests)

add_executable(shader_tests shader_test.cpp)
target_link_libraries(shader_tests PRIVATE eng::shadertools eng::warnings)
add_test(NAME shader_tests COMMAND shader_tests)

# Transform hierarchy, sun/moon positions and shadow cascades: raymath is header-only, so this needs raylib's headers but no window.
add_executable(hierarchy_tests hierarchy_test.cpp ${PROJECT_SOURCE_DIR}/engine/src/scene/Hierarchy.cpp ${PROJECT_SOURCE_DIR}/engine/src/render/Astronomy.cpp
    ${PROJECT_SOURCE_DIR}/engine/src/render/Cascades.cpp ${PROJECT_SOURCE_DIR}/engine/src/render/MeshTriangles.cpp)
target_include_directories(hierarchy_tests PRIVATE ${PROJECT_SOURCE_DIR}/engine/include)
target_link_libraries(hierarchy_tests PRIVATE raylib EnTT::EnTT eng::physics eng::warnings)
add_test(NAME hierarchy_tests COMMAND hierarchy_tests)

# Profiler (with a fake GPU timer) and project settings: no window, no GPU.
add_executable(core_tests core_test.cpp ${PROJECT_SOURCE_DIR}/engine/src/core/Profiler.cpp ${PROJECT_SOURCE_DIR}/engine/src/project/Project.cpp)
target_include_directories(core_tests PRIVATE ${PROJECT_SOURCE_DIR}/engine/include)
target_link_libraries(core_tests PRIVATE eng::shadertools nlohmann_json::nlohmann_json eng::warnings)
add_test(NAME core_tests COMMAND core_tests)

# Physics on the job system: matches single-threaded bit for bit, rebuilds, spreads over threads.
add_executable(jobs_tests jobs_test.cpp)
target_link_libraries(jobs_tests PRIVATE eng::jobs eng::physics eng::warnings)
add_test(NAME jobs_tests COMMAND jobs_tests)

# Needs a GL context (opens a small window): sky capture and static geometry for GI.
option(ENGINE_RENDER_TESTS "Tests that open a window and render (sky capture, static geometry)" OFF)
if(ENGINE_RENDER_TESTS)
    add_executable(render_tests render_test.cpp)
    target_link_libraries(render_tests PRIVATE eng::engine eng::warnings)
    add_test(NAME render_tests COMMAND render_tests)
endif()
