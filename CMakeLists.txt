cmake_minimum_required(VERSION 3.28)
project(Engine VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

option(ENGINE_BUILD_TESTS "Build tests" ON)
option(ENGINE_PROFILING "Profiler zones (ENG_PROFILE...) in engine, editor and game" ON)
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
# A pull that doesn't update submodules leaves an older Swag than the engine expects: say so
# clearly instead of failing later on a missing function. (`git config submodule.recurse true`
# makes every pull update it.) The check re-runs whenever the engine's commit changes.
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS ${PROJECT_SOURCE_DIR}/.git)
    execute_process(COMMAND ${GIT_EXECUTABLE} submodule status extern/swag
                    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} OUTPUT_VARIABLE _swag_status ERROR_QUIET)
    if(_swag_status MATCHES "^[+-]")
        # Behind (or never checked out): move it to the commit this engine expects, unless it has
        # local edits we'd lose. Then it's your call.
        execute_process(COMMAND ${GIT_EXECUTABLE} -C extern/swag status --porcelain --untracked-files=no
                        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} OUTPUT_VARIABLE _swag_dirty ERROR_QUIET)
        set(_swag_result 1)
        if(_swag_dirty STREQUAL "")
            message(STATUS "Updating extern/swag to the commit this engine expects")
            execute_process(COMMAND ${GIT_EXECUTABLE} submodule update --init extern/swag
                            WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} RESULT_VARIABLE _swag_result)
        endif()
        if(NOT _swag_result EQUAL 0)
            message(FATAL_ERROR "extern/swag is at a different commit than this engine version expects"
                                " (and has local changes, or the update failed).\n"
                                "Run: git submodule update   (once: git config submodule.recurse true)")
        endif()
    endif()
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
add_subdirectory(engine)
add_subdirectory(editor)
add_subdirectory(player)
add_subdirectory(sandbox)

if(ENGINE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
