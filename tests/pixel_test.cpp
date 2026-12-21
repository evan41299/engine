// The Pixel Editor's canvas and tools (editor/src/paint/PixelCanvas.hpp), headless.
#include <cstdio>

#include "paint/PixelCanvas.hpp"

using editor::paint::Canvas;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

constexpr Color kRed{255, 0, 0, 255}, kClear{0, 0, 0, 0}, kGhost{0, 0, 255, 128};
bool is(Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }

int count(const Canvas& c, Color col) {
    int n = 0;
    for (const Color p : c.pixels()) n += is(p, col) ? 1 : 0;
    return n;
}

} // namespace

int main() {
    Canvas c(16, 16);
    check(c.width() == 16 && c.height() == 16 && count(c, kClear) == 256, "a new 16x16 picture is all transparent");
    c.dab(5, 5, 1, kRed);
    check(count(c, kRed) == 1 && is(c.at(5, 5), kRed), "a 1 px dab paints one pixel");
    c.dab(5, 5, 3, kGhost);
    check(count(c, kGhost) == 9 && is(c.at(4, 4), kGhost) && c.at(4, 4).a == 128, "a 3 px dab paints 3x3, alpha kept (half see-through)");
    Canvas edge(8, 8);
    edge.dab(0, 0, 3, kRed);
    check(count(edge, kRed) == 4, "a dab at the corner clips to the picture");

    Canvas m(16, 4);
    m.dab(2, 1, 1, kRed, true);
    check(is(m.at(2, 1), kRed) && is(m.at(13, 1), kRed) && count(m, kRed) == 2, "Mirror paints the reflection across the middle");
    Canvas m2(16, 4);
    m2.dab(2, 1, 2, kRed, true);
    check(count(m2, kRed) == 8 && is(m2.at(13, 1), kRed) && is(m2.at(12, 1), kRed), "...a 2 px dab's reflection lines up too");

    Canvas l(16, 16);
    l.line(0, 0, 15, 7, 1, kRed);
    bool joined = true; // every column has a pixel: no gaps
    for (int x = 0; x < 16; ++x) {
        bool any = false;
        for (int y = 0; y < 16; ++y) any |= is(l.at(x, y), kRed);
        joined &= any;
    }
    check(joined && is(l.at(0, 0), kRed) && is(l.at(15, 7), kRed) && count(l, kRed) == 16, "a line reaches both ends without gaps");

    Canvas r(10, 10);
    r.rect(1, 1, 8, 6, 1, kRed, false);
    check(count(r, kRed) == 2 * 8 + 2 * 4 && is(r.at(1, 1), kRed) && is(r.at(4, 3), kClear), "a rectangle outline");
    r.rect(8, 6, 1, 1, 1, kGhost, true); // corners either way round
    check(count(r, kGhost) == 8 * 6, "...and filled");

    Canvas f(8, 8);
    f.rect(2, 2, 5, 5, 1, kRed, false); // a ring
    check(f.fill(3, 3, kGhost) && count(f, kGhost) == 4, "fill stays inside the ring");
    check(f.fill(0, 0, kGhost) && count(f, kGhost) == 4 + (64 - 16), "fill outside the ring stops at it");
    check(!f.fill(0, 0, kGhost), "filling with the same color changes nothing");

    Canvas s(4, 4);
    s.set(3, 0, kRed);
    const Canvas big = s.resized(8, 6), small = s.resized(2, 2), up = s.scaled(8, 8);
    check(big.width() == 8 && is(big.at(3, 0), kRed) && is(big.at(7, 5), kClear) && count(small, kRed) == 0, "crop / extend keeps pixels at the top-left");
    check(count(up, kRed) == 4 && is(up.at(6, 0), kRed) && is(up.at(7, 1), kRed), "scaling 2x makes each pixel 2x2 (sharp)");
    check(is(s.flipped(true).at(0, 0), kRed) && is(s.flipped(false).at(3, 3), kRed), "flip left-right and top-bottom");

    Canvas img(5, 3);
    img.set(4, 2, kGhost);
    Image raw = img.toImage();
    const Canvas back = Canvas::fromImage(raw);
    UnloadImage(raw);
    check(back == img && back.at(4, 2).a == 128, "to a raylib image and back, alpha and all");

    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
