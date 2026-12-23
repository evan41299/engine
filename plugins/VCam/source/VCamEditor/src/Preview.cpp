#include "Preview.hpp"

#include <algorithm>
#include <cmath>

// raylib's copy of stb_image_write, compiled here with its functions static: raylib's own (PNG only
// to memory) stay separate.
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace vcam {

Preview::~Preview() {
    if (small_.id && IsWindowReady()) UnloadRenderTexture(small_);
}

std::string Preview::jpeg(Texture2D picture, int width, int quality) {
    if (!picture.id || picture.width <= 0 || picture.height <= 0) return {};
    width = std::clamp(width, 64, 1280) & ~1;
    const int height = std::max(2, static_cast<int>(std::lround(static_cast<float>(width) * static_cast<float>(picture.height) / static_cast<float>(picture.width)))) & ~1;
    if (small_.texture.width != width || small_.texture.height != height) {
        if (small_.id) UnloadRenderTexture(small_);
        small_ = LoadRenderTexture(width, height);
    }
    // Scaled on the GPU (a little read back, not the whole viewport); render textures are upside down.
    BeginTextureMode(small_);
    ClearBackground(BLACK);
    DrawTexturePro(picture, {0, 0, static_cast<float>(picture.width), -static_cast<float>(picture.height)}, {0, 0, static_cast<float>(width), static_cast<float>(height)}, {0, 0}, 0, WHITE);
    EndTextureMode();
    Image img = LoadImageFromTexture(small_.texture);
    ImageFlipVertical(&img);
    ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8);
    std::string out;
    stbi_write_jpg_to_func([](void* to, void* data, int size) { static_cast<std::string*>(to)->append(static_cast<const char*>(data), static_cast<size_t>(size)); }, &out,
                           img.width, img.height, 3, img.data, std::clamp(quality, 1, 100));
    UnloadImage(img);
    return out;
}

} // namespace vcam
