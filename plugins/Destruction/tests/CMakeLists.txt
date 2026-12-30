# The Destruction plugin's tests (headless): fracturing (closed pieces, volume kept, bonds, patterns),
# breaking (strength, local spread, chunks, anchors) and Destructibles in a simulated Scene.
add_executable(destruction_tests destruction_test.cpp)
target_link_libraries(destruction_tests PRIVATE plugin_Destruction eng::warnings)
target_compile_definitions(destruction_tests PRIVATE DESTRUCTION_DEMO_ASSETS="${PROJECT_SOURCE_DIR}/projects/Demo/assets")
add_test(NAME destruction_tests COMMAND destruction_tests)

if(ENGINE_RENDER_TESTS)
    add_executable(destruction_render_tests destruction_render_test.cpp)
    target_link_libraries(destruction_render_tests PRIVATE plugin_Destruction eng::warnings)
    target_compile_definitions(destruction_render_tests PRIVATE DESTRUCTION_PLUGINS_DIR="${PROJECT_SOURCE_DIR}/plugins"
                               DESTRUCTION_DEMO_ASSETS="${PROJECT_SOURCE_DIR}/projects/Demo/assets")
    add_test(NAME destruction_render_tests COMMAND destruction_render_tests)
endif()
