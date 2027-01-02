add_executable(editor
    src/main.cpp
    src/ParticleSystemEditor.cpp
    src/EditorLayer.cpp
    src/EditActions.cpp
    src/EditorExtensions.cpp
    src/EditorQuickMenu.cpp
    src/EditorCoop.cpp src/EditorBench.cpp src/GpuChoice.cpp src/CoopHistory.cpp src/PadModes.cpp src/Keymap.cpp src/CoopCard.cpp src/CoopFields.cpp src/Pivot.cpp src/ModelMaterial.cpp
    src/EditorGamepad.cpp
    src/quickmenu/RadialMenu.cpp
    src/quickmenu/PlacementTool.cpp
    src/quickmenu/QuickMenuSettings.cpp
    src/quickmenu/PlaceCommand.cpp
    src/PluginsWindow.cpp
    src/WindowChrome.cpp
    src/Workspace.cpp
    src/EditorStyle.cpp
    src/ViewportTools.cpp
    src/TransformModal.cpp
    src/SelectionMode.cpp
    src/SplineEditing.cpp
    src/PoseEditing.cpp
    src/Hiding.cpp
    src/sequencer/Sequencer.cpp
    src/DockTabs.cpp
    src/modeling/EditMesh.cpp
    src/modeling/ModelingMode.cpp
    src/paint/PixelCanvas.cpp
    src/paint/PixelEditor.cpp
    src/PrefabEditor.cpp
    src/AssetCatalog.cpp
    src/AssetPicker.cpp
    src/SettingsPages.cpp
    src/Process.cpp
    src/Packager.cpp
    src/PackageWindow.cpp
    src/CommandPalette.cpp
    src/PlayChanges.cpp
    src/EditorPalette.cpp
    src/PropertyEdit.cpp
    src/ui/NumberFields.cpp
    src/ParamWidgets.cpp
    src/RenderSettingsUI.cpp
    src/InputBindingsUI.cpp
    src/FieldInspector.cpp
    src/EmitterFields.cpp
    src/PreviewWorld.cpp
    src/code/Languages.cpp
    src/code/SwagAssist.cpp
    src/panels/HierarchyPanel.cpp
    src/panels/InspectorPanel.cpp
    src/panels/ConsolePanel.cpp
    src/panels/ContentBrowser.cpp
    src/panels/CodeEditor.cpp
    src/panels/MaterialPanel.cpp
    src/panels/WorldSettingsPanel.cpp
    src/panels/SettingsPanel.cpp
    src/panels/ProfilerPanel.cpp)
target_include_directories(editor PRIVATE src)
target_include_directories(editor SYSTEM PRIVATE ${ENGINE_GLFW_INCLUDE}) # raylib's GLFW: live window and cursor positions
target_link_libraries(editor PRIVATE eng::engine eng::game ${ENGINE_RUNTIME_MODULES} ${ENGINE_EDITOR_MODULES} nlohmann_json::nlohmann_json eng::warnings)
target_precompile_headers(editor PRIVATE <imgui.h> <entt/entity/registry.hpp> <raylib.h> <raymath.h>)
set_target_properties(editor PROPERTIES ENABLE_EXPORTS ON) # -rdynamic: function names in crash stack traces

# Release builds of the engine don't know where the repo's content/ is: give the editor its own copy.
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    engine_plugin_copy_commands(_plugin_copies $<TARGET_FILE_DIR:editor>)
    add_custom_command(TARGET editor POST_BUILD
        ${_plugin_copies}
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/content $<TARGET_FILE_DIR:editor>/content
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${SWAGGI_SHADER_DIR} $<TARGET_FILE_DIR:editor>/content/swaggi
        VERBATIM)
endif()

# Package Game runs CMake on the engine's source: where it is, the CMake that built this editor (when
# there's none on PATH), and the libraries this build already downloaded (no downloads when packaging).
engine_dep_source_list(ENGINE_DEP_SOURCE_LIST) # every downloaded library, plugins' too
target_compile_definitions(editor PRIVATE ENGINE_SOURCE_DIR="${PROJECT_SOURCE_DIR}" ENGINE_CMAKE_COMMAND="${CMAKE_COMMAND}"
                                          ENGINE_DEP_SOURCES="${ENGINE_DEP_SOURCE_LIST}")
set_source_files_properties(src/Process.cpp src/GpuChoice.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON) # <windows.h> and raylib don't mix
