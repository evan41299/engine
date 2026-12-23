# The Http plugin's server: mounts (longest prefix, the home page, /x -> /x/), the token, main-thread
# calls, people and notes, a new token, stopping.
add_executable(http_tests http_test.cpp)
target_link_libraries(http_tests PRIVATE plugin_Http eng_httplib eng::engine eng::warnings)
add_test(NAME http_tests COMMAND http_tests)
