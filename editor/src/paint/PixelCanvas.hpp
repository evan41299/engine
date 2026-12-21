#pragma once
// The Pixel Editor's picture: RGBA pixels and what the tools do to them (pencil, eraser, line,
// rectangle, fill, resize). Pure data, no GL or ImGui: tested headless (tests/pixel_test.cpp).
// Painting replaces pixels, alpha included (a pixel-art pencil, not a blending brush).
#include <cstdint>
#include <vector>

#include <raylib.h>

namespace editor::paint {

class Canvas {
public:
    Canvas() = default;
    Canvas(int width, int height, Color fill = {0, 0, 0, 0});
    /// From any raylib image (converted to RGBA8).
    [[nodiscard]] static Canvas fromImage(const Image& image);
    /// A raylib image of the pixels (UnloadImage it).
    [[nodiscard]] Image toImage() const;

    [[nodiscard]] int width() const noexcept { return w_; }
    [[nodiscard]] int height() const noexcept { return h_; }
    [[nodiscard]] bool inside(int x, int y) const noexcept { return x >= 0 && y >= 0 && x < w_ && y < h_; }
    [[nodiscard]] Color at(int x, int y) const { return inside(x, y) ? px_[index(x, y)] : Color{0, 0, 0, 0}; }
    void set(int x, int y, Color c);
    [[nodiscard]] const std::vector<Color>& pixels() const noexcept { return px_; }
    [[nodiscard]] bool operator==(const Canvas& o) const;

    /// A square dab `size` pixels across centred on (x, y); `mirror` also paints its reflection
    /// across the picture's vertical middle (symmetrical sprites).
    void dab(int x, int y, int size, Color c, bool mirror = false);
    /// Dabs along the line (inclusive at both ends, no gaps).
    void line(int x0, int y0, int x1, int y1, int size, Color c, bool mirror = false);
    /// The rectangle between two corners: its outline (`size` thick) or filled.
    void rect(int x0, int y0, int x1, int y1, int size, Color c, bool filled, bool mirror = false);
    /// Flood fill: the area of exactly this pixel's color, joined edge to edge. False if nothing changed.
    bool fill(int x, int y, Color c, bool mirror = false);

    /// The same pixels on a bigger / smaller picture, kept at the top-left (the rest transparent).
    [[nodiscard]] Canvas resized(int width, int height) const;
    /// Stretched or shrunk to the new size, pixel for pixel (nearest: stays sharp).
    [[nodiscard]] Canvas scaled(int width, int height) const;
    /// Flipped left-right / top-bottom.
    [[nodiscard]] Canvas flipped(bool horizontal) const;

private:
    [[nodiscard]] size_t index(int x, int y) const noexcept { return static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x); }
    void plot(int x, int y, int size, Color c);

    int w_ = 0, h_ = 0;
    std::vector<Color> px_;
};

/// The sizes the resolution menus offer.
inline constexpr int kSizes[]{8, 16, 24, 32, 48, 64, 96, 128, 256, 512, 1024};

} // namespace editor::paint
