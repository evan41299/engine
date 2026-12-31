#pragma once
// The Fracture Editor window (FractureEditor.cpp): a fracture asset with a live preview broken by the real runtime.
#include <string>

struct EditorContext;

namespace destruction_editor {
inline constexpr const char* kPanel = "Fracture Editor";
/// Opens `key` (a .fracture.json) in the window and brings it forward.
void open(EditorContext& ctx, const std::string& key);
void draw(EditorContext& ctx, bool* visible);
/// Frees the preview's world and renderer (the plugin is going).
void close();
} // namespace destruction_editor
