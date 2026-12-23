# The Web Edit's mount on the Http server: files, versions and conflicts, read-only roots, paths that try
# to leave the project, new files, assist calls answered on the main thread, who's in.
add_executable(webedit_tests webedit_test.cpp ${PROJECT_SOURCE_DIR}/plugins/WebEdit/source/WebEditEditor/src/WebEditFiles.cpp)
target_include_directories(webedit_tests PRIVATE ${PROJECT_SOURCE_DIR}/plugins/WebEdit/source/WebEditEditor/src)
target_link_libraries(webedit_tests PRIVATE plugin_Http eng_httplib eng::engine eng::warnings)
add_test(NAME webedit_tests COMMAND webedit_tests)
