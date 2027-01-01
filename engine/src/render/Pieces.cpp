#include "engine/render/Pieces.hpp"

#include <algorithm>

#include "engine/gfx/Gfx.hpp"

namespace eng {

namespace {
constexpr int kLocPieceBase = 31; // RL_MAX_SHADER_LOCATIONS - 1 (raylib's own end at 28) // a free slot of the shader's locations: "pieceBase", looked up once
} // namespace

PieceMatrices::~PieceMatrices() { release(); }

void PieceMatrices::release() {
    if (texture_.id) UnloadTexture(texture_);
    texture_ = {};
}

int PieceMatrices::add(std::span<const Matrix> pieces) {
    const int base = static_cast<int>(data_.size() / 16);
    data_.reserve(data_.size() + pieces.size() * 16);
    for (const Matrix& m : pieces) // columns (GLSL's mat4(c0, c1, c2, c3))
        data_.insert(data_.end(), {m.m0, m.m1, m.m2, m.m3, m.m4, m.m5, m.m6, m.m7, m.m8, m.m9, m.m10, m.m11, m.m12, m.m13, m.m14, m.m15});
    return base;
}

void PieceMatrices::upload() {
    const int count = static_cast<int>(data_.size() / 16);
    if (count == 0) return;
    const int rows = (count + kPerRow - 1) / kPerRow;
    if (texture_.height < rows) { // grows in powers of two
        int height = std::max(texture_.height, 4);
        while (height < rows) height *= 2;
        release();
        std::vector<float> zero(static_cast<size_t>(kPerRow) * 16 * static_cast<size_t>(height), 0.0f);
        texture_ = LoadTextureFromImage(Image{zero.data(), kPerRow * 4, height, 1, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32});
        SetTextureFilter(texture_, TEXTURE_FILTER_POINT);
    }
    data_.resize(static_cast<size_t>(rows) * kPerRow * 16, 0.0f); // whole rows
    UpdateTextureRec(texture_, {0, 0, static_cast<float>(kPerRow * 4), static_cast<float>(rows)}, data_.data());
}

void PieceMatrices::bind() const {
    if (texture_.id) gfx::bindTexture(kUnit, texture_.id);
}

void drawPieces(const Model& m, const Material& material, const Matrix& transform, int base) {
    int& loc = material.shader.locs[kLocPieceBase];
    if (loc == -1) loc = GetShaderLocation(material.shader, "pieceBase");
    for (int i = 0; i < m.meshCount; ++i) {
        const int first = base & kSkinnedBase ? base : base + i * kPiecesPerMesh;
        gfx::setUniform(material.shader, loc, &first, gfx::Uniform::Int);
        gfx::drawMesh(m.meshes[i], material, transform);
    }
}

} // namespace eng
