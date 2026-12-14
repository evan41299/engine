# Physics is tested headless; swap in doctest/Catch2 via FetchContent as tests grow.
add_executable(engine_tests smoke_test.cpp)
target_link_libraries(engine_tests PRIVATE eng::physics eng::warnings)
add_test(NAME engine_tests COMMAND engine_tests)

add_executable(shader_tests shader_test.cpp)
target_link_libraries(shader_tests PRIVATE eng::shadertools eng::warnings)
add_test(NAME shader_tests COMMAND shader_tests)
