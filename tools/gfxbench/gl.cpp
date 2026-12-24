// OpenGL half: raylib's window and rlgl, GLSL 330 with loose uniforms, as the engine renders today.
#include "bench.hpp"

#include <raylib.h>
#include <rlgl.h>

namespace gfxbench {
namespace {

constexpr const char* kVsInst = R"(#version 330
in vec3 vertexPosition; in vec3 vertexNormal;
layout(location = 6) in vec4 instanceOffset;
uniform mat4 viewProj; out vec3 vN;
void main() { vN = vertexNormal; gl_Position = viewProj * vec4(vertexPosition + instanceOffset.xyz, 1.0); })";

constexpr const char* kVsSep = R"(#version 330
in vec3 vertexPosition; in vec3 vertexNormal;
uniform mat4 viewProj; uniform vec4 offset; out vec3 vN;
void main() { vN = vertexNormal; gl_Position = viewProj * vec4(vertexPosition + offset.xyz, 1.0); })";

constexpr const char* kFsCube = R"(#version 330
in vec3 vN; out vec4 o;
void main() { o = vec4(vec3(0.3 + 0.7 * max(dot(normalize(vN), normalize(vec3(-0.3, 0.8, -0.55))), 0.0)), 1.0); })";

constexpr const char* kVsFill = R"(#version 330
out vec2 uv;
void main() { uv = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2); gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0); })";

class Gl final : public Backend {
    struct Prog { Shader sh{}; int vp = -1, off = -1; };
    Prog inst_, sep_, fill_;
    unsigned vaoInst_ = 0, vaoSep_ = 0, vaoEmpty_ = 0;
    std::vector<Vec4> off_;
    Mat4 vp_{};

    static unsigned cubeVao(const Cube& c) {
        static std::array<unsigned short, 36> idx16 = [&] {
            std::array<unsigned short, 36> r{};
            for (int i = 0; i < 36; ++i) r[i] = (unsigned short)c.idx[i];
            return r;
        }();
        const unsigned vao = rlLoadVertexArray();
        rlEnableVertexArray(vao);
        rlLoadVertexBuffer(c.pos.data(), sizeof c.pos, false);
        rlSetVertexAttribute(RL_DEFAULT_SHADER_ATTRIB_LOCATION_POSITION, 3, RL_FLOAT, false, 0, 0);
        rlEnableVertexAttribute(RL_DEFAULT_SHADER_ATTRIB_LOCATION_POSITION);
        rlLoadVertexBuffer(c.nrm.data(), sizeof c.nrm, false);
        rlSetVertexAttribute(RL_DEFAULT_SHADER_ATTRIB_LOCATION_NORMAL, 3, RL_FLOAT, false, 0, 0);
        rlEnableVertexAttribute(RL_DEFAULT_SHADER_ATTRIB_LOCATION_NORMAL);
        rlLoadVertexBufferElement(idx16.data(), sizeof idx16, false);
        return vao;
    }
    static Prog load(const char* vs, const char* fs) {
        Prog p{LoadShaderFromMemory(vs, fs)};
        p.vp = GetShaderLocation(p.sh, "viewProj");
        p.off = GetShaderLocation(p.sh, "offset");
        return p;
    }
    void use(const Prog& p, unsigned vao) {
        rlEnableShader(p.sh.id);
        if (p.vp >= 0) { // raylib's Matrix fields are declared row by row (m0, m4, m8, m12, ...)
            const auto& a = vp_;
            rlSetUniformMatrix(p.vp, Matrix{a[0], a[4], a[8], a[12], a[1], a[5], a[9], a[13],
                                            a[2], a[6], a[10], a[14], a[3], a[7], a[11], a[15]});
        }
        rlEnableVertexArray(vao);
    }

public:
    const char* name() const override { return "opengl"; }

    void open(int w, int h, std::span<const Vec4> off) override {
        SetTraceLogLevel(LOG_WARNING);
        SetConfigFlags(0); // no vsync: frame time is then max(CPU, GPU)
        InitWindow(w, h, "gfxbench opengl");
        SetTargetFPS(0);
        off_.assign(off.begin(), off.end());
        inst_ = load(kVsInst, kFsCube);
        sep_ = load(kVsSep, kFsCube);
        const std::string fs = std::string("#version 330\nin vec2 uv; out vec4 o;\n") + kFillBody + "void main() { o = shade(uv); }";
        fill_ = load(kVsFill, fs.c_str());

        vaoSep_ = cubeVao(cube());
        vaoInst_ = cubeVao(cube());
        rlLoadVertexBuffer(off_.data(), int(off_.size() * sizeof(Vec4)), false);
        rlSetVertexAttribute(6, 4, RL_FLOAT, false, 0, 0);
        rlEnableVertexAttribute(6);
        rlSetVertexAttributeDivisor(6, 1);
        vaoEmpty_ = rlLoadVertexArray();
        rlDisableVertexArray();
    }
    bool alive() override { return !WindowShouldClose(); }
    void title(const char* t) override { SetWindowTitle(t); }

    void begin(const Mat4& vp) override {
        vp_ = vp;
        BeginDrawing();
        ClearBackground(BLACK);
        rlDrawRenderBatchActive();
        rlEnableDepthTest();
    }
    void instanced(int n) override {
        use(inst_, vaoInst_);
        rlDrawVertexArrayElementsInstanced(0, 36, nullptr, n);
    }
    void separate(int n) override {
        use(sep_, vaoSep_);
        for (int i = 0; i < n; ++i) {
            rlSetUniform(sep_.off, &off_[i], RL_SHADER_UNIFORM_VEC4, 1);
            rlDrawVertexArrayElements(0, 36, nullptr);
        }
    }
    void fill(int passes) override {
        rlDisableDepthTest();
        use(fill_, vaoEmpty_);
        for (int i = 0; i < passes; ++i) rlDrawVertexArray(0, 3);
    }
    void end() override {
        rlDisableVertexArray();
        rlDisableShader();
        EndDrawing();
    }
    void shot(const char* path) override { TakeScreenshot(path); }
};

} // namespace

std::unique_ptr<Backend> makeBackend() { return std::make_unique<Gl>(); }

} // namespace gfxbench
