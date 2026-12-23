# cpp-httplib (header only, MIT): the HTTP server. No TLS: it's for the local network.
# Only src/Server.cpp includes it, so windows.h (through winsock) stays out of everything with raylib.
include(FetchContent)
if(NOT TARGET eng_httplib)
    FetchContent_Declare(httplib
        GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
        GIT_TAG        v0.72.0
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  _none) # just the header
    FetchContent_MakeAvailable(httplib)
    find_package(Threads REQUIRED)
    add_library(eng_httplib INTERFACE)
    target_include_directories(eng_httplib SYSTEM INTERFACE "${httplib_SOURCE_DIR}")
    target_link_libraries(eng_httplib INTERFACE Threads::Threads $<$<PLATFORM_ID:Windows>:ws2_32>)
    target_compile_definitions(eng_httplib INTERFACE $<$<PLATFORM_ID:Windows>:NOMINMAX WIN32_LEAN_AND_MEAN>)
endif()
target_link_libraries(${PLUGIN_TARGET} PRIVATE eng_httplib)
