# Swap in doctest/Catch2 via FetchContent when you add real tests.
add_executable(engine_tests smoke_test.cpp)
target_link_libraries(engine_tests PRIVATE eng::engine eng::warnings)
add_test(NAME engine_tests COMMAND engine_tests)
