# The WebIDE plugin's server: files, versions and conflicts, tokens, read-only roots, paths that try to
# leave the project, and assist calls answered on the main thread.
add_executable(webide_tests webide_test.cpp ${PROJECT_SOURCE_DIR}/plugins/WebIDE/source/WebIDEEditor/src/WebIDEServer.cpp)
target_include_directories(webide_tests PRIVATE ${PROJECT_SOURCE_DIR}/plugins/WebIDE/source/WebIDEEditor/src)
target_link_libraries(webide_tests PRIVATE webide_httplib eng::engine eng::warnings)
add_test(NAME webide_tests COMMAND webide_tests)
