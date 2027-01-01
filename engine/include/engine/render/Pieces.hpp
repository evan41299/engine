#pragma once
// Pieces models (SubsystemDraw::pieces: a broken thing's pieces in one mesh, each vertex naming its piece): every
// pieces draw of a frame has its matrices in one float texture, uploaded once (PieceMatrices::upload) and read by the
// PIECES shader variants (include/instancing.glsl) in every pass: a draw just says where its matrices start.
#include <cstddef>
#include <span>
#include <vector>

#include <raylib.h>

#include "engine/scene/SceneSubsystem.hpp"

namespace eng {

class PieceMatrices {
public:
    static constexpr int kUnit = 19;   // the texture unit (layout(binding = 19) in include/instancing.glsl)
    static constexpr int kPerRow = 256; // matrices a texture row (4 texels each)
    ~PieceMatrices();
    void clear() noexcept { data_.clear(); }
    /// Its matrices for this frame: where they start (pass it to drawPieces).
    int add(std::span<const Matrix> pieces);
    /// After the frame's add()s, before its draws: into the texture (one upload).
    void upload();
    void bind() const;
    void release();

private:
    std::vector<float> data_; // 16 floats a matrix, column by column
    Texture2D texture_{};
};

/// Marks a base as a skinned mesh's palette (engine/anim): four weighted bones a vertex, every mesh sharing the matrices.
inline constexpr int kSkinnedBase = 1 << 30;

/// A pieces model's draw: each mesh with its matrices from `base` (kPiecesPerMesh a mesh; skinned: all from base).
/// PieceMatrices bound.
void drawPieces(const Model& m, const Material& material, const Matrix& transform, int base);

} // namespace eng
