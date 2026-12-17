#pragma once
// Unreal-style number fields for the whole editor, as drop-in replacements for ImGui's (same
// arguments):
//   - drag anywhere on the field to change it (relative: no jump to where you clicked). Shift drags
//     10x faster, Alt 100x finer;
//   - click without dragging (or double-click) to type a value; Enter applies it and keeps the field
//     in typing mode with the text selected, so typing again replaces it (Esc, Tab or a click
//     elsewhere leaves it; Esc while typing restores the value);
//   - sliders keep their filled bar and their range: dragging, and typed values, stay within it.
// Use these, not ImGui::Slider*/Drag*, in editor code.
#include <imgui.h>

namespace ui {

/// Once at startup: makes a click without moving on any drag field start typing.
void configureNumberFields();

bool SliderFloat(const char* label, float* v, float min, float max, const char* format = "%.3f", ImGuiSliderFlags flags = 0);
bool SliderFloat2(const char* label, float v[2], float min, float max, const char* format = "%.3f", ImGuiSliderFlags flags = 0);
bool SliderFloat3(const char* label, float v[3], float min, float max, const char* format = "%.3f", ImGuiSliderFlags flags = 0);
bool SliderFloat4(const char* label, float v[4], float min, float max, const char* format = "%.3f", ImGuiSliderFlags flags = 0);
bool SliderInt(const char* label, int* v, int min, int max, const char* format = "%d", ImGuiSliderFlags flags = 0);

bool DragFloat(const char* label, float* v, float speed = 1.0f, float min = 0.0f, float max = 0.0f, const char* format = "%.3f", ImGuiSliderFlags flags = 0);
bool DragFloat2(const char* label, float v[2], float speed = 1.0f, float min = 0.0f, float max = 0.0f, const char* format = "%.3f", ImGuiSliderFlags flags = 0);
bool DragFloat3(const char* label, float v[3], float speed = 1.0f, float min = 0.0f, float max = 0.0f, const char* format = "%.3f", ImGuiSliderFlags flags = 0);
bool DragFloat4(const char* label, float v[4], float speed = 1.0f, float min = 0.0f, float max = 0.0f, const char* format = "%.3f", ImGuiSliderFlags flags = 0);
bool DragInt(const char* label, int* v, float speed = 1.0f, int min = 0, int max = 0, const char* format = "%d", ImGuiSliderFlags flags = 0);

} // namespace ui
