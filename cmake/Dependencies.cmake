# Third-party code is fetched into build/<preset>/_deps and compiled as SYSTEM (no warnings).
# Everything is pinned to a tag or commit so a fresh clone builds the same thing.
include(FetchContent)
set(FETCHCONTENT_QUIET ON) # a library's download output shows only if it fails
set(FETCHCONTENT_UPDATES_DISCONNECTED ON) # don't hit the network on every reconfigure

# Every downloaded library, the engine's and plugins' (a plugin's module.cmake calls engine_fetched()
# after its FetchContent_MakeAvailable): Package Game's builds reuse their sources (engine_dep_source_list).
function(engine_fetched)
    set_property(GLOBAL APPEND PROPERTY ENGINE_FETCHED_DEPS ${ARGN})
endfunction()
# "RAYLIB=/path|IMGUI=/path|..." of every engine_fetched() library populated so far.
function(engine_dep_source_list out)
    get_property(_deps GLOBAL PROPERTY ENGINE_FETCHED_DEPS)
    list(REMOVE_DUPLICATES _deps)
    set(_list "")
    foreach(_d IN LISTS _deps)
        FetchContent_GetProperties(${_d} SOURCE_DIR _dir)
        if(_dir AND EXISTS "${_dir}")
            string(TOUPPER ${_d} _D)
            list(APPEND _list "${_D}=${_dir}")
        endif()
    endforeach()
    string(REPLACE ";" "|" _list "${_list}") # ';' would split the define
    set(${out} "${_list}" PARENT_SCOPE)
endfunction()
# Old cmake_minimum_required()s in third-party CMakeLists (raylib 3.5, Mbed TLS 3.5.1) warn about
# CMake's compatibility with them on every configure: theirs to fix, not ours to read.
macro(engine_quiet_fetch)
    set(_engine_warn_deprecated "${CMAKE_WARN_DEPRECATED}")
    set(CMAKE_WARN_DEPRECATED OFF)
    FetchContent_MakeAvailable(${ARGN})
    set(CMAKE_WARN_DEPRECATED "${_engine_warn_deprecated}")
    engine_fetched(${ARGN})
endmacro()

option(ENGINE_AUDIO "Build the miniaudio backend (OFF = silent null backend)" ON)

# --- raylib -----------------------------------------------------------------
# raylib's raudio also embeds miniaudio; disable it so our backend owns audio.
set(BUILD_EXAMPLES        OFF CACHE BOOL "" FORCE)
set(CUSTOMIZE_BUILD       ON  CACHE BOOL "" FORCE)
set(SUPPORT_MODULE_RAUDIO OFF CACHE BOOL "" FORCE)
FetchContent_Declare(raylib
    GIT_REPOSITORY https://github.com/raysan5/raylib.git
    GIT_TAG        5.5
    GIT_SHALLOW    TRUE
    SYSTEM)

# --- Dear ImGui (docking) + rlImGui + ImGuizmo + text editor -----------------------------------------
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.93.1-docking
    GIT_SHALLOW    TRUE)
FetchContent_Declare(rlimgui
    GIT_REPOSITORY https://github.com/raylib-extras/rlImGui.git
    GIT_TAG        5c17e70e98ae9f50ca94bdcad0e3b3536b46a203) # commit pins can't be shallow

FetchContent_Declare(imguizmo
    GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
    GIT_TAG        5b473bc30438dc128520b90b688745bca85c4a91 # commit pins can't be shallow
    SOURCE_SUBDIR  _none) # we compile src/ImGuizmo.cpp into deps_imgui ourselves

# Syntax-highlighting text editor widget (Johan Goossens' rewrite of ImGuiColorTextEdit; tracks ImGui).
FetchContent_Declare(textedit
    GIT_REPOSITORY https://github.com/goossens/ImGuiColorTextEdit.git
    GIT_TAG        146114284e1aab3e4c7692935d588829d9b2d3c1 # commit pins can't be shallow
    SOURCE_SUBDIR  _none)

# --- EnTT (ECS) + nlohmann/json (scene files) ---------------------------------
FetchContent_Declare(entt
    GIT_REPOSITORY https://github.com/skypjack/entt.git
    GIT_TAG        v3.16.0
    GIT_SHALLOW    TRUE
    SYSTEM)
FetchContent_Declare(json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.12.0
    GIT_SHALLOW    TRUE
    SYSTEM)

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

set(_deps raylib imgui rlimgui imguizmo textedit entt json box3d)

if(ENGINE_AUDIO)
    FetchContent_Declare(miniaudio
        GIT_REPOSITORY https://github.com/mackron/miniaudio.git
        GIT_TAG        0.11.22
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  _none) # header only; implementation lives in engine/src/audio
    list(APPEND _deps miniaudio)
endif()

engine_quiet_fetch(${_deps})
# raylib builds GLFW into itself; the editor reads live window/cursor positions from it directly.
# Empty when raylib runs on another platform (SDL, headless): the editor then falls back to raylib's calls.
if(EXISTS ${raylib_SOURCE_DIR}/src/external/glfw/include/GLFW/glfw3.h)
    set(ENGINE_GLFW_INCLUDE ${raylib_SOURCE_DIR}/src/external/glfw/include)
endif()

# imgui + rlImGui ship no CMake; wrap them in one static lib.
add_library(deps_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
    ${rlimgui_SOURCE_DIR}/rlImGui.cpp
    ${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp
    ${textedit_SOURCE_DIR}/TextEditor.cpp)
target_include_directories(deps_imgui SYSTEM PUBLIC
    ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/misc/cpp ${rlimgui_SOURCE_DIR} ${imguizmo_SOURCE_DIR}/src ${textedit_SOURCE_DIR})
target_link_libraries(deps_imgui PUBLIC raylib)
add_library(deps::imgui ALIAS deps_imgui)

if(ENGINE_AUDIO)
    find_package(Threads REQUIRED)
    add_library(deps_miniaudio INTERFACE)
    target_include_directories(deps_miniaudio SYSTEM INTERFACE ${miniaudio_SOURCE_DIR})
    target_link_libraries(deps_miniaudio INTERFACE Threads::Threads ${CMAKE_DL_LIBS} $<$<NOT:$<PLATFORM_ID:Windows>>:m>)
    add_library(deps::miniaudio ALIAS deps_miniaudio)
endif()

# (Package Game's source list: engine_dep_source_list() in editor/ and tests/, after the plugins.)
