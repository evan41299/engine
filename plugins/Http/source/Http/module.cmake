# cpp-httplib (header only, MIT): the HTTP server, and Mbed TLS (Apache-2.0) for HTTPS, which phones
# need for some features (the gyroscope on iPhones). Only src/Server.cpp and src/Tls.cpp include them,
# so windows.h (through winsock) stays out of everything with raylib.
include(FetchContent)
option(ENGINE_HTTP_TLS "Http plugin: HTTPS (builds Mbed TLS)" ON)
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
    if(ENGINE_HTTP_TLS)
        set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
        set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
        set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
        set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
        set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
        set(GEN_FILES OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(mbedtls
            GIT_REPOSITORY https://github.com/Mbed-TLS/mbedtls.git
            GIT_TAG        v3.6.2
            GIT_SHALLOW    TRUE
            SYSTEM) # its headers' warnings aren't ours
        FetchContent_MakeAvailable(mbedtls)
        set(_tls "${CMAKE_CURRENT_LIST_DIR}/tls")
        foreach(t mbedtls mbedx509 mbedcrypto)
            target_compile_definitions(${t} PUBLIC "MBEDTLS_USER_CONFIG_FILE=\"engine_mbedtls_config.h\"")
            target_include_directories(${t} PUBLIC "${_tls}")
            set_target_properties(${t} PROPERTIES POSITION_INDEPENDENT_CODE ON)
            if(NOT MSVC)
                target_compile_options(${t} PRIVATE -w)
            endif()
        endforeach()
        target_link_libraries(eng_httplib INTERFACE mbedtls mbedx509 mbedcrypto $<$<PLATFORM_ID:Windows>:crypt32 bcrypt>)
        target_compile_definitions(eng_httplib INTERFACE CPPHTTPLIB_MBEDTLS_SUPPORT ENGINE_HTTP_TLS=1)
    endif()
endif()
target_link_libraries(${PLUGIN_TARGET} PRIVATE eng_httplib)
