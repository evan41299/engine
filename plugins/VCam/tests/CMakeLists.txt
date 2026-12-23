# The VCam's workings without the editor: the phone's heading matched to the camera's, moving along
# the ground, smoothing, one pilot at a time, a take into a sequence (keys a line gives dropped).
add_executable(vcam_tests vcam_test.cpp ${PROJECT_SOURCE_DIR}/plugins/VCam/source/VCamEditor/src/VCam.cpp)
target_include_directories(vcam_tests PRIVATE ${PROJECT_SOURCE_DIR}/plugins/VCam/source/VCamEditor/src)
target_link_libraries(vcam_tests PRIVATE eng::engine eng::warnings)
add_test(NAME vcam_tests COMMAND vcam_tests)
