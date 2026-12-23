# cpp-httplib (header only, MIT): the HTTP server. No TLS: it's for the local network.
include(FetchContent)
if(NOT TARGET webide_httplib)
    FetchContent_Declare(httplib
        GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
        GIT_TAG        v0.72.0
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  _none) # just the header
    FetchContent_MakeAvailable(httplib)
    find_package(Threads REQUIRED)
    add_library(webide_httplib INTERFACE)
    target_include_directories(webide_httplib SYSTEM INTERFACE "${httplib_SOURCE_DIR}")
    target_link_libraries(webide_httplib INTERFACE Threads::Threads $<$<PLATFORM_ID:Windows>:ws2_32>)
    # windows.h (through winsock) stays out of anything that includes raylib: only WebIDEServer.cpp includes httplib.h.
    target_compile_definitions(webide_httplib INTERFACE $<$<PLATFORM_ID:Windows>:NOMINMAX WIN32_LEAN_AND_MEAN>)
endif()
target_link_libraries(${PLUGIN_TARGET} PUBLIC webide_httplib)

# Nayuki's QR Code generator (MIT): the link as a QR code, for phones.
if(NOT TARGET webide_qrcodegen)
    FetchContent_Declare(qrcodegen
        GIT_REPOSITORY https://github.com/nayuki/QR-Code-generator.git
        GIT_TAG        v1.8.0
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  _none)
    FetchContent_MakeAvailable(qrcodegen)
    add_library(webide_qrcodegen STATIC "${qrcodegen_SOURCE_DIR}/cpp/qrcodegen.cpp")
    target_include_directories(webide_qrcodegen SYSTEM PUBLIC "${qrcodegen_SOURCE_DIR}/cpp")
    target_compile_features(webide_qrcodegen PUBLIC cxx_std_17)
endif()
target_link_libraries(${PLUGIN_TARGET} PRIVATE webide_qrcodegen)
