#include "engine/render/Instancing.hpp"
#include "engine/gfx/Gfx.hpp"

#include <bit>
#include <cstddef>

#include <raymath.h>

namespace eng {

namespace {

constexpr int kMaxMaps = 12; // raylib MAX_MATERIAL_MAPS
constexpr int kCubemapSlots[] = {MATERIAL_MAP_IRRADIANCE, MATERIAL_MAP_PREFILTER, MATERIAL_MAP_CUBEMAP};

bool cubemapSlot(int i) { return i == kCubemapSlots[0] || i == kCubemapSlots[1] || i == kCubemapSlots[2]; }

} // namespace

void warmUp(const Shader& shader) {
    gfx::flush();
    gfx::setBatchProgram(shader);
    gfx::beginTriangles(); // three times the same point: a draw call that covers no pixels
    for (int i = 0; i < 3; ++i) gfx::vertex(0.0f, 0.0f, 0.0f);
    gfx::end();
    gfx::flush();
    gfx::resetBatchProgram();
    gfx::finish(); // the compile happens now, here
}

std::string withDefine(std::string code, std::string_view name) {
    size_t at = 0;
    if (code.starts_with("#version")) at = code.find('\n') == std::string::npos ? code.size() : code.find('\n') + 1;
    code.insert(at, "#define " + std::string(name) + "\n");
    return code;
}

InstanceBuffer::~InstanceBuffer() {
    if (vbo_) gfx::destroyBuffer(vbo_);
}

void InstanceBuffer::upload() {
    if (items_.empty()) return;
    const size_t bytes = items_.size() * sizeof(Instance);
    if (items_.size() > capacity_) {
        if (vbo_) gfx::destroyBuffer(vbo_);
        capacity_ = std::bit_ceil(items_.size());
        vbo_ = gfx::createVertexBuffer(nullptr, capacity_ * sizeof(Instance), true);
    }
    if (!gfx::respecifyVertexBuffer(vbo_, items_.data(), bytes)) gfx::updateVertexBuffer(vbo_, items_.data(), bytes);
}

void InstanceBuffer::draw(const Mesh& mesh, const Material& material, uint32_t first, uint32_t count) const {
    if (!count || !vbo_ || !mesh.vaoId) return;
    const Shader& sh = material.shader;
    gfx::useProgram(sh.id);

    // What DrawMesh sets, with the model matrix moved into the instances.
    const Matrix view = gfx::viewMatrix(), proj = gfx::projectionMatrix();
    const Matrix viewProj = MatrixMultiply(MatrixMultiply(gfx::transformMatrix(), view), proj);
    const auto setMatrix = [&](int loc, const Matrix& m) {
        if (sh.locs[loc] != -1) gfx::setUniform(sh.locs[loc], m);
    };
    setMatrix(SHADER_LOC_MATRIX_MVP, viewProj);
    setMatrix(SHADER_LOC_MATRIX_VIEW, view);
    setMatrix(SHADER_LOC_MATRIX_PROJECTION, proj);
    setMatrix(SHADER_LOC_MATRIX_MODEL, MatrixIdentity());
    setMatrix(SHADER_LOC_MATRIX_NORMAL, MatrixIdentity());
    for (int i = 0; i < kMaxMaps; ++i) {
        if (!material.maps[i].texture.id) continue;
        gfx::bindTexture(i, material.maps[i].texture.id, cubemapSlot(i));
        if (sh.locs[SHADER_LOC_MAP_DIFFUSE + i] != -1) gfx::setUniform(sh.locs[SHADER_LOC_MAP_DIFFUSE + i], &i, gfx::Uniform::Int, 1);
    }

    gfx::bindVertexArray(mesh.vaoId);
    gfx::bindVertexBuffer(vbo_);
    const auto attribute = [&](unsigned loc, size_t offset) {
        gfx::vertexAttribute(loc, 4, sizeof(Instance), first * sizeof(Instance) + offset, 1);
    };
    for (unsigned c = 0; c < 4; ++c) attribute(kInstanceModelLocation + c, c * sizeof(Vector4));
    attribute(kInstanceTintLocation, offsetof(Instance, tint));
    attribute(kInstanceDataLocation, offsetof(Instance, data));
    if (mesh.indices) gfx::drawIndexed16(mesh.triangleCount * 3, static_cast<int>(count));
    else gfx::drawArrays(0, mesh.vertexCount, static_cast<int>(count));
    // Off again: the mesh's VAO is shared with ordinary draws, whose shaders may use these locations.
    for (unsigned loc = kInstanceModelLocation; loc <= kInstanceDataLocation; ++loc) gfx::disableVertexAttribute(loc);
    gfx::bindVertexBuffer(0);
    gfx::bindVertexArray(0);

    for (int i = 0; i < kMaxMaps; ++i) {
        if (!material.maps[i].texture.id) continue;
        gfx::unbindTexture(i, cubemapSlot(i));
    }
    gfx::useProgram(0);
}

} // namespace eng
