# Fast-build tooling: enabled only if installed, so a fresh machine still configures.
find_program(CCACHE_PROGRAM NAMES sccache ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER   ${CCACHE_PROGRAM})
    set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
    message(STATUS "Compiler cache: ${CCACHE_PROGRAM}")
endif()

if(NOT CMAKE_LINKER_TYPE)
    find_program(MOLD_PROGRAM mold)
    find_program(LLD_PROGRAM ld.lld)
    if(MOLD_PROGRAM)
        set(CMAKE_LINKER_TYPE MOLD)
    elseif(LLD_PROGRAM)
        set(CMAKE_LINKER_TYPE LLD)
    endif()
    if(CMAKE_LINKER_TYPE)
        message(STATUS "Linker: ${CMAKE_LINKER_TYPE}")
    endif()
endif()

# Split DWARF: smaller objects, much faster debug links.
add_compile_options($<$<CONFIG:Debug,RelWithDebInfo>:-gsplit-dwarf>)

option(ENGINE_SANITIZE "Enable ASan + UBSan" OFF)
if(ENGINE_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()
