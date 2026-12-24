# gfxbench: OpenGL (raylib 5.5, the engine's) vs Vulkan (raygpu) on the same scenes. A standalone project, always
# built Release so neither side is a debug build:
#   cmake -S tools/gfxbench -B build/gfxbench -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build/gfxbench
#   build/gfxbench/gfxbench_opengl ; build/gfxbench/gfxbench_vulkan
cmake_minimum_required(VERSION 3.28)
if(POLICY CMP0168)
    cmake_policy(SET CMP0168 NEW)
endif()
project(gfxbench LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

option(GFXBENCH_OPENGL "Build the OpenGL (raylib) half" ON)
option(GFXBENCH_VULKAN "Build the Vulkan (raygpu) half" ON)
set(FETCHCONTENT_QUIET ON)
include(FetchContent)

if(GFXBENCH_OPENGL)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(CUSTOMIZE_BUILD ON CACHE BOOL "" FORCE)
    set(SUPPORT_MODULE_RAUDIO OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(raylib GIT_REPOSITORY https://github.com/raysan5/raylib.git GIT_TAG 5.5 GIT_SHALLOW TRUE
                         SYSTEM EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(raylib)
    add_executable(gfxbench_opengl main.cpp gl.cpp)
    target_link_libraries(gfxbench_opengl PRIVATE raylib)
endif()

if(GFXBENCH_VULKAN)
    set(SUPPORT_GLFW ON CACHE BOOL "" FORCE)
    set(SUPPORT_VULKAN_BACKEND ON CACHE BOOL "" FORCE)
    set(SUPPORT_GLSL_PARSER ON CACHE BOOL "" FORCE)
    set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE) # Linux: X11 only, no wayland-scanner needed
    FetchContent_Declare(raygpu GIT_REPOSITORY https://github.com/manuel5975p/raygpu.git
                         GIT_TAG d18ef4c0e3b69ea35a7ac8b46ea1f9200f0b829d SYSTEM EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(raygpu)
    add_executable(gfxbench_vulkan main.cpp vk.cpp)
    target_link_libraries(gfxbench_vulkan PRIVATE raygpu)
endif()
