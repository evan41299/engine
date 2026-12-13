cmake_minimum_required(VERSION 3.28)
project(Engine VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

option(ENGINE_BUILD_TESTS "Build tests" ON)
if(ENGINE_BUILD_TESTS)
    enable_testing()
endif()

list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)
include(Toolchain)        # ccache / mold / sanitizers (auto-detected)
include(CompilerWarnings) # eng::warnings interface target
include(Dependencies)     # raylib, imgui+rlImGui+ImGuizmo, EnTT, json, box3d, miniaudio

# Swag language core: a git submodule (https://github.com/evan41299/Swag).
if(NOT EXISTS ${PROJECT_SOURCE_DIR}/extern/swag/CMakeLists.txt)
    message(FATAL_ERROR "extern/swag is empty. Run: git submodule update --init")
endif()
set(SWAG_BUILD_TESTS ${ENGINE_BUILD_TESTS}) # its tests join ctest
add_subdirectory(extern/swag)
add_subdirectory(engine)
add_subdirectory(editor)
add_subdirectory(player)
add_subdirectory(sandbox)

if(ENGINE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
