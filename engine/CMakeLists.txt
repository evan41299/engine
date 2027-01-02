# --- eng::physics: Box3D wrapper, no raylib/ECS dependency (unit-testable headless) ---
add_library(engine_physics STATIC src/physics/PhysicsWorld.cpp)
add_library(eng::physics ALIAS engine_physics)
target_include_directories(engine_physics PUBLIC include)
target_compile_features(engine_physics PUBLIC cxx_std_23)
target_link_libraries(engine_physics PRIVATE box3d::box3d eng::warnings)

# --- eng::jobs: worker threads (quilt) and the physics bridge, no raylib (unit-testable headless) ---
add_library(engine_jobs STATIC src/core/Jobs.cpp)
add_library(eng::jobs ALIAS engine_jobs)
target_include_directories(engine_jobs PUBLIC include)
target_compile_features(engine_jobs PUBLIC cxx_std_23)
target_link_libraries(engine_jobs PUBLIC quilt::quilt eng::physics PRIVATE eng::warnings)

# --- eng::gi: SwaGI probe updates on the job system, no raylib (unit-testable headless) ---
add_library(engine_gi STATIC src/render/GIWorker.cpp)
add_library(eng::gi ALIAS engine_gi)
target_include_directories(engine_gi PUBLIC include)
target_compile_features(engine_gi PUBLIC cxx_std_23)
target_link_libraries(engine_gi PUBLIC swaggi::swaggi eng::jobs PRIVATE eng::warnings)

# --- eng::shadertools: GLSL preprocessing, driver-log parsing, material parameters (text only) ---
add_library(engine_shadertools STATIC src/render/ShaderBuild.cpp src/render/MaterialParams.cpp)
add_library(eng::shadertools ALIAS engine_shadertools)
target_include_directories(engine_shadertools PUBLIC include)
target_compile_features(engine_shadertools PUBLIC cxx_std_23)
target_link_libraries(engine_shadertools PRIVATE eng::warnings)

# --- eng::lod: LOD chain generation on plain arrays (meshoptimizer), no raylib (unit-testable headless) ---
add_library(engine_lod STATIC src/render/LodBuild.cpp)
add_library(eng::lod ALIAS engine_lod)
target_include_directories(engine_lod PUBLIC include)
target_compile_features(engine_lod PUBLIC cxx_std_23)
target_link_libraries(engine_lod PRIVATE meshoptimizer eng::warnings)

# --- eng::engine: core, assets, scene/ECS, rendering, UI, audio ---------------
add_library(engine STATIC
    src/core/Application.cpp
    src/core/Input.cpp
    src/core/Console.cpp
    src/ui/ConsoleWindow.cpp
    src/game/GameSession.cpp
    src/game/Interaction.cpp
    src/game/Hands.cpp
    src/game/Water.cpp
    src/game/Registry.cpp
    src/core/InputMap.cpp
    src/core/Log.cpp
    src/core/Watchdog.cpp
    src/core/Platform.cpp
    src/core/FileNames.cpp
    src/core/Profiler.cpp
    src/project/Project.cpp
    src/project/QuickMenu.cpp
    src/assets/AssetManager.cpp
    src/assets/Gltf.cpp
    src/assets/ModelImport.cpp
    src/anim/AnimAsset.cpp
    src/anim/AnimSave.cpp
    src/anim/Bake.cpp
    src/anim/Animator.cpp
    src/anim/Mannequin.cpp
    src/anim/Skeleton.cpp
    src/scene/CameraRig.cpp
    src/scene/EntityId.cpp
    src/scene/Hierarchy.cpp
    src/scene/Particles.cpp
    src/scene/Cloud.cpp
    src/scene/Effect.cpp
    src/scene/Scene.cpp
    src/scene/SceneSerializer.cpp
    src/scene/Sequence.cpp
    src/scene/Spline.cpp
    src/scene/SceneSubsystem.cpp
    src/plugin/Plugins.cpp
    src/scene/WorldPartition.cpp
    src/render/InteractionMap.cpp
    src/render/MaterialLibrary.cpp
    src/render/Astronomy.cpp
    src/render/GameView.cpp
    src/render/Hud.cpp
    src/gfx/GlBackend.cpp
    src/render/Lods.cpp
    src/render/Instancing.cpp
    src/debug/DebugDraw.cpp
    src/render/Reflections.cpp
    src/render/Sky.cpp
    src/render/Clouds.cpp
    src/render/weather/Weather.cpp
    src/render/weather/Spray.cpp
    src/render/weather/SnowCaps.cpp
    src/render/SceneRenderer.cpp
    src/render/Cascades.cpp
    src/render/Shadows.cpp
    src/render/Occlusion.cpp
    src/render/Pieces.cpp
    src/render/ShaderWarmup.cpp
    src/gfx/GpuTimers.cpp
    src/render/PostChain.cpp
    src/render/RenderPipeline.cpp
    src/render/PostProcessVolumes.cpp
    src/render/MeshTriangles.cpp
    src/render/StaticGeometry.cpp
    src/render/SkyCapture.cpp
    src/render/GlobalIllumination.cpp
    src/render/PointLights.cpp
    src/render/ViewBuffers.cpp
    src/script/ScriptFileSystem.cpp
    src/script/ScriptSystem.cpp
    src/ui/ImGuiLayer.cpp)
add_library(eng::engine ALIAS engine)

if(ENGINE_AUDIO)
    target_sources(engine PRIVATE src/audio/AudioEngine.cpp src/audio/miniaudio_impl.c)
    target_link_libraries(engine PRIVATE deps::miniaudio)
    set(ENGINE_QOA_INCLUDE ${raylib_SOURCE_DIR}/src/external CACHE PATH "Directory with qoa.h (raylib ships it)")
    # By full path: raylib's external/ also has an older miniaudio.h, which must not shadow ours.
    set_source_files_properties(src/audio/miniaudio_impl.c PROPERTIES SKIP_PRECOMPILE_HEADERS ON
        COMPILE_DEFINITIONS ENGINE_QOA_H="${ENGINE_QOA_INCLUDE}/qoa.h")
else()
    target_sources(engine PRIVATE src/audio/AudioEngineNull.cpp)
endif()

target_include_directories(engine PUBLIC include PRIVATE src)
target_include_directories(engine SYSTEM PRIVATE ${ENGINE_GLFW_INCLUDE}) # raylib's GLFW: whether a pad has a layout (Input)

# PUBLIC = types that appear in include/ (raylib math, EnTT registry, ImGui for layers).
target_link_libraries(engine
    PUBLIC  eng::physics eng::jobs eng::gi eng::shadertools eng::lod raylib deps::imgui EnTT::EnTT nlohmann_json::nlohmann_json
    PRIVATE swag::core eng::warnings)

# Development fallbacks: the engine repo's own Demo project, and its content/ when there's none beside
# the executable. Release builds leave these paths out (a shipped game doesn't carry this machine's
# folders): they use the content/ next to them (dist copies it; so does the editor's release build).
set(_dev_path "$<NOT:$<CONFIG:Release>>")
target_compile_definitions(engine PUBLIC ENGINE_DEFAULT_PROJECT="$<${_dev_path}:${PROJECT_SOURCE_DIR}/projects/Demo>")
target_compile_definitions(engine PRIVATE ENGINE_CONTENT_DIR="$<${_dev_path}:${PROJECT_SOURCE_DIR}/content>"
                                          ENGINE_PLUGIN_DIR="$<${_dev_path}:${PROJECT_SOURCE_DIR}/plugins>"
                                          ENGINE_SOURCE_DIR="$<${_dev_path}:${PROJECT_SOURCE_DIR}>"
                                          ENGINE_SWAGGI_SHADERS="$<${_dev_path}:${SWAGGI_SHADER_DIR}>")
target_compile_definitions(engine PUBLIC ENG_PROFILING=$<BOOL:${ENGINE_PROFILING}> ENG_DEV_TOOLS=$<BOOL:${ENGINE_DEV_TOOLS}>)
target_precompile_headers(engine PRIVATE src/pch.hpp)
