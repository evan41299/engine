# Physics is tested headless; swap in doctest/Catch2 via FetchContent as tests grow.
add_executable(engine_tests smoke_test.cpp)
target_link_libraries(engine_tests PRIVATE eng::physics eng::warnings)
add_test(NAME engine_tests COMMAND engine_tests)

add_executable(shader_tests shader_test.cpp)
target_link_libraries(shader_tests PRIVATE eng::shadertools eng::warnings)
add_test(NAME shader_tests COMMAND shader_tests)

# Transform hierarchy, sun/moon positions and shadow cascades: raymath is header-only, so this needs raylib's headers but no window.
add_executable(hierarchy_tests hierarchy_test.cpp ${PROJECT_SOURCE_DIR}/engine/src/scene/Hierarchy.cpp ${PROJECT_SOURCE_DIR}/engine/src/render/Astronomy.cpp
    ${PROJECT_SOURCE_DIR}/engine/src/render/Cascades.cpp)
target_include_directories(hierarchy_tests PRIVATE ${PROJECT_SOURCE_DIR}/engine/include)
target_link_libraries(hierarchy_tests PRIVATE raylib EnTT::EnTT eng::physics eng::warnings)
add_test(NAME hierarchy_tests COMMAND hierarchy_tests)
