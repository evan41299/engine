// Vulkan half: raygpu (WGVK backend, GLSL 450 compiled through glslang), uniform blocks and storage buffers.
#include "bench.hpp"

#include <raygpu.h>

#include <string>

namespace gfxbench {
namespace {

// GL-style clip depth (-w..w) remapped to Vulkan/WebGPU's 0..w, so both backends share one matrix.
constexpr const char* kVsHead = R"(#version 450
layout(location = 0) in vec3 position;
layout(location = 2) in vec3 normal;
layout(location = 0) out vec3 vN;
layout(binding = 0) uniform VP { mat4 viewProj; };
)";
constexpr const char* kVsTail = R"(
void main() {
    vN = normal;
    gl_Position = viewProj * vec4(position + OFFSET, 1.0);
    gl_Position.z = 0.5 * (gl_Position.z + gl_Position.w);
})";

constexpr const char* kFsCube = R"(#version 450
layout(location = 0) in vec3 vN; layout(location = 0) out vec4 o;
void main() { o = vec4(vec3(0.3 + 0.7 * max(dot(normalize(vN), normalize(vec3(-0.3, 0.8, -0.55))), 0.0)), 1.0); })";

constexpr const char* kVsFill = R"(#version 450
layout(location = 0) out vec2 uv;
void main() { uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2); gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0); })";

std::string vsCube(const char* offsetDecl) { return std::string(kVsHead) + offsetDecl + kVsTail; }
const std::string kVsInst = vsCube("layout(binding = 1) readonly buffer O { vec4 offsets[]; };\n#define OFFSET offsets[gl_InstanceIndex].xyz");
const std::string kVsSep = vsCube("layout(binding = 1) uniform OF { vec4 offset; };\n#define OFFSET offset.xyz");
const std::string kFsFill =
    std::string("#version 450\nlayout(location = 0) in vec2 uv; layout(location = 0) out vec4 o;\n") + kFillBody + "void main() { o = shade(uv); }";

class Vk final : public Backend {
    Shader inst_{}, sep_{}, fill_{};
    VertexArray* vao_ = nullptr;
    VertexArray* vaoEmpty_ = nullptr;
    DescribedBuffer* ibo_ = nullptr;
    DescribedBuffer* offBuf_ = nullptr;
    std::vector<Vec4> off_;

    void cubes(Shader s) {
        BeginShaderMode(s);
        BindShaderVertexArray(s, vao_);
    }

public:
    const char* name() const override { return "vulkan"; }

    void open(int w, int h, std::span<const Vec4> off) override {
        InitWindow(w, h, "gfxbench vulkan"); // no FLAG_VSYNC_HINT: raygpu presents immediately
        off_.assign(off.begin(), off.end());
        inst_ = LoadShaderFromMemory(kVsInst.c_str(), kFsCube);
        sep_ = LoadShaderFromMemory(kVsSep.c_str(), kFsCube);
        fill_ = LoadShaderFromMemory(kVsFill, kFsFill.c_str());

        const Cube& c = cube();
        vao_ = LoadVertexArray();
        VertexAttribPointer(vao_, GenVertexBuffer(c.pos.data(), sizeof c.pos), 0, RGVertexFormat_Float32x3, 0, RGVertexStepMode_Vertex);
        EnableVertexAttribArray(vao_, 0);
        VertexAttribPointer(vao_, GenVertexBuffer(c.nrm.data(), sizeof c.nrm), 2, RGVertexFormat_Float32x3, 0, RGVertexStepMode_Vertex);
        EnableVertexAttribArray(vao_, 2);
        ibo_ = GenIndexBuffer(c.idx.data(), sizeof c.idx);
        vaoEmpty_ = LoadVertexArray();
        offBuf_ = GenStorageBuffer(off_.data(), off_.size() * sizeof(Vec4));
        SetShaderStorageBuffer(inst_, 1, offBuf_);
    }
    bool alive() override { return !WindowShouldClose(); }
    void title(const char* t) override { SetWindowTitle(t); }

    void begin(const Mat4& vp) override {
        BeginDrawing();
        ClearBackground(BLACK);
        SetShaderUniformBufferData(inst_, 0, vp.data(), sizeof vp);
        SetShaderUniformBufferData(sep_, 0, vp.data(), sizeof vp);
    }
    void instanced(int n) override {
        cubes(inst_);
        DrawArraysIndexedInstanced(RL_TRIANGLES, *ibo_, 36, uint32_t(n));
        EndShaderMode();
    }
    void separate(int n) override { // the straight port of today's renderer: a fresh uniform per draw
        cubes(sep_);
        for (int i = 0; i < n; ++i) {
            SetShaderUniformBufferData(sep_, 1, &off_[i], sizeof(Vec4));
            DrawArraysIndexed(RL_TRIANGLES, *ibo_, 36);
        }
        EndShaderMode();
    }
    bool hasPacked() const override { return true; }
    void packed(int n) override { // what a port should do: one buffer, each draw picks its slot
        cubes(inst_);
        DrawArraysIndexedInstanced(RL_TRIANGLES, *ibo_, 36, 1); // binds pipeline, group and indices
        for (int i = 1; i < n; ++i) RenderPassDrawIndexed(GetActiveRenderPass(), 36, 1, 0, 0, uint32_t(i));
        EndShaderMode();
    }
    void fill(int passes) override {
        DisableDepthTest();
        BeginShaderMode(fill_);
        BindShaderVertexArray(fill_, vaoEmpty_);
        for (int i = 0; i < passes; ++i) DrawArrays(RL_TRIANGLES, 3);
        EndShaderMode();
    }
    void end() override { EndDrawing(); }
    void shot(const char* path) override { TakeScreenshot(path); }
};

} // namespace

std::unique_ptr<Backend> makeBackend() { return std::make_unique<Vk>(); }

} // namespace gfxbench
