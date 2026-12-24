cmake_minimum_required(VERSION 3.28)
# CMake 3.30+: FetchContent checks libraries already downloaded in-process instead of a sub-build per
# library (each reconfigure, e.g. after a git pull, "populated" all of them again, slowly and noisily).
if(POLICY CMP0168)
    cmake_policy(SET CMP0168 NEW)
endif()
project(Engine VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# No C++20 modules here: skip CMake's per-file module scan (an extra compiler run per file with Ninja,
# and on some MSVC versions it fails outright: "...for CXX dependencies ... .ddi").
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

option(ENGINE_BUILD_TESTS "Build tests" ON)
option(ENGINE_PROFILING "Profiler zones (ENG_PROFILE...) in engine, editor and game" ON)
option(ENGINE_DEV_TOOLS "Debug drawing and the debug overlay (Shift+F2). Off in the release preset: release builds keep none of it" ON)
if(ENGINE_BUILD_TESTS)
    enable_testing()
endif()

list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)
include(Toolchain)        # ccache / mold / sanitizers (auto-detected)
include(CompilerWarnings) # eng::warnings interface target
include(Dependencies)     # raylib, imgui+rlImGui+ImGuizmo, EnTT, json, box3d, miniaudio

# Our own libraries, as git submodules:
#   extern/swag   the Swag language core   https://github.com/evan41299/Swag
#   extern/quilt  the job scheduler        https://github.com/evan41299/quilt
#   extern/swaggi global illumination      https://github.com/evan41299/swagi
# and others' (pinned):
#   extern/meshoptimizer  mesh simplification (LODs), cache optimization   https://github.com/zeux/meshoptimizer
# A pull that doesn't update submodules leaves them older than the engine expects (or missing):
# check out the commit this engine expects, unless there are local edits we'd lose; then it's your
# call. (`git config submodule.recurse true` makes every pull update them.) The check re-runs
# whenever the engine's commit changes.
find_package(Git QUIET)
function(engine_submodule path)
    if(GIT_FOUND AND EXISTS ${PROJECT_SOURCE_DIR}/.git)
        execute_process(COMMAND ${GIT_EXECUTABLE} submodule status ${path}
                        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} OUTPUT_VARIABLE _status ERROR_QUIET)
        if(_status MATCHES "^[+-]")
            set(_dirty "")
            if(EXISTS ${PROJECT_SOURCE_DIR}/${path}/.git)
                execute_process(COMMAND ${GIT_EXECUTABLE} -C ${path} status --porcelain --untracked-files=no
                                WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} OUTPUT_VARIABLE _dirty ERROR_QUIET)
            endif()
            set(_result 1)
            if(_dirty STREQUAL "")
                message(STATUS "Updating ${path} to the commit this engine expects")
                execute_process(COMMAND ${GIT_EXECUTABLE} submodule update --init ${path}
                                WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} RESULT_VARIABLE _result)
            endif()
            if(NOT _result EQUAL 0)
                message(FATAL_ERROR "${path} is at a different commit than this engine version expects"
                                    " (and has local changes, or the update failed).\n"
                                    "Run: git submodule update --init   (once: git config submodule.recurse true)")
            endif()
        endif()
    endif()
    if(NOT EXISTS ${PROJECT_SOURCE_DIR}/${path}/CMakeLists.txt)
        message(FATAL_ERROR "${path} is empty. Run: git submodule update --init")
    endif()
endfunction()
engine_submodule(extern/swag)
engine_submodule(extern/quilt)
engine_submodule(extern/swaggi)
engine_submodule(extern/meshoptimizer)
if(GIT_FOUND AND EXISTS ${PROJECT_SOURCE_DIR}/.git)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --git-path HEAD WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
                    OUTPUT_VARIABLE _git_head OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --symbolic-full-name HEAD WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
                    OUTPUT_VARIABLE _git_ref OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --git-path ${_git_ref} WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
                    OUTPUT_VARIABLE _git_ref_file OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    foreach(_f ${_git_head} ${_git_ref_file})
        if(EXISTS ${PROJECT_SOURCE_DIR}/${_f})
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/${_f})
        endif()
    endforeach()
endif()
set(SWAG_BUILD_TESTS ${ENGINE_BUILD_TESTS}) # its tests join ctest
add_subdirectory(extern/swag)
add_subdirectory(extern/quilt) # header-only: quilt::quilt
add_subdirectory(extern/swaggi) # swaggi::swaggi (as a subproject: just the library) + SWAGGI_SHADER_DIR
add_subdirectory(extern/meshoptimizer EXCLUDE_FROM_ALL) # meshoptimizer (static; no demo/gltfpack)
add_subdirectory(engine)
include(GameModule) # the game project's code/ folder: eng::game, linked by the editor and player
include(Plugins)    # plugins/ (engine) and <project>/plugins/: their modules, linked by the editor and player
add_subdirectory(editor)
add_subdirectory(player)
add_subdirectory(sandbox)

if(ENGINE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
