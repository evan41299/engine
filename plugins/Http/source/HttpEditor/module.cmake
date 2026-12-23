# Nayuki's QR Code generator (MIT): the link as a QR code, for phones.
include(FetchContent)
if(NOT TARGET eng_qrcodegen)
    FetchContent_Declare(qrcodegen
        GIT_REPOSITORY https://github.com/nayuki/QR-Code-generator.git
        GIT_TAG        v1.8.0
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  _none)
    FetchContent_MakeAvailable(qrcodegen)
    add_library(eng_qrcodegen STATIC "${qrcodegen_SOURCE_DIR}/cpp/qrcodegen.cpp")
    target_include_directories(eng_qrcodegen SYSTEM PUBLIC "${qrcodegen_SOURCE_DIR}/cpp")
    target_compile_features(eng_qrcodegen PUBLIC cxx_std_17)
endif()
target_link_libraries(${PLUGIN_TARGET} PRIVATE eng_qrcodegen)
