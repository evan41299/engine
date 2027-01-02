# RigTools' tests (headless): welding, marker guesses, the mannequin skeleton placed in a body, bone-heat weights,
# writing the rigged .glb and playing mannequin clips on it.
add_executable(rig_tests rig_test.cpp)
target_link_libraries(rig_tests PRIVATE plugin_RigTools eng::warnings)
target_compile_definitions(rig_tests PRIVATE RIG_DEMO_ASSETS="${PROJECT_SOURCE_DIR}/projects/Demo/assets")
add_test(NAME rig_tests COMMAND rig_tests)
