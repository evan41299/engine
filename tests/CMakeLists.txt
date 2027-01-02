# Physics is tested headless; swap in doctest/Catch2 via FetchContent as tests grow.
add_executable(engine_tests smoke_test.cpp)
target_link_libraries(engine_tests PRIVATE eng::physics eng::warnings)
add_test(NAME engine_tests COMMAND engine_tests)

# No rlgl or raw GL outside engine/src/gfx (the graphics backend boundary).
add_test(NAME gfx_boundary COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/gfx_boundary.cmake)
add_test(NAME shader_rules COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/shader_rules.cmake)

# The Vulkan / WebGPU shader path: every engine shader and material, GLSL 4.50 -> SPIR-V through glslang.
option(ENGINE_SPIRV_TESTS "Compile every shader to SPIR-V with glslang (fetches glslang)" ON)
if(ENGINE_SPIRV_TESTS)
    set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
    set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
    set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
    set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
    set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
    set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(glslang GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git GIT_TAG 16.7.0 GIT_SHALLOW TRUE SYSTEM EXCLUDE_FROM_ALL)
    engine_quiet_fetch(glslang)
    add_executable(spirv_tests spirv_test.cpp)
    target_compile_definitions(spirv_tests PRIVATE ENGINE_CONTENT_DIR="${PROJECT_SOURCE_DIR}/content" ENGINE_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
                                                   SWAGGI_SHADER_DIR="${SWAGGI_SHADER_DIR}")
    target_link_libraries(spirv_tests PRIVATE eng::shadertools glslang::glslang glslang::glslang-default-resource-limits eng::warnings)
    add_test(NAME spirv_tests COMMAND spirv_tests)
endif()

add_executable(shader_tests shader_test.cpp)
target_link_libraries(shader_tests PRIVATE eng::shadertools eng::warnings)
add_test(NAME shader_tests COMMAND shader_tests)

# Transform hierarchy, sun/moon positions and shadow cascades: raymath is header-only, so this needs raylib's headers but no window.
add_executable(hierarchy_tests hierarchy_test.cpp ${PROJECT_SOURCE_DIR}/engine/src/scene/Hierarchy.cpp ${PROJECT_SOURCE_DIR}/engine/src/render/Astronomy.cpp
    ${PROJECT_SOURCE_DIR}/engine/src/render/Cascades.cpp ${PROJECT_SOURCE_DIR}/engine/src/render/MeshTriangles.cpp)
target_include_directories(hierarchy_tests PRIVATE ${PROJECT_SOURCE_DIR}/engine/include)
target_link_libraries(hierarchy_tests PRIVATE raylib EnTT::EnTT eng::physics swaggi::swaggi eng::warnings)
add_test(NAME hierarchy_tests COMMAND hierarchy_tests)

# Profiler (with a fake GPU timer) and project settings: no window, no GPU.
add_executable(core_tests core_test.cpp ${PROJECT_SOURCE_DIR}/engine/src/core/Profiler.cpp ${PROJECT_SOURCE_DIR}/engine/src/project/Project.cpp ${PROJECT_SOURCE_DIR}/engine/src/project/QuickMenu.cpp
    ${PROJECT_SOURCE_DIR}/engine/src/core/FileNames.cpp ${PROJECT_SOURCE_DIR}/engine/src/core/InputMap.cpp
    ${PROJECT_SOURCE_DIR}/engine/src/core/Watchdog.cpp)
target_include_directories(core_tests PRIVATE ${PROJECT_SOURCE_DIR}/engine/include)
target_link_libraries(core_tests PRIVATE raylib eng::shadertools swaggi::swaggi nlohmann_json::nlohmann_json eng::warnings) # raylib: key codes only
add_test(NAME core_tests COMMAND core_tests)

# Physics on the job system: matches single-threaded bit for bit, rebuilds, spreads over threads.
# LOD chains (meshoptimizer) on plain arrays: levels, error budgets, attributes, cache format.
add_executable(lod_tests lod_test.cpp)
target_link_libraries(lod_tests PRIVATE eng::lod eng::warnings)
add_test(NAME lod_tests COMMAND lod_tests)

add_executable(jobs_tests jobs_test.cpp)
target_link_libraries(jobs_tests PRIVATE eng::jobs eng::physics eng::warnings)
add_test(NAME jobs_tests COMMAND jobs_tests)

# Global illumination on the job system: matches serial, uses the workers, emitters light their surroundings.
add_executable(gi_tests gi_test.cpp)
target_link_libraries(gi_tests PRIVATE eng::gi eng::warnings)
add_test(NAME gi_tests COMMAND gi_tests)

# Needs a GL context (opens a small window): sky capture and static geometry for GI.
option(ENGINE_RENDER_TESTS "Tests that open a window and render (sky capture, static geometry)" OFF)
# Entity ids, scene/prefab round trips and format upgrades: links the engine but opens no window.
add_executable(scene_tests scene_test.cpp ${PROJECT_SOURCE_DIR}/editor/src/AssetCatalog.cpp ${PROJECT_SOURCE_DIR}/editor/src/code/SwagAssist.cpp ${PROJECT_SOURCE_DIR}/editor/src/CoopHistory.cpp ${PROJECT_SOURCE_DIR}/editor/src/CoopCard.cpp ${PROJECT_SOURCE_DIR}/editor/src/CoopFields.cpp ${PROJECT_SOURCE_DIR}/editor/src/Pivot.cpp ${PROJECT_SOURCE_DIR}/editor/src/ModelMaterial.cpp)
target_include_directories(scene_tests PRIVATE ${PROJECT_SOURCE_DIR}/editor/src)
target_compile_definitions(scene_tests PRIVATE ENGINE_DEMO_ASSETS="${PROJECT_SOURCE_DIR}/projects/Demo/assets") # its scripts must compile
target_link_libraries(scene_tests PRIVATE eng::engine nlohmann_json::nlohmann_json eng::warnings)
add_test(NAME scene_tests COMMAND scene_tests)

# Skeletal animation: glTF skeletons/clips, the mannequin's names, sampling, retargeting, the Animator (no GPU).
add_executable(anim_tests anim_test.cpp)
target_compile_definitions(anim_tests PRIVATE ENGINE_DEMO_ASSETS="${PROJECT_SOURCE_DIR}/projects/Demo/assets")
target_link_libraries(anim_tests PRIVATE eng::engine eng::warnings)
add_test(NAME anim_tests COMMAND anim_tests)

# Mixing, 3D panning, loops, fades, voices and audio.* in scripts, rendered offline (no sound card).
add_executable(audio_tests audio_test.cpp)
target_compile_definitions(audio_tests PRIVATE ENGINE_DEMO_ASSETS="${PROJECT_SOURCE_DIR}/projects/Demo/assets")
target_link_libraries(audio_tests PRIVATE eng::engine eng::warnings)
add_test(NAME audio_tests COMMAND audio_tests)

# Plugins (descriptors, enabling, modules, content keys, scene subsystems) and world partition streaming: headless.
add_executable(world_tests world_test.cpp)
target_link_libraries(world_tests PRIVATE eng::engine eng::warnings)
add_test(NAME world_tests COMMAND world_tests)

if(ENGINE_RENDER_TESTS)
    add_executable(render_tests render_test.cpp)
    target_compile_definitions(render_tests PRIVATE ENGINE_DEMO_ASSETS="${PROJECT_SOURCE_DIR}/projects/Demo/assets")
    target_link_libraries(render_tests PRIVATE eng::engine eng::warnings)
    add_test(NAME render_tests COMMAND render_tests)

    # Editor tools on a scene: selection, multi-entity property edits, drop to surface, box select.
    add_executable(editor_tests editor_test.cpp ${PROJECT_SOURCE_DIR}/editor/src/PropertyEdit.cpp ${PROJECT_SOURCE_DIR}/editor/src/ViewportTools.cpp
        ${PROJECT_SOURCE_DIR}/editor/src/PlayChanges.cpp ${PROJECT_SOURCE_DIR}/editor/src/quickmenu/PlacementTool.cpp
        ${PROJECT_SOURCE_DIR}/editor/src/EditActions.cpp ${PROJECT_SOURCE_DIR}/editor/src/modeling/EditMesh.cpp ${PROJECT_SOURCE_DIR}/editor/src/modeling/ModelingMode.cpp ${PROJECT_SOURCE_DIR}/editor/src/TransformModal.cpp ${PROJECT_SOURCE_DIR}/editor/src/SelectionMode.cpp ${PROJECT_SOURCE_DIR}/editor/src/Hiding.cpp ${PROJECT_SOURCE_DIR}/editor/src/PoseEditing.cpp ${PROJECT_SOURCE_DIR}/editor/src/sequencer/Sequencer.cpp ${PROJECT_SOURCE_DIR}/editor/src/ui/NumberFields.cpp ${PROJECT_SOURCE_DIR}/editor/src/DockTabs.cpp
        ${PROJECT_SOURCE_DIR}/editor/src/paint/PixelCanvas.cpp ${PROJECT_SOURCE_DIR}/editor/src/paint/PixelEditor.cpp ${PROJECT_SOURCE_DIR}/editor/src/AssetPicker.cpp ${PROJECT_SOURCE_DIR}/editor/src/AssetCatalog.cpp ${PROJECT_SOURCE_DIR}/editor/src/code/SwagAssist.cpp ${PROJECT_SOURCE_DIR}/editor/src/PadModes.cpp ${PROJECT_SOURCE_DIR}/editor/src/CoopHistory.cpp ${PROJECT_SOURCE_DIR}/editor/src/Keymap.cpp)
    target_include_directories(editor_tests PRIVATE ${PROJECT_SOURCE_DIR}/editor/src)
    target_compile_definitions(editor_tests PRIVATE ENGINE_DEMO_ASSETS="${PROJECT_SOURCE_DIR}/projects/Demo/assets")
    target_link_libraries(editor_tests PRIVATE eng::engine deps_imgui nlohmann_json::nlohmann_json eng::warnings)
    add_test(NAME editor_tests COMMAND editor_tests)
endif()

# Editor number fields (drag / click to type / Enter keeps typing), with simulated ImGui input.
add_executable(number_fields_tests number_fields_test.cpp ${PROJECT_SOURCE_DIR}/editor/src/ui/NumberFields.cpp)
target_include_directories(number_fields_tests PRIVATE ${PROJECT_SOURCE_DIR}/editor/src)
target_link_libraries(number_fields_tests PRIVATE deps_imgui eng::warnings)
add_test(NAME number_fields_tests COMMAND number_fields_tests)

# Editor title bar: window buttons, dragging (with lagging input events) and edge resizing, against a fake OS window.
add_executable(window_chrome_tests window_chrome_test.cpp ${PROJECT_SOURCE_DIR}/editor/src/WindowChrome.cpp)
target_include_directories(window_chrome_tests PRIVATE ${PROJECT_SOURCE_DIR}/editor/src)
target_include_directories(window_chrome_tests SYSTEM PRIVATE ${ENGINE_GLFW_INCLUDE})
target_link_libraries(window_chrome_tests PRIVATE deps_imgui raylib eng::warnings)
add_test(NAME window_chrome_tests COMMAND window_chrome_tests)

# Command palette: fuzzy matching and keyboard use, with simulated ImGui input.
add_executable(palette_tests palette_test.cpp ${PROJECT_SOURCE_DIR}/editor/src/CommandPalette.cpp)
target_include_directories(palette_tests PRIVATE ${PROJECT_SOURCE_DIR}/editor/src)
target_link_libraries(palette_tests PRIVATE deps_imgui eng::warnings)
add_test(NAME palette_tests COMMAND palette_tests)

# Package Game: running tools, the packaging plan, progress (ENGINE_TEST_PACKAGE=1: a real package).
add_executable(packager_tests packager_test.cpp ${PROJECT_SOURCE_DIR}/editor/src/Process.cpp ${PROJECT_SOURCE_DIR}/editor/src/Packager.cpp)
target_include_directories(packager_tests PRIVATE ${PROJECT_SOURCE_DIR}/editor/src)
target_link_libraries(packager_tests PRIVATE eng::engine eng::warnings)
engine_dep_source_list(ENGINE_DEP_SOURCE_LIST)
target_compile_definitions(packager_tests PRIVATE ENGINE_SOURCE_DIR="${PROJECT_SOURCE_DIR}" ENGINE_CMAKE_COMMAND="${CMAKE_COMMAND}"
                                                  ENGINE_DEP_SOURCES="${ENGINE_DEP_SOURCE_LIST}")
add_test(NAME packager_tests COMMAND packager_tests)

# The quick menu (hold Space): the wheel's picking, place commands, settings in project.json, drawing.
add_executable(quickmenu_tests quickmenu_test.cpp ${PROJECT_SOURCE_DIR}/editor/src/EditorExtensions.cpp ${PROJECT_SOURCE_DIR}/editor/src/quickmenu/RadialMenu.cpp ${PROJECT_SOURCE_DIR}/editor/src/quickmenu/PlaceCommand.cpp)
target_include_directories(quickmenu_tests PRIVATE ${PROJECT_SOURCE_DIR}/editor/src)
target_link_libraries(quickmenu_tests PRIVATE eng::engine eng::warnings)
add_test(NAME quickmenu_tests COMMAND quickmenu_tests)

# Window > Plugins' New Plugin: the skeleton it writes (descriptor, modules) is a plugin the manager finds.
add_executable(plugin_skeleton_tests plugin_skeleton_test.cpp ${PROJECT_SOURCE_DIR}/editor/src/PluginsWindow.cpp)
target_include_directories(plugin_skeleton_tests PRIVATE ${PROJECT_SOURCE_DIR}/editor/src)
target_link_libraries(plugin_skeleton_tests PRIVATE eng::engine eng::warnings)
add_test(NAME plugin_skeleton_tests COMMAND plugin_skeleton_tests)

# The Modeling mode's mesh operations (no window).
add_executable(editmesh_tests editmesh_test.cpp ${PROJECT_SOURCE_DIR}/editor/src/modeling/EditMesh.cpp)
target_include_directories(editmesh_tests PRIVATE ${PROJECT_SOURCE_DIR}/editor/src)
target_link_libraries(editmesh_tests PRIVATE raylib eng::warnings)
add_test(NAME editmesh_tests COMMAND editmesh_tests)

# The Pixel Editor's canvas and tools (no window).
add_executable(pixel_tests pixel_test.cpp ${PROJECT_SOURCE_DIR}/editor/src/paint/PixelCanvas.cpp)
target_include_directories(pixel_tests PRIVATE ${PROJECT_SOURCE_DIR}/editor/src)
target_link_libraries(pixel_tests PRIVATE raylib eng::warnings)
add_test(NAME pixel_tests COMMAND pixel_tests)
