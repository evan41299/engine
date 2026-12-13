add_executable(editor
    src/main.cpp
    src/EditorLayer.cpp)
target_include_directories(editor PRIVATE src)
target_link_libraries(editor PRIVATE eng::engine eng::warnings)
