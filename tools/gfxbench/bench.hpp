// gfxbench: the same scenes on two graphics backends (OpenGL through raylib/rlgl, Vulkan through raygpu),
// timed the same way, to decide whether moving the engine to raygpu pays off. See README.md.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace gfxbench {

using Mat4 = std::array<float, 16>; // column-major, as GLSL reads it
struct Vec4 { float x, y, z, w; };

// One unit cube, positions and normals in separate streams (the layout both backends take most simply).
struct Cube {
    std::array<float, 72> pos, nrm;
    std::array<std::uint32_t, 36> idx;
};
const Cube& cube();

// Grid offsets for n cubes (xyz, w unused), shared so both backends draw exactly the same scene.
std::vector<Vec4> offsets(int n);

// The per-backend half. Draw calls happen between begin() and end(); end() presents.
struct Backend {
    virtual ~Backend() = default;
    virtual const char* name() const = 0;
    virtual void open(int w, int h, std::span<const Vec4> offsets) = 0; // window, shaders, buffers
    virtual bool alive() = 0;
    virtual void title(const char* t) = 0;
    virtual void begin(const Mat4& viewProj) = 0;
    virtual void instanced(int n) = 0;     // one call drawing n cubes
    virtual void separate(int n) = 0;      // n calls, a uniform update before each (how the engine draws today)
    virtual bool hasPacked() const { return false; }
    virtual void packed(int) {}            // n calls, offsets in one buffer picked by firstInstance (no per-draw upload)
    virtual void fill(int passes) = 0;     // full-screen passes of a heavy fragment shader, depth off
    virtual void end() = 0;
    virtual void shot(const char* path) = 0; // the frame just presented, as a PNG
};
std::unique_ptr<Backend> makeBackend();

// Shared fragment-heavy body (GLSL, valid in 330 and 450): ~ the cost of a lit, textured post pass.
inline constexpr const char* kFillBody = R"(
float h(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float n(vec2 p) { vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
    return mix(mix(h(i), h(i + vec2(1, 0)), f.x), mix(h(i + vec2(0, 1)), h(i + vec2(1, 1)), f.x), f.y); }
vec4 shade(vec2 uv) { float v = 0.0, a = 0.5; vec2 p = uv * 8.0;
    for (int k = 0; k < 24; ++k) { v += a * n(p); p = p * 2.03 + vec2(1.7, 9.2); a *= 0.55; }
    return vec4(v, v * 0.8, v * 0.6, 1.0); }
)";

} // namespace gfxbench
