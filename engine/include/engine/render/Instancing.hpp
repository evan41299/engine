#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <raylib.h>

namespace eng {

/// Per-frame automatic instancing: draws of the same mesh with the same material become one
/// instanced draw, and every other draw of a material with an instanced variant is packed into the
/// same buffer (a call each, the material bound once per run). Nothing to author; Project Settings can
/// turn it off (every mesh an ordinary draw, to compare).
struct InstancingSettings {
    bool enabled = true;
    int minBatch = 2; // fewer identical draws than this are a call each (still packed)
};

/// One instance as the INSTANCED shader variants read it (vertex attributes 10..15: see lit.vs).
struct Instance {
    float model[16];    // column-major, as GL reads a mat4 (raylib's Matrix struct is laid out by rows)
    float tint[4];      // MeshRenderer tint, 0..1 sRGB (colDiffuse in ordinary draws)
    float data[4];      // x: LOD cross-fade (LodSelect.hpp), y: LOD level (the LOD Coloration view)

    [[nodiscard]] static Instance make(const Matrix& m, Color tint = WHITE, float lodFade = 0.0f, int lodLevel = 0) noexcept {
        return {{m.m0, m.m1, m.m2, m.m3, m.m4, m.m5, m.m6, m.m7, m.m8, m.m9, m.m10, m.m11, m.m12, m.m13, m.m14, m.m15},
                {tint.r / 255.0f, tint.g / 255.0f, tint.b / 255.0f, tint.a / 255.0f},
                {lodFade, static_cast<float>(lodLevel), 0.0f, 0.0f}};
    }
    [[nodiscard]] Matrix matrix() const noexcept {
        const float* v = model;
        return {v[0], v[4], v[8], v[12], v[1], v[5], v[9], v[13], v[2], v[6], v[10], v[14], v[3], v[7], v[11], v[15]};
    }
};
static_assert(sizeof(Instance) == 96);

/// Attribute locations the INSTANCED variants declare (layout(location = N)): past raylib's 0..9.
inline constexpr unsigned kInstanceModelLocation = 10, kInstanceTintLocation = 14, kInstanceDataLocation = 15;

/// One frame's instances for a pass (or several passes that draw the same ones): filled, uploaded
/// once, then drawn in ranges. One GPU buffer, re-specified per upload (the driver orphans the old
/// contents rather than waiting for draws still reading them), grown by doubling, never per draw
/// like raylib's DrawMeshInstanced.
class InstanceBuffer {
public:
    InstanceBuffer() = default;
    InstanceBuffer(const InstanceBuffer&) = delete;
    InstanceBuffer& operator=(const InstanceBuffer&) = delete;
    ~InstanceBuffer();

    void clear() noexcept { items_.clear(); }
    /// Index of the added instance (ranges are first + count).
    uint32_t add(const Instance& i) {
        items_.push_back(i);
        return static_cast<uint32_t>(items_.size() - 1);
    }
    [[nodiscard]] uint32_t size() const noexcept { return static_cast<uint32_t>(items_.size()); }
    [[nodiscard]] std::span<const Instance> items() const noexcept { return items_; }

    /// Sends the instances to the GPU. Call between filling and drawing.
    void upload();

    // Draws come in runs: one material bound once (program, its textures, the camera), then any number of
    // ranges of any meshes, each costing one draw call and nothing else (no uniforms, no texture binds).
    // `material`'s shader must be an INSTANCED variant. Uses the current rlgl view and projection.
    //
    //     buffer.beginRun(material);
    //     for (...) buffer.drawRange(mesh, first, count);
    //     buffer.endRun();
    void beginRun(const Material& material);
    void drawRange(const Mesh& mesh, uint32_t first, uint32_t count);
    void endRun();
    [[nodiscard]] bool inRun() const noexcept { return run_ != nullptr; }
    /// One range in a run of its own.
    void draw(const Mesh& mesh, const Material& material, uint32_t first, uint32_t count) {
        beginRun(material);
        drawRange(mesh, first, count);
        endRun();
    }

private:
    std::vector<Instance> items_;
    void pointAttributes(uint32_t first) const;
    void leaveVao();
    unsigned vbo_ = 0;
    size_t capacity_ = 0; // instances the buffer holds
    const Material* run_ = nullptr; // only while binding: callers may reuse the Material (MaterialLibrary::bind's scratch)
    uint32_t boundMaps_ = 0;        // texture units the run bound
    unsigned vao_ = 0;          // the run's bound mesh VAO
};

/// Draws one triangle that covers no pixels with `shader` and waits for the GPU: drivers finish compiling a
/// program at its first draw, so this makes that happen at a known moment (and in the caller's profiler zone).
void warmUp(const Shader& shader);

/// `#define <name>` right after the #version line of composed GLSL (or at the top without one).
[[nodiscard]] std::string withDefine(std::string code, std::string_view name);

} // namespace eng
