# Fails if anything outside engine/src/gfx talks to the graphics API directly (rlgl, raw GL entry points):
# eng::gfx (engine/include/engine/gfx/Gfx.hpp) is the only door, so a second backend is one more implementation.
#   cmake -DROOT=<source dir> -P gfx_boundary.cmake
cmake_minimum_required(VERSION 3.28)
file(GLOB_RECURSE files RELATIVE ${ROOT}
     ${ROOT}/engine/*.cpp ${ROOT}/engine/*.hpp ${ROOT}/editor/*.cpp ${ROOT}/editor/*.hpp ${ROOT}/plugins/*.cpp ${ROOT}/plugins/*.hpp
     ${ROOT}/player/*.cpp ${ROOT}/sandbox/*.cpp ${ROOT}/tests/*.cpp)
set(bad "")
foreach(f IN LISTS files)
    if(f MATCHES "^engine/src/gfx/")
        continue()
    endif()
    file(STRINGS ${ROOT}/${f} lines REGEX "rlgl\\.h|rl[A-Z][A-Za-z0-9]*\\(|glfwGetProcAddress|GL_[A-Z_]+")
    foreach(line IN LISTS lines)
        string(REGEX REPLACE "rlImGui[A-Za-z]*\\(" "" stripped "${line}") # Dear ImGui's raylib bindings, not rlgl
        if(stripped MATCHES "^[ \t]*//") # comments may name what they replace
            continue()
        endif()
        if(stripped MATCHES "rlgl\\.h|(^|[^A-Za-z0-9_])rl[A-Z][A-Za-z0-9]*\\(|glfwGetProcAddress")
            string(STRIP "${line}" line)
            string(REPLACE ";" "," line "${line}")
            list(APPEND bad "${f}: ${line}")
        endif()
    endforeach()
endforeach()
if(bad)
    list(JOIN bad "\n  " msg)
    message(FATAL_ERROR "Graphics calls outside eng::gfx (use engine/gfx/Gfx.hpp):\n  ${msg}")
endif()
list(LENGTH files n)
message(STATUS "gfx boundary ok: ${n} files, no rlgl or raw GL outside engine/src/gfx")
