#pragma once

namespace eng::gl {

/// A GL entry point raylib doesn't expose (looked up through GLFW, which raylib's desktop build
/// contains), or null: headless builds, GLES, or a driver without it.
[[nodiscard]] void* proc(const char* name);

/// Rebuilds all mip levels of a 2D texture from level 0 (glGenerateMipmap) and returns how many
/// levels it has. Quiet, unlike rlGenTextureMipmaps, which logs every call; falls back to it when GL
/// can't be reached directly.
int generateMipmaps(unsigned texture, int width, int height, int format);

} // namespace eng::gl
