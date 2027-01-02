#pragma once
// Occlusion culling: what's hidden behind other things isn't drawn. After each frame's scene is drawn, its depth is
// shrunk on the GPU to a small grid (each cell the farthest depth under it) and read back without waiting; a frame
// or two later (on GPUs with compute shaders the grid goes straight into a buffer mapped behind a fence: no pixel
// readback, which some drivers do synchronously, stalling the frame), every mesh's box is projected with the view that depth was drawn from, and one that's farther than
// the farthest depth everywhere it covers is hidden. Cheap (one small pass, a copy of ~150 KB, a few lookups a mesh),
// conservative (when unsure, drawn: no data yet, the box reaches behind the camera, the camera has jumped), and for
// everything that draws through SceneRenderer: entities, plugins' draws (Destruction's broken things), engine draws.
// Hidden meshes still cast shadows. The price: something uncovered quickly can appear a frame or two late.
#include <array>
#include <cstdint>
#include <vector>

#include <raylib.h>

#include "engine/gfx/Gfx.hpp"

namespace eng {

class MaterialLibrary;

class OcclusionCuller {
public:
    explicit OcclusionCuller(MaterialLibrary& materials) : materials_(materials) {}
    ~OcclusionCuller();
    OcclusionCuller(const OcclusionCuller&) = delete;
    OcclusionCuller& operator=(const OcclusionCuller&) = delete;

    /// After the scene is drawn: its depth texture (width x height), drawn with `viewProj` from `eye`. Starts the
    /// shrink and the readback (collected by a later update()).
    void capture(unsigned depthTexture, int width, int height, const Matrix& viewProj, Vector3 eye);
    /// Before culling: takes the newest finished readback (never waits). `eye`: this frame's camera.
    void update(Vector3 eye);
    /// Whether this world box is hidden behind what was drawn. False whenever it can't be sure.
    [[nodiscard]] bool hidden(Vector3 center, Vector3 extent) const;
    [[nodiscard]] bool ready() const noexcept { return ready_; }
    /// Drops what it knows (a camera cut, a new level): nothing is culled until the next readback.
    void reset() noexcept { ready_ = false; }
    void release();

    static constexpr int kWidth = 256;        // the grid's width (its height follows the view's shape)
    static constexpr float kMaxJump = 1.0f;   // m the camera may move from where the depth was seen, culling still

private:
    bool compile();
    bool shrinkOnCompute(unsigned depthTexture, int width, int height, int w, int h, gfx::Readback& into);
    struct Slot {
        gfx::Readback readback;
        Matrix viewProj{};
        Vector3 eye{};
        bool pending = false;
    };
    MaterialLibrary& materials_;
    Shader shader_{};
    unsigned compute_ = 0; // the compute version (caps().compute): into a buffer, no pixel readback
    int locComputeDepth_ = -1, locComputeSize_[4]{-1, -1, -1, -1}; // sourceW, sourceH, targetW, targetH
    bool tried_ = false;
    int locDepth_ = -1, locSource_ = -1, locTarget_ = -1;
    RenderTexture2D grid_{}; // R32F
    std::array<Slot, 3> slots_{};
    size_t next_ = 0;
    // The newest grid: its mips (each cell the farthest of the four under it) and the view it was drawn with.
    std::vector<std::vector<float>> mips_;
    std::vector<std::array<int, 2>> sizes_;
    Matrix viewProj_{};
    Vector3 eye_{};
    bool ready_ = false, jumped_ = false;
};

} // namespace eng
