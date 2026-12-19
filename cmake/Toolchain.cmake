# Fast-build tooling: used only if installed and the toolchain supports it, so any machine configures.
find_program(CCACHE_PROGRAM NAMES sccache ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER   ${CCACHE_PROGRAM})
    set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
    message(STATUS "Compiler cache: ${CCACHE_PROGRAM}")
endif()

# A faster linker: mold (Linux only), else lld. CMake defines CMAKE_<LANG>_USING_LINKER_<TYPE> for the
# linker types the current toolchain can use; a mold that merely sits on the PATH (MSYS2, Git for
# Windows) isn't one MSVC or MinGW can link with.
if(NOT CMAKE_LINKER_TYPE)
    find_program(MOLD_PROGRAM mold)
    find_program(LLD_PROGRAM NAMES ld.lld lld-link)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND MOLD_PROGRAM AND DEFINED CMAKE_CXX_USING_LINKER_MOLD AND DEFINED CMAKE_C_USING_LINKER_MOLD)
        set(CMAKE_LINKER_TYPE MOLD)
    elseif(LLD_PROGRAM AND DEFINED CMAKE_CXX_USING_LINKER_LLD AND DEFINED CMAKE_C_USING_LINKER_LLD)
        set(CMAKE_LINKER_TYPE LLD)
    endif()
    if(CMAKE_LINKER_TYPE)
        message(STATUS "Linker: ${CMAKE_LINKER_TYPE}")
    endif()
endif()

# Split DWARF: smaller objects, much faster debug links (GCC/Clang on ELF platforms only).
if(NOT WIN32 AND NOT APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
    add_compile_options($<$<CONFIG:Debug,RelWithDebInfo>:-gsplit-dwarf>)
endif()

if(MSVC)
    # Our sources are UTF-8 (comments and a few strings); conforming preprocessor and __cplusplus.
    add_compile_options(/utf-8 /Zc:preprocessor /Zc:__cplusplus)
endif()

option(ENGINE_SANITIZE "Enable ASan + UBSan (MSVC: ASan only)" OFF)
if(ENGINE_SANITIZE)
    if(MSVC)
        add_compile_options(/fsanitize=address)
    else()
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()

# Release builds name source files relative to the repo (in asserts, __FILE__): a shipped game doesn't
# carry this machine's folders.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options($<$<CONFIG:Release>:-ffile-prefix-map=${PROJECT_SOURCE_DIR}/=>)
endif()
