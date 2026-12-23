#pragma once
// The VCam's preview: the viewport's picture, scaled down on the GPU and read back as a JPEG.
#include <string>

#include <raylib.h>

namespace vcam {

class Preview {
public:
    ~Preview();
    /// Main thread. `width` pixels wide (its height keeps the picture's shape), JPEG `quality` 1..100.
    [[nodiscard]] std::string jpeg(Texture2D picture, int width, int quality);

private:
    RenderTexture2D small_{};
};

} // namespace vcam
