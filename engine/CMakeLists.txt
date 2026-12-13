add_library(engine STATIC)
add_library(eng::engine ALIAS engine)

target_sources(engine PRIVATE
    src/core/Application.cpp
    src/audio/AudioEngine.cpp
    src/audio/miniaudio_impl.c
    src/physics/PhysicsWorld.cpp
    src/ui/ImGuiLayer.cpp)

target_include_directories(engine PUBLIC include PRIVATE src)

# Public: what headers in include/ expose. Private: hidden behind pimpl.
target_link_libraries(engine
    PUBLIC  raylib deps::imgui
    PRIVATE deps::miniaudio box3d::box3d eng::warnings)

target_compile_definitions(engine PUBLIC ENGINE_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets")

target_precompile_headers(engine PRIVATE src/pch.hpp)
set_source_files_properties(src/audio/miniaudio_impl.c PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
