#pragma once
#include <imgui.h>
#include <raylib.h>

/// Shows a render texture (stored upside down) at `size`, flipped with explicit UVs. (rlImGui's
/// negative source height maps v to 0..-1, which only flips on textures that repeat; post
/// targets clamp.)
inline void renderImage(const Texture2D& texture, ImVec2 size) {
    ImGui::Image(static_cast<ImTextureID>(texture.id), size, {0, 1}, {1, 0});
}
