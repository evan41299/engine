# The Web IDE's mount on the Http server: files, versions and conflicts, read-only roots, paths that try
# to leave the project, new files, assist calls answered on the main thread, who's in.
add_executable(webide_tests webide_test.cpp ${PROJECT_SOURCE_DIR}/plugins/WebIDE/source/WebIDEEditor/src/WebIDEFiles.cpp)
target_include_directories(webide_tests PRIVATE ${PROJECT_SOURCE_DIR}/plugins/WebIDE/source/WebIDEEditor/src)
target_link_libraries(webide_tests PRIVATE plugin_Http eng_httplib eng::engine eng::warnings)
add_test(NAME webide_tests COMMAND webide_tests)
