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

add_subdirectory(extern/swag) # Swag language core (standalone build)
add_subdirectory(engine)
add_subdirectory(editor)
add_subdirectory(player)
add_subdirectory(sandbox)

if(ENGINE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
