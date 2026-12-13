# All third-party code is fetched into build/<preset>/_deps and compiled as SYSTEM
# (no warnings from it). Pin tags before you ship; bump deliberately.
include(FetchContent)
set(FETCHCONTENT_QUIET OFF)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON) # don't re-hit the network on every reconfigure

# --- raylib -----------------------------------------------------------------
# raylib's own audio (raudio) also compiles miniaudio; turn it off so we can use
# miniaudio directly without duplicate symbols.
set(BUILD_EXAMPLES          OFF CACHE BOOL "" FORCE)
set(CUSTOMIZE_BUILD         ON  CACHE BOOL "" FORCE)
set(SUPPORT_MODULE_RAUDIO   OFF CACHE BOOL "" FORCE)
FetchContent_Declare(raylib
    GIT_REPOSITORY https://github.com/raysan5/raylib.git
    GIT_TAG        5.5
    GIT_SHALLOW    TRUE
    SYSTEM)

# --- Dear ImGui (docking) + rlImGui backend ----------------------------------
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        docking
    GIT_SHALLOW    TRUE)
FetchContent_Declare(rlimgui
    GIT_REPOSITORY https://github.com/raylib-extras/rlImGui.git
    GIT_TAG        main
    GIT_SHALLOW    TRUE)

# --- miniaudio (header only; implementation lives in engine/src/audio) -------
FetchContent_Declare(miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG        0.11.22
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  _none) # download only, skip its CMakeLists

# --- Box3D (alpha) -----------------------------------------------------------
set(BOX3D_SAMPLES    OFF CACHE BOOL "" FORCE)
set(BOX3D_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(BOX3D_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(BOX3D_VALIDATE   OFF CACHE BOOL "" FORCE) # heavy runtime validation, on by default
FetchContent_Declare(box3d
    GIT_REPOSITORY https://github.com/erincatto/box3d.git
    GIT_TAG        v0.1.0
    GIT_SHALLOW    TRUE
    SYSTEM)

FetchContent_MakeAvailable(raylib imgui rlimgui miniaudio box3d)

# imgui + rlImGui have no CMake; wrap them in one static lib.
add_library(deps_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${rlimgui_SOURCE_DIR}/rlImGui.cpp)
target_include_directories(deps_imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${rlimgui_SOURCE_DIR})
target_link_libraries(deps_imgui PUBLIC raylib)
add_library(deps::imgui ALIAS deps_imgui)

find_package(Threads REQUIRED)
add_library(deps_miniaudio INTERFACE)
target_include_directories(deps_miniaudio SYSTEM INTERFACE ${miniaudio_SOURCE_DIR})
target_link_libraries(deps_miniaudio INTERFACE Threads::Threads ${CMAKE_DL_LIBS} m)
add_library(deps::miniaudio ALIAS deps_miniaudio)
