#include "engine/render/Instancing.hpp"

#include <bit>
#include <cstddef>

#include <raymath.h>
#include <rlgl.h>

#include "engine/render/GlExt.hpp"
#include "engine/render/GpuTimers.hpp"

namespace eng {

namespace {

constexpr int kMaxMaps = 12; // raylib MAX_MATERIAL_MAPS
constexpr int kCubemapSlots[] = {MATERIAL_MAP_IRRADIANCE, MATERIAL_MAP_PREFILTER, MATERIAL_MAP_CUBEMAP};

bool cubemapSlot(int i) { return i == kCubemapSlots[0] || i == kCubemapSlots[1] || i == kCubemapSlots[2]; }

/// glBufferData: new storage for the whole buffer (orphaning what draws in flight still read).
bool respecify(unsigned vbo, const void* data, size_t bytes) {
    using BufferData = void (*)(unsigned target, std::ptrdiff_t size, const void* data, unsigned usage);
    static const auto bufferData = reinterpret_cast<BufferData>(rlGetVersion() >= RL_OPENGL_33 ? gl::proc("glBufferData") : nullptr);
    if (!bufferData) return false;
    constexpr unsigned kArrayBuffer = 0x8892, kStreamDraw = 0x88E0;
    rlEnableVertexBuffer(vbo);
    bufferData(kArrayBuffer, static_cast<std::ptrdiff_t>(bytes), data, kStreamDraw);
    rlDisableVertexBuffer();
    return true;
}

} // namespace

void warmUp(const Shader& shader) {
    rlDrawRenderBatchActive();
    rlSetShader(shader.id, shader.locs);
    rlBegin(RL_TRIANGLES); // three times the same point: a draw call that covers no pixels
    for (int i = 0; i < 3; ++i) rlVertex3f(0.0f, 0.0f, 0.0f);
    rlEnd();
    rlDrawRenderBatchActive();
    rlSetShader(rlGetShaderIdDefault(), rlGetShaderLocsDefault());
    glFinishAll(); // the compile happens now, here
}

std::string withDefine(std::string code, std::string_view name) {
    size_t at = 0;
    if (code.starts_with("#version")) at = code.find('\n') == std::string::npos ? code.size() : code.find('\n') + 1;
    code.insert(at, "#define " + std::string(name) + "\n");
    return code;
}

InstanceBuffer::~InstanceBuffer() {
    if (vbo_) rlUnloadVertexBuffer(vbo_);
}

void InstanceBuffer::upload() {
    if (items_.empty()) return;
    const size_t bytes = items_.size() * sizeof(Instance);
    if (items_.size() > capacity_) {
        if (vbo_) rlUnloadVertexBuffer(vbo_);
        capacity_ = std::bit_ceil(items_.size());
        vbo_ = rlLoadVertexBuffer(nullptr, static_cast<int>(capacity_ * sizeof(Instance)), true);
    }
    if (!respecify(vbo_, items_.data(), bytes)) rlUpdateVertexBuffer(vbo_, items_.data(), static_cast<int>(bytes), 0);
}

void InstanceBuffer::draw(const Mesh& mesh, const Material& material, uint32_t first, uint32_t count) const {
    if (!count || !vbo_ || !mesh.vaoId) return;
    const Shader& sh = material.shader;
    rlEnableShader(sh.id);

    // What DrawMesh sets, with the model matrix moved into the instances.
    const Matrix view = rlGetMatrixModelview(), proj = rlGetMatrixProjection();
    const Matrix viewProj = MatrixMultiply(MatrixMultiply(rlGetMatrixTransform(), view), proj);
    const auto setMatrix = [&](int loc, const Matrix& m) {
        if (sh.locs[loc] != -1) rlSetUniformMatrix(sh.locs[loc], m);
    };
    setMatrix(SHADER_LOC_MATRIX_MVP, viewProj);
    setMatrix(SHADER_LOC_MATRIX_VIEW, view);
    setMatrix(SHADER_LOC_MATRIX_PROJECTION, proj);
    setMatrix(SHADER_LOC_MATRIX_MODEL, MatrixIdentity());
    setMatrix(SHADER_LOC_MATRIX_NORMAL, MatrixIdentity());
    for (int i = 0; i < kMaxMaps; ++i) {
        if (!material.maps[i].texture.id) continue;
        rlActiveTextureSlot(i);
        if (cubemapSlot(i)) rlEnableTextureCubemap(material.maps[i].texture.id);
        else rlEnableTexture(material.maps[i].texture.id);
        if (sh.locs[SHADER_LOC_MAP_DIFFUSE + i] != -1) rlSetUniform(sh.locs[SHADER_LOC_MAP_DIFFUSE + i], &i, SHADER_UNIFORM_INT, 1);
    }

    rlEnableVertexArray(mesh.vaoId);
    rlEnableVertexBuffer(vbo_);
    const auto attribute = [&](unsigned loc, int offset) {
        rlSetVertexAttribute(loc, 4, RL_FLOAT, false, sizeof(Instance), static_cast<int>(first * sizeof(Instance)) + offset);
        rlSetVertexAttributeDivisor(loc, 1);
        rlEnableVertexAttribute(loc);
    };
    for (unsigned c = 0; c < 4; ++c) attribute(kInstanceModelLocation + c, static_cast<int>(c * sizeof(Vector4)));
    attribute(kInstanceTintLocation, offsetof(Instance, tint));
    attribute(kInstanceDataLocation, offsetof(Instance, data));
    if (mesh.indices) rlDrawVertexArrayElementsInstanced(0, mesh.triangleCount * 3, nullptr, static_cast<int>(count));
    else rlDrawVertexArrayInstanced(0, mesh.vertexCount, static_cast<int>(count));
    // Off again: the mesh's VAO is shared with ordinary draws, whose shaders may use these locations.
    for (unsigned loc = kInstanceModelLocation; loc <= kInstanceDataLocation; ++loc) rlDisableVertexAttribute(loc);
    rlDisableVertexBuffer();
    rlDisableVertexArray();

    for (int i = 0; i < kMaxMaps; ++i) {
        if (!material.maps[i].texture.id) continue;
        rlActiveTextureSlot(i);
        if (cubemapSlot(i)) rlDisableTextureCubemap();
        else rlDisableTexture();
    }
    rlActiveTextureSlot(0);
    rlDisableShader();
}

} // namespace eng
