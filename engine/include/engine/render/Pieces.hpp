#pragma once
// Drawing a pieces model (SubsystemDraw::pieces): each mesh with its slice of the piece matrices, which raylib uploads
// to the PIECES variants' boneMatrices with the draw.
#include <algorithm>
#include <span>

#include <raylib.h>

#include "engine/gfx/Gfx.hpp"
#include "engine/scene/SceneSubsystem.hpp"

namespace eng {

inline void drawPieces(const Model& m, const Material& material, const Matrix& transform, std::span<const Matrix> pieces) {
    for (int i = 0; i < m.meshCount; ++i) {
        const size_t first = static_cast<size_t>(i) * kPiecesPerMesh;
        if (first >= pieces.size()) break;
        Mesh mesh = m.meshes[i]; // a shallow copy: only its matrices differ
        mesh.boneMatrices = const_cast<Matrix*>(pieces.data() + first); // raylib only reads them
        mesh.boneCount = static_cast<int>(std::min<size_t>(kPiecesPerMesh, pieces.size() - first));
        gfx::drawMesh(mesh, material, transform);
    }
}

} // namespace eng
