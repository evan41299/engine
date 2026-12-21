#include "paint/PixelCanvas.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace editor::paint {

namespace {
bool same(Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }
} // namespace

Canvas::Canvas(int width, int height, Color fill)
    : w_(std::max(width, 1)), h_(std::max(height, 1)), px_(static_cast<size_t>(w_) * static_cast<size_t>(h_), fill) {}

Canvas Canvas::fromImage(const Image& image) {
    Image copy = ImageCopy(image);
    ImageFormat(&copy, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    Canvas c(copy.width, copy.height);
    if (copy.data) std::memcpy(c.px_.data(), copy.data, c.px_.size() * sizeof(Color));
    UnloadImage(copy);
    return c;
}

Image Canvas::toImage() const {
    Image img = GenImageColor(w_, h_, BLANK);
    std::memcpy(img.data, px_.data(), px_.size() * sizeof(Color));
    return img;
}

void Canvas::set(int x, int y, Color c) {
    if (inside(x, y)) px_[index(x, y)] = c;
}

bool Canvas::operator==(const Canvas& o) const {
    return w_ == o.w_ && h_ == o.h_ && std::equal(px_.begin(), px_.end(), o.px_.begin(), same);
}

void Canvas::plot(int x, int y, int size, Color c) {
    const int lo = -(size - 1) / 2, hi = size / 2; // size 2 covers (x, x+1): the dab sits under the cursor
    for (int dy = lo; dy <= hi; ++dy)
        for (int dx = lo; dx <= hi; ++dx) set(x + dx, y + dy, c);
}

void Canvas::dab(int x, int y, int size, Color c, bool mirror) {
    size = std::max(size, 1);
    plot(x, y, size, c);
    if (mirror) { // its reflection: what's at x is at w-1-x, and the dab's extent flips with it
        const int lo = -(size - 1) / 2, hi = size / 2;
        for (int dy = lo; dy <= hi; ++dy)
            for (int dx = lo; dx <= hi; ++dx) set(w_ - 1 - (x + dx), y + dy, c);
    }
}

void Canvas::line(int x0, int y0, int x1, int y1, int size, Color c, bool mirror) {
    const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) { // Bresenham
        dab(x0, y0, size, c, mirror);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) err += dy, x0 += sx;
        if (e2 <= dx) err += dx, y0 += sy;
    }
}

void Canvas::rect(int x0, int y0, int x1, int y1, int size, Color c, bool filled, bool mirror) {
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    if (filled) {
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                set(x, y, c);
                if (mirror) set(w_ - 1 - x, y, c);
            }
        return;
    }
    size = std::max(size, 1);
    for (int t = 0; t < size; ++t) { // `size` rings, inward
        const int a = x0 + t, b = x1 - t, top = y0 + t, bottom = y1 - t;
        if (a > b || top > bottom) break;
        for (int x = a; x <= b; ++x) dab(x, top, 1, c, mirror), dab(x, bottom, 1, c, mirror);
        for (int y = top; y <= bottom; ++y) dab(a, y, 1, c, mirror), dab(b, y, 1, c, mirror);
    }
}

bool Canvas::fill(int x, int y, Color c, bool mirror) {
    bool changed = false;
    const auto flood = [&](int sx, int sy) {
        if (!inside(sx, sy)) return;
        const Color from = at(sx, sy);
        if (same(from, c)) return;
        std::vector<std::pair<int, int>> todo{{sx, sy}};
        while (!todo.empty()) {
            const auto [px, py] = todo.back();
            todo.pop_back();
            if (!inside(px, py) || !same(at(px, py), from)) continue;
            set(px, py, c);
            changed = true;
            todo.insert(todo.end(), {{px + 1, py}, {px - 1, py}, {px, py + 1}, {px, py - 1}});
        }
    };
    flood(x, y);
    if (mirror) flood(w_ - 1 - x, y);
    return changed;
}

Canvas Canvas::resized(int width, int height) const {
    Canvas out(width, height);
    for (int y = 0; y < std::min(h_, out.h_); ++y)
        for (int x = 0; x < std::min(w_, out.w_); ++x) out.set(x, y, at(x, y));
    return out;
}

Canvas Canvas::scaled(int width, int height) const {
    Canvas out(width, height);
    for (int y = 0; y < out.h_; ++y)
        for (int x = 0; x < out.w_; ++x) out.set(x, y, at(x * w_ / out.w_, y * h_ / out.h_));
    return out;
}

Canvas Canvas::flipped(bool horizontal) const {
    Canvas out(w_, h_);
    for (int y = 0; y < h_; ++y)
        for (int x = 0; x < w_; ++x) out.set(x, y, horizontal ? at(w_ - 1 - x, y) : at(x, h_ - 1 - y));
    return out;
}

} // namespace editor::paint
