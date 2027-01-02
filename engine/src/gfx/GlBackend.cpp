// eng::gfx on OpenGL 3.3 / GLES 3 through raylib's rlgl, plus the few GL entry points rlgl doesn't wrap
// (looked up through GLFW, which raylib's desktop build contains).
#include "engine/gfx/Gfx.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <iterator>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include <string>

#include <raymath.h>
#include <rlgl.h>

#if defined(_WIN32)
extern "C" void* glfwGetProcAddress(const char* name); // raylib's Windows build always has GLFW inside
#define ENG_HAVE_GLFW true
#elif defined(__GNUC__) && !defined(__EMSCRIPTEN__)
extern "C" __attribute__((weak)) void* glfwGetProcAddress(const char* name); // weak: headless builds have no GLFW
#define ENG_HAVE_GLFW (glfwGetProcAddress != nullptr)
#else
#define ENG_HAVE_GLFW false
#endif

namespace eng::gfx {

namespace {

constexpr unsigned kArrayBuffer = 0x8892, kStreamDraw = 0x88E0, kTexture2D = 0x0DE1;

template <class F> F fn(const char* name) { return reinterpret_cast<F>(glProc(name)); }
bool desktop() { return rlGetVersion() >= RL_OPENGL_33 && rlGetVersion() <= RL_OPENGL_43; }

} // namespace

void* glProc(const char* name) {
#if defined(_WIN32) || (defined(__GNUC__) && !defined(__EMSCRIPTEN__))
    if (ENG_HAVE_GLFW) return glfwGetProcAddress(name);
#endif
    (void)name;
    return nullptr;
}

const Caps& caps() {
    static const Caps c = [] {
        Caps r;
        r.desktopGL = desktop();
        int major = 0, minor = 0;
        if (const auto getInteger = fn<void (*)(unsigned, int*)>("glGetIntegerv"); getInteger && r.desktopGL) {
            getInteger(0x821B, &major); // GL_MAJOR_VERSION
            getInteger(0x821C, &minor);
        }
        const int v = major * 10 + minor;
        if (const auto getInteger = fn<void (*)(unsigned, int*)>("glGetIntegerv")) {
            getInteger(0x8872 /* GL_MAX_TEXTURE_IMAGE_UNITS */, &r.textureUnits);
            getInteger(0x8B4D /* GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS */, &r.boundUnits);
        }
        r.uniformBuffers = rlGetVersion() >= RL_OPENGL_33; // GL 3.3 and GLES 3 both have them
        r.baseInstance = v >= 42 && glProc("glDrawElementsInstancedBaseInstance") && glProc("glDrawArraysInstancedBaseInstance") && !std::getenv("ENGINE_NO_BASE_INSTANCE");
        r.compute = v >= 43 && glProc("glDispatchCompute");
        TraceLog(LOG_INFO, "GFX: GL %d.%d: base instance %s, uniform buffers %s, compute %s, %d samplers a shader of %d texture units", major, minor,
                 r.baseInstance ? "yes" : "no", r.uniformBuffers ? "yes" : "no", r.compute ? "yes" : "no", r.textureUnits, r.boundUnits);
        return r;
    }();
    return c;
}

// ---- frame state ----
void flush() { rlDrawRenderBatchActive(); }
void setBlending(bool on) { on ? rlEnableColorBlend() : rlDisableColorBlend(); }
void setBlend(Blend mode) {
    if (mode == Blend::Transmit) { // colour: src + dst * src.a; the target's own alpha left as it was
        rlSetBlendFactorsSeparate(1 /* GL_ONE */, 0x0302 /* GL_SRC_ALPHA */, 0 /* GL_ZERO */, 1 /* GL_ONE */, 0x8006 /* GL_FUNC_ADD */,
                                  0x8006);
        return rlSetBlendMode(RL_BLEND_CUSTOM_SEPARATE);
    }
    if (mode == Blend::Min || mode == Blend::Sum) {
        rlSetBlendFactors(1 /* GL_ONE */, 1 /* GL_ONE */, mode == Blend::Min ? 0x8007 /* GL_MIN */ : 0x8006 /* GL_FUNC_ADD */);
        return rlSetBlendMode(RL_BLEND_CUSTOM);
    }
    rlSetBlendMode(static_cast<int>(mode)); // the others: same order as rlBlendMode
}
void setDepthTest(bool on) { on ? rlEnableDepthTest() : rlDisableDepthTest(); }
void setDepthWrite(bool on) { on ? rlEnableDepthMask() : rlDisableDepthMask(); }
void setCulling(bool backFaces) { backFaces ? rlEnableBackfaceCulling() : rlDisableBackfaceCulling(); }
void setColorWrite(bool r, bool g, bool b, bool a) { rlColorMask(r, g, b, a); }
namespace {
float gNear = kDefaultNear, gFar = kDefaultFar;
}
void setClipPlanes(float nearPlane, float farPlane) {
    gNear = std::clamp(nearPlane, 0.001f, 100.0f), gFar = std::clamp(farPlane, gNear * 2.0f, 1.0e6f);
    rlSetClipPlanes(gNear, gFar);
}
float clipNear() noexcept { return gNear; }
float clipFar() noexcept { return gFar; }
void fillAlpha() {
    static const auto clearColor = fn<void (*)(float, float, float, float)>("glClearColor");
    static const auto clear = fn<void (*)(unsigned)>("glClear");
    if (!clearColor || !clear) return;
    rlDrawRenderBatchActive();
    rlColorMask(false, false, false, true);
    clearColor(0.0f, 0.0f, 0.0f, 1.0f);
    clear(0x4000 /* GL_COLOR_BUFFER_BIT: colour only, the depth stays */);
    rlColorMask(true, true, true, true);
}
void setWireframe(bool on) { on ? rlEnableWireMode() : rlDisableWireMode(); }
void setScissor(bool on, int x, int y, int w, int h) {
    if (!on) return rlDisableScissorTest();
    rlEnableScissorTest();
    rlScissor(x, y, w, h);
}
void scissorRect(int x, int y, int w, int h) { rlScissor(x, y, w, h); }
void viewport(int x, int y, int w, int h) { rlViewport(x, y, w, h); }
void clearColorAndDepth() { rlClearScreenBuffers(); }
void clearFloat(float value) {
    static const auto clearColor = fn<void (*)(float, float, float, float)>("glClearColor");
    static const auto clear = fn<void (*)(unsigned)>("glClear");
    if (!clearColor || !clear) return;
    clearColor(value, 0.0f, 0.0f, 0.0f);
    clear(0x00004000 | 0x00000100); // GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT
    clearColor(0.0f, 0.0f, 0.0f, 0.0f);
}

// ---- matrices ----
Matrix viewMatrix() { return rlGetMatrixModelview(); }
Matrix projectionMatrix() { return rlGetMatrixProjection(); }
Matrix transformMatrix() { return rlGetMatrixTransform(); }
void setViewMatrix(const Matrix& m) { rlSetMatrixModelview(m); }
void setProjectionMatrix(const Matrix& m) { rlSetMatrixProjection(m); }
void pushMatrix() { rlPushMatrix(); }
void popMatrix() { rlPopMatrix(); }
void translate(float x, float y, float z) { rlTranslatef(x, y, z); }
void rotate(float degrees, float x, float y, float z) { rlRotatef(degrees, x, y, z); }
void multiply(const Matrix& m) { rlMultMatrixf(MatrixToFloatV(m).v); }

// ---- immediate mode ----
void beginTriangles() { rlBegin(RL_TRIANGLES); }
void vertex(float x, float y, float z) { rlVertex3f(x, y, z); }
void end() { rlEnd(); }

// ---- buffers and vertex arrays ----
unsigned createVertexBuffer(const void* data, size_t bytes, bool dynamic) { return rlLoadVertexBuffer(data, static_cast<int>(bytes), dynamic); }
unsigned createIndexBuffer(const void* data, size_t bytes, bool dynamic) { return rlLoadVertexBufferElement(data, static_cast<int>(bytes), dynamic); }
void updateVertexBuffer(unsigned buffer, const void* data, size_t bytes, size_t offset) {
    rlUpdateVertexBuffer(buffer, data, static_cast<int>(bytes), static_cast<int>(offset));
}
void updateIndexBuffer(unsigned buffer, const void* data, size_t bytes, size_t offset) {
    rlUpdateVertexBufferElements(buffer, data, static_cast<int>(bytes), static_cast<int>(offset));
}
bool respecifyVertexBuffer(unsigned buffer, const void* data, size_t bytes) {
    using BufferData = void (*)(unsigned target, std::ptrdiff_t size, const void* data, unsigned usage);
    static const auto bufferData = desktop() ? fn<BufferData>("glBufferData") : nullptr;
    if (!bufferData) return false;
    rlEnableVertexBuffer(buffer);
    bufferData(kArrayBuffer, static_cast<std::ptrdiff_t>(bytes), data, kStreamDraw);
    rlDisableVertexBuffer();
    return true;
}
void destroyBuffer(unsigned buffer) { rlUnloadVertexBuffer(buffer); }
namespace {
constexpr unsigned kUniformBuffer = 0x8A11, kDynamicDraw = 0x88E8;
void uboData(unsigned buffer, const void* data, size_t bytes) {
    static const auto bindBuffer = fn<void (*)(unsigned, unsigned)>("glBindBuffer");
    static const auto bufferData = fn<void (*)(unsigned, std::ptrdiff_t, const void*, unsigned)>("glBufferData");
    if (!bindBuffer || !bufferData) return;
    bindBuffer(kUniformBuffer, buffer);
    bufferData(kUniformBuffer, static_cast<std::ptrdiff_t>(bytes), data, kDynamicDraw);
    bindBuffer(kUniformBuffer, 0);
}
} // namespace
// ---- compute ----
unsigned loadComputeProgram(const char* source) {
    static const auto createShader = fn<unsigned (*)(unsigned)>("glCreateShader");
    static const auto shaderSource = fn<void (*)(unsigned, int, const char* const*, const int*)>("glShaderSource");
    static const auto compile = fn<void (*)(unsigned)>("glCompileShader");
    static const auto getShaderiv = fn<void (*)(unsigned, unsigned, int*)>("glGetShaderiv");
    static const auto shaderLog = fn<void (*)(unsigned, int, int*, char*)>("glGetShaderInfoLog");
    static const auto createProgram = fn<unsigned (*)()>("glCreateProgram");
    static const auto attach = fn<void (*)(unsigned, unsigned)>("glAttachShader");
    static const auto link = fn<void (*)(unsigned)>("glLinkProgram");
    static const auto getProgramiv = fn<void (*)(unsigned, unsigned, int*)>("glGetProgramiv");
    static const auto programLog = fn<void (*)(unsigned, int, int*, char*)>("glGetProgramInfoLog");
    static const auto deleteShader = fn<void (*)(unsigned)>("glDeleteShader");
    static const auto deleteProgram = fn<void (*)(unsigned)>("glDeleteProgram");
    if (!caps().compute || !createShader || !createProgram || !source) return 0;
    const unsigned sh = createShader(0x91B9 /* GL_COMPUTE_SHADER */);
    shaderSource(sh, 1, &source, nullptr);
    compile(sh);
    int ok = 0;
    char log[2048] = {};
    getShaderiv(sh, 0x8B81 /* GL_COMPILE_STATUS */, &ok);
    if (!ok) {
        shaderLog(sh, sizeof(log), nullptr, log);
        TraceLog(LOG_WARNING, "GFX: compute shader didn't compile:\n%s", log);
        deleteShader(sh);
        return 0;
    }
    const unsigned program = createProgram();
    attach(program, sh);
    link(program);
    deleteShader(sh);
    getProgramiv(program, 0x8B82 /* GL_LINK_STATUS */, &ok);
    if (!ok) {
        programLog(program, sizeof(log), nullptr, log);
        TraceLog(LOG_WARNING, "GFX: compute program didn't link:\n%s", log);
        deleteProgram(program);
        return 0;
    }
    return program;
}
void unloadComputeProgram(unsigned program) {
    static const auto deleteProgram = fn<void (*)(unsigned)>("glDeleteProgram");
    if (program && deleteProgram) deleteProgram(program);
}
unsigned createStorageBuffer(const void* data, size_t bytes) {
    static const auto genBuffers = fn<void (*)(int, unsigned*)>("glGenBuffers");
    static const auto bindBuffer = fn<void (*)(unsigned, unsigned)>("glBindBuffer");
    static const auto bufferData = fn<void (*)(unsigned, std::ptrdiff_t, const void*, unsigned)>("glBufferData");
    if (!genBuffers || !bindBuffer || !bufferData) return 0;
    unsigned id = 0;
    genBuffers(1, &id);
    bindBuffer(0x90D2 /* GL_SHADER_STORAGE_BUFFER */, id);
    bufferData(0x90D2, static_cast<std::ptrdiff_t>(std::max<size_t>(bytes, 4)), data, 0x88E4 /* GL_STATIC_DRAW */);
    bindBuffer(0x90D2, 0);
    return id;
}
void bindStorageBuffer(int binding, unsigned buffer) {
    static const auto bindBase = fn<void (*)(unsigned, unsigned, unsigned)>("glBindBufferBase");
    if (bindBase) bindBase(0x90D2 /* GL_SHADER_STORAGE_BUFFER */, static_cast<unsigned>(binding), buffer);
}
void readStorageBuffer(unsigned buffer, void* out, size_t bytes, size_t offset) {
    static const auto bindBuffer = fn<void (*)(unsigned, unsigned)>("glBindBuffer");
    static const auto mapRange = fn<void* (*)(unsigned, std::ptrdiff_t, std::ptrdiff_t, unsigned)>("glMapBufferRange");
    static const auto unmap = fn<unsigned char (*)(unsigned)>("glUnmapBuffer");
    if (!bindBuffer || !mapRange || !unmap || bytes == 0) return;
    bindBuffer(0x90D2, buffer);
    if (const void* p = mapRange(0x90D2, static_cast<std::ptrdiff_t>(offset), static_cast<std::ptrdiff_t>(bytes), 0x0001 /* GL_MAP_READ_BIT */)) {
        std::memcpy(out, p, bytes);
        unmap(0x90D2);
    }
    bindBuffer(0x90D2, 0);
}
unsigned addNormalStream(Mesh& mesh) {
    if (!mesh.vaoId || !mesh.vboId) return 0;
    rlEnableVertexArray(mesh.vaoId);
    const unsigned id = rlLoadVertexBuffer(nullptr, mesh.vertexCount * 3 * static_cast<int>(sizeof(float)), false);
    rlSetVertexAttribute(RL_DEFAULT_SHADER_ATTRIB_LOCATION_NORMAL, 3, RL_FLOAT, false, 0, 0);
    rlEnableVertexAttribute(RL_DEFAULT_SHADER_ATTRIB_LOCATION_NORMAL);
    rlDisableVertexArray();
    return mesh.vboId[RL_DEFAULT_SHADER_ATTRIB_LOCATION_NORMAL] = id;
}
unsigned addColorStream(Mesh& mesh) {
    if (!mesh.vaoId || !mesh.vboId) return 0;
    rlEnableVertexArray(mesh.vaoId);
    const unsigned id = rlLoadVertexBuffer(nullptr, mesh.vertexCount * 4, false);
    rlSetVertexAttribute(RL_DEFAULT_SHADER_ATTRIB_LOCATION_COLOR, 4, RL_UNSIGNED_BYTE, true, 0, 0);
    rlEnableVertexAttribute(RL_DEFAULT_SHADER_ATTRIB_LOCATION_COLOR);
    rlDisableVertexArray();
    return mesh.vboId[RL_DEFAULT_SHADER_ATTRIB_LOCATION_COLOR] = id;
}
void dispatchCompute(unsigned x, unsigned y, unsigned z) {
    static const auto dispatch = fn<void (*)(unsigned, unsigned, unsigned)>("glDispatchCompute");
    if (dispatch) dispatch(x, y, z);
}
void memoryBarrier(Barrier what) {
    static const auto barrier = fn<void (*)(unsigned)>("glMemoryBarrier");
    if (barrier) barrier(static_cast<unsigned>(what));
}
void setUniformInt(unsigned program, int location, int value) {
    static const auto set = fn<void (*)(unsigned, int, int)>("glProgramUniform1i");
    if (set && location >= 0) set(program, location, value);
}
void setUniformFloat(unsigned program, int location, float value) {
    static const auto set = fn<void (*)(unsigned, int, float)>("glProgramUniform1f");
    if (set && location >= 0) set(program, location, value);
}

unsigned createUniformBuffer(size_t bytes) {
    static const auto genBuffers = fn<void (*)(int, unsigned*)>("glGenBuffers");
    unsigned id = 0;
    if (genBuffers) genBuffers(1, &id);
    if (id) uboData(id, nullptr, bytes);
    return id;
}
void updateUniformBuffer(unsigned buffer, const void* data, size_t bytes) { uboData(buffer, data, bytes); }
void bindUniformBuffer(int slot, unsigned buffer) {
    static const auto bindBase = fn<void (*)(unsigned, unsigned, unsigned)>("glBindBufferBase");
    if (bindBase) bindBase(kUniformBuffer, static_cast<unsigned>(slot), buffer);
}
void bindVertexBuffer(unsigned buffer) { buffer ? rlEnableVertexBuffer(buffer) : rlDisableVertexBuffer(); }
void bindIndexBuffer(unsigned buffer) { buffer ? rlEnableVertexBufferElement(buffer) : rlDisableVertexBufferElement(); }

unsigned createVertexArray() { return rlLoadVertexArray(); }
void destroyVertexArray(unsigned vao) { rlUnloadVertexArray(vao); }
void bindVertexArray(unsigned vao) {
    if (vao) rlEnableVertexArray(vao);
    else rlDisableVertexArray();
}
void vertexAttribute(unsigned location, int components, size_t stride, size_t offset, unsigned divisor, Attrib type) {
    const bool bytes = type == Attrib::UNorm8;
    rlSetVertexAttribute(location, components, bytes ? RL_UNSIGNED_BYTE : RL_FLOAT, bytes, static_cast<int>(stride), static_cast<int>(offset));
    rlSetVertexAttributeDivisor(location, static_cast<int>(divisor));
    rlEnableVertexAttribute(location);
}
void disableVertexAttribute(unsigned location) { rlDisableVertexAttribute(location); }

// ---- draws ----
void drawArrays(int first, int count, int instances, unsigned baseInstance) {
    if (baseInstance) {
        static const auto draw = fn<void (*)(unsigned, int, int, int, unsigned)>("glDrawArraysInstancedBaseInstance");
        return draw(0x0004 /* GL_TRIANGLES */, first, count, instances, baseInstance);
    }
    if (instances == 1) rlDrawVertexArray(first, count);
    else rlDrawVertexArrayInstanced(first, count, instances);
}
void drawIndexed16(int count, int instances, int firstIndex, unsigned baseInstance) {
    if (baseInstance) {
        static const auto draw = fn<void (*)(unsigned, int, unsigned, const void*, int, unsigned)>("glDrawElementsInstancedBaseInstance");
        return draw(0x0004 /* GL_TRIANGLES */, count, 0x1403 /* GL_UNSIGNED_SHORT */,
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(firstIndex) * 2), instances, baseInstance);
    }
    if (instances == 1) rlDrawVertexArrayElements(firstIndex, count, nullptr);
    else rlDrawVertexArrayElementsInstanced(firstIndex, count, nullptr, instances);
}

// ---- meshes ----
void uploadMesh(Mesh& mesh, bool dynamic) { UploadMesh(&mesh, dynamic); }
void drawMesh(const Mesh& mesh, const Material& material, const Matrix& transform) { DrawMesh(mesh, material, transform); }

// ---- programs and uniforms ----
namespace {
constexpr int kUniformType[] = {RL_SHADER_UNIFORM_FLOAT, RL_SHADER_UNIFORM_VEC2,  RL_SHADER_UNIFORM_VEC3,  RL_SHADER_UNIFORM_VEC4,
                                RL_SHADER_UNIFORM_INT,   RL_SHADER_UNIFORM_IVEC2, RL_SHADER_UNIFORM_IVEC3, RL_SHADER_UNIFORM_IVEC4,
                                RL_SHADER_UNIFORM_SAMPLER2D};
int rlType(Uniform t) { return kUniformType[static_cast<int>(t)]; }
} // namespace

namespace {

std::filesystem::path programCache;
ProgramCacheStats cacheStats;
constexpr uint32_t kProgramCacheFormat = 1;

/// raylib's default locations (its default names: LoadShaderFromMemory's) for a program it didn't link itself (a cached binary).
Shader withLocations(unsigned id) {
    Shader s{id, static_cast<int*>(MemAlloc(RL_MAX_SHADER_LOCATIONS * sizeof(int)))};
    std::fill_n(s.locs, RL_MAX_SHADER_LOCATIONS, -1);
    const auto attrib = [&](int loc, const char* name) { s.locs[loc] = rlGetLocationAttrib(id, name); };
    const auto uniform = [&](int loc, const char* name) { s.locs[loc] = rlGetLocationUniform(id, name); };
    attrib(SHADER_LOC_VERTEX_POSITION, "vertexPosition"), attrib(SHADER_LOC_VERTEX_TEXCOORD01, "vertexTexCoord");
    attrib(SHADER_LOC_VERTEX_TEXCOORD02, "vertexTexCoord2"), attrib(SHADER_LOC_VERTEX_NORMAL, "vertexNormal");
    attrib(SHADER_LOC_VERTEX_TANGENT, "vertexTangent"), attrib(SHADER_LOC_VERTEX_COLOR, "vertexColor");
    attrib(SHADER_LOC_VERTEX_BONEIDS, "vertexBoneIds"), attrib(SHADER_LOC_VERTEX_BONEWEIGHTS, "vertexBoneWeights");
    uniform(SHADER_LOC_MATRIX_MVP, "mvp"), uniform(SHADER_LOC_MATRIX_VIEW, "matView");
    uniform(SHADER_LOC_MATRIX_PROJECTION, "matProjection"), uniform(SHADER_LOC_MATRIX_MODEL, "matModel");
    uniform(SHADER_LOC_MATRIX_NORMAL, "matNormal"), uniform(SHADER_LOC_BONE_MATRICES, "boneMatrices");
    uniform(SHADER_LOC_COLOR_DIFFUSE, "colDiffuse"), uniform(SHADER_LOC_MAP_DIFFUSE, "texture0");
    uniform(SHADER_LOC_MAP_SPECULAR, "texture1"), uniform(SHADER_LOC_MAP_NORMAL, "texture2");
    return s;
}

/// The cache file for these sources on this GPU and driver (empty: no cache, or the driver can't hand out binaries).
std::filesystem::path cacheFile(const char* vs, const char* fs) {
    static const bool supported = glProc("glGetProgramBinary") && glProc("glProgramBinary") && [] {
        int formats = 0;
        if (const auto getInteger = fn<void (*)(unsigned, int*)>("glGetIntegerv")) getInteger(0x87FE /* GL_NUM_PROGRAM_BINARY_FORMATS */, &formats);
        return formats > 0;
    }();
    if (programCache.empty() || !supported) return {};
    static const std::string driver = [] {
        const auto getString = fn<const unsigned char* (*)(unsigned)>("glGetString");
        std::string d;
        for (const unsigned name : {0x1F00u /* VENDOR */, 0x1F01u /* RENDERER */, 0x1F02u /* VERSION */})
            if (const unsigned char* t = getString ? getString(name) : nullptr) d += reinterpret_cast<const char*>(t), d += '|';
        return d;
    }();
    uint64_t h = 1469598103934665603ULL ^ kProgramCacheFormat;
    const auto mix = [&](std::string_view s) {
        for (const char c : s) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
        h = (h ^ 0xFF) * 1099511628211ULL;
    };
    mix(driver), mix(vs), mix(fs);
    char name[32];
    std::snprintf(name, sizeof name, "%016llx.bin", static_cast<unsigned long long>(h));
    return programCache / name;
}

unsigned loadCached(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    uint32_t format = 0;
    if (!in || !in.read(reinterpret_cast<char*>(&format), sizeof format)) return 0;
    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    static const auto create = fn<unsigned (*)()>("glCreateProgram");
    static const auto binary = fn<void (*)(unsigned, unsigned, const void*, int)>("glProgramBinary");
    static const auto getProgram = fn<void (*)(unsigned, unsigned, int*)>("glGetProgramiv");
    if (bytes.empty() || !create || !binary || !getProgram) return 0;
    const unsigned id = create();
    binary(id, format, bytes.data(), static_cast<int>(bytes.size()));
    int linked = 0;
    getProgram(id, 0x8B82 /* GL_LINK_STATUS */, &linked);
    if (linked) return id;
    rlUnloadShaderProgram(id); // a new driver: compiled again, and cached again
    return 0;
}

void storeCached(const std::filesystem::path& file, unsigned id) {
    static const auto getProgram = fn<void (*)(unsigned, unsigned, int*)>("glGetProgramiv");
    static const auto getBinary = fn<void (*)(unsigned, int, int*, unsigned*, void*)>("glGetProgramBinary");
    int length = 0;
    if (getProgram) getProgram(id, 0x8741 /* GL_PROGRAM_BINARY_LENGTH */, &length);
    if (length <= 0 || !getBinary) return;
    std::vector<char> bytes(static_cast<size_t>(length));
    unsigned format = 0;
    getBinary(id, length, &length, &format, bytes.data());
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    const std::filesystem::path part = file.string() + ".part"; // written whole, then named: never half a file
    {
        std::ofstream out(part, std::ios::binary);
        const uint32_t f = format;
        out.write(reinterpret_cast<const char*>(&f), sizeof f).write(bytes.data(), length);
        if (!out) return;
    }
    std::filesystem::rename(part, file, ec);
}

} // namespace

void setProgramCache(const std::filesystem::path& dir) { programCache = dir; }
ProgramCacheStats programCacheStats() { return cacheStats; }

Shader loadProgram(const char* vs, const char* fs, std::span<const shader::Binding> bindings) {
    const std::filesystem::path file = cacheFile(vs, fs);
    Shader s{};
    if (const unsigned id = file.empty() ? 0 : loadCached(file)) {
        s = withLocations(id), ++cacheStats.hits;
    } else {
        s = LoadShaderFromMemory(vs, fs);
        if (!file.empty() && !isDefault(s)) storeCached(file, s.id), ++cacheStats.misses;
    }
    if (isDefault(s) || bindings.empty()) return s;
    static const auto blockIndex = fn<unsigned (*)(unsigned, const char*)>("glGetUniformBlockIndex");
    static const auto blockBinding = fn<void (*)(unsigned, unsigned, unsigned)>("glUniformBlockBinding");
    rlEnableShader(s.id);
    for (const shader::Binding& b : bindings) {
        if (!b.block) {
            if (const int loc = rlGetLocationUniform(s.id, b.name.c_str()); loc >= 0) rlSetUniform(loc, &b.slot, RL_SHADER_UNIFORM_INT, 1);
        } else if (blockIndex && blockBinding) {
            if (const unsigned i = blockIndex(s.id, b.name.c_str()); i != 0xFFFFFFFFu) blockBinding(s.id, i, static_cast<unsigned>(b.slot));
        }
    }
    rlDisableShader();
    return s;
}
unsigned compileProgram(const char* vs, const char* fs) {
    const unsigned id = rlLoadShaderCode(vs, fs);
    return id == rlGetShaderIdDefault() ? 0 : id;
}
void unloadProgram(const Shader& shader) {
    if (shader.id && !isDefault(shader)) UnloadShader(shader);
}
void unloadProgram(unsigned program) {
    if (program && program != rlGetShaderIdDefault()) rlUnloadShaderProgram(program);
}
bool isDefault(const Shader& shader) { return shader.id == rlGetShaderIdDefault(); }
Shader defaultProgram() { return {rlGetShaderIdDefault(), rlGetShaderLocsDefault()}; }
int uniformLocation(const Shader& shader, const char* name) { return GetShaderLocation(shader, name); }
int uniformLocation(unsigned program, const char* name) { return rlGetLocationUniform(program, name); }
void setUniform(const Shader& shader, int location, const void* value, Uniform type, int count) {
    if (location >= 0) SetShaderValueV(shader, location, value, rlType(type), count);
}
void setUniform(const Shader& shader, int location, const Matrix& m) {
    if (location >= 0) SetShaderValueMatrix(shader, location, m);
}
void setUniform(const Shader& shader, int location, const Texture2D& texture) {
    if (location >= 0) SetShaderValueTexture(shader, location, texture);
}
void setUniform(int location, const void* value, Uniform type, int count) {
    if (location >= 0) rlSetUniform(location, value, rlType(type), count);
}
void setUniform(int location, const Matrix& m) {
    if (location >= 0) rlSetUniformMatrix(location, m);
}
void useProgram(unsigned program) { program ? rlEnableShader(program) : rlDisableShader(); }
void setBatchProgram(const Shader& shader) { rlSetShader(shader.id, shader.locs); }
void resetBatchProgram() { rlSetShader(rlGetShaderIdDefault(), rlGetShaderLocsDefault()); }

// ---- textures ----
unsigned createTexture(const void* data, int w, int h, int format, int mips) { return rlLoadTexture(data, w, h, format, mips); }
unsigned createDepthTexture(int w, int h) { return rlLoadTextureDepth(w, h, false); }
void destroyTexture(unsigned texture) { rlUnloadTexture(texture); }
void bindTexture(int unit, unsigned texture, bool cubemap) {
    rlActiveTextureSlot(unit);
    cubemap ? rlEnableTextureCubemap(texture) : rlEnableTexture(texture);
    if (unit) rlActiveTextureSlot(0);
}
void unbindTexture(int unit, bool cubemap) {
    rlActiveTextureSlot(unit);
    cubemap ? rlDisableTextureCubemap() : rlDisableTexture();
    if (unit) rlActiveTextureSlot(0);
}
void setMinFilterMipmapped(unsigned texture) { rlTextureParameters(texture, RL_TEXTURE_MIN_FILTER, RL_TEXTURE_FILTER_MIP_LINEAR); }
namespace {
constexpr unsigned k3D = 0x806F, k2DArray = 0x8C1A;
// A 3D texture or a 2D array: RGBA8, repeating, trilinear (an array's mips stay per layer; a 3D texture's shrink in depth too).
unsigned createVolume(unsigned target, const void* rgba8, int w, int h, int d) {
    static const auto genTextures = fn<void (*)(int, unsigned*)>("glGenTextures");
    static const auto bindTexture = fn<void (*)(unsigned, unsigned)>("glBindTexture");
    static const auto texImage3D = fn<void (*)(unsigned, int, int, int, int, int, int, unsigned, unsigned, const void*)>("glTexImage3D");
    static const auto texParameteri = fn<void (*)(unsigned, unsigned, int)>("glTexParameteri");
    static const auto generateMipmap = fn<void (*)(unsigned)>("glGenerateMipmap");
    if (!genTextures || !bindTexture || !texImage3D || !texParameteri) return 0;
    unsigned id = 0;
    genTextures(1, &id);
    rlActiveTextureSlot(0);
    bindTexture(target, id);
    texImage3D(target, 0, 0x8058 /* GL_RGBA8 */, w, h, d, 0, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, rgba8);
    for (const unsigned wrap : {0x2802u, 0x2803u, 0x8072u}) texParameteri(target, wrap, 0x2901 /* GL_REPEAT */);
    texParameteri(target, 0x2800 /* MAG */, 0x2601 /* LINEAR */);
    texParameteri(target, 0x2801 /* MIN */, generateMipmap ? 0x2703 /* LINEAR_MIPMAP_LINEAR */ : 0x2601);
    if (generateMipmap) generateMipmap(target);
    bindTexture(target, 0);
    return id;
}
void bindVolume(unsigned target, int unit, unsigned texture) {
    static const auto bindTexture = fn<void (*)(unsigned, unsigned)>("glBindTexture");
    if (!bindTexture) return;
    rlActiveTextureSlot(unit);
    bindTexture(target, texture);
    rlActiveTextureSlot(0);
}
} // namespace
unsigned createTexture3D(const void* rgba8, int w, int h, int d) { return createVolume(k3D, rgba8, w, h, d); }
unsigned createTextureArray(const void* rgba8, int w, int h, int layers) { return createVolume(k2DArray, rgba8, w, h, layers); }
void bindTexture3D(int unit, unsigned texture) { bindVolume(k3D, unit, texture); }
void bindTextureArray(int unit, unsigned texture) { bindVolume(k2DArray, unit, texture); }
int generateMipmaps(unsigned texture, int width, int height, int format) {
    using GenerateMipmap = void (*)(unsigned target);
    static const auto generate = rlGetVersion() >= RL_OPENGL_33 ? fn<GenerateMipmap>("glGenerateMipmap") : nullptr;
    if (!generate) {
        int mips = 1;
        rlGenTextureMipmaps(texture, width, height, format, &mips);
        return mips;
    }
    rlDrawRenderBatchActive(); // anything batched that draws into it goes first
    rlActiveTextureSlot(0);
    rlEnableTexture(texture);
    generate(kTexture2D);
    rlDisableTexture();
    return std::bit_width(static_cast<unsigned>(std::max({width, height, 1}))); // 1 + floor(log2(largest side))
}
void* readPixels(unsigned texture, int w, int h, int format) { return rlReadTexturePixels(texture, w, h, format); }
unsigned whiteTexture() { return rlGetTextureIdDefault(); }

// ---- render targets ----
unsigned createFramebuffer() { return rlLoadFramebuffer(); }
void destroyFramebuffer(unsigned fbo) { rlUnloadFramebuffer(fbo); }
void attach(unsigned fbo, unsigned texture, int index) {
    rlFramebufferAttach(fbo, texture, index < 0 ? RL_ATTACHMENT_DEPTH : RL_ATTACHMENT_COLOR_CHANNEL0 + index, RL_ATTACHMENT_TEXTURE2D, 0);
}
bool framebufferComplete(unsigned fbo) { return rlFramebufferComplete(fbo); }
void bindFramebuffer(unsigned fbo) { fbo ? rlEnableFramebuffer(fbo) : rlDisableFramebuffer(); }
void drawBuffers(int count) { rlActiveDrawBuffers(count); }

namespace {
struct ReadbackGl {
    void (*genBuffers)(int, unsigned*) = fn<void (*)(int, unsigned*)>("glGenBuffers");
    void (*deleteBuffers)(int, const unsigned*) = fn<void (*)(int, const unsigned*)>("glDeleteBuffers");
    void (*bindBuffer)(unsigned, unsigned) = fn<void (*)(unsigned, unsigned)>("glBindBuffer");
    void (*bufferData)(unsigned, std::ptrdiff_t, const void*, unsigned) = fn<void (*)(unsigned, std::ptrdiff_t, const void*, unsigned)>("glBufferData");
    void (*bindFramebuffer)(unsigned, unsigned) = fn<void (*)(unsigned, unsigned)>("glBindFramebuffer");
    void (*readBuffer)(unsigned) = fn<void (*)(unsigned)>("glReadBuffer");
    void (*readPixels)(int, int, int, int, unsigned, unsigned, void*) = fn<void (*)(int, int, int, int, unsigned, unsigned, void*)>("glReadPixels");
    void* (*fenceSync)(unsigned, unsigned) = fn<void* (*)(unsigned, unsigned)>("glFenceSync");
    unsigned (*clientWaitSync)(void*, unsigned, uint64_t) = fn<unsigned (*)(void*, unsigned, uint64_t)>("glClientWaitSync");
    void (*deleteSync)(void*) = fn<void (*)(void*)>("glDeleteSync");
    void* (*mapBufferRange)(unsigned, std::ptrdiff_t, std::ptrdiff_t, unsigned) = fn<void* (*)(unsigned, std::ptrdiff_t, std::ptrdiff_t, unsigned)>("glMapBufferRange");
    unsigned char (*unmapBuffer)(unsigned) = fn<unsigned char (*)(unsigned)>("glUnmapBuffer");
    [[nodiscard]] bool ok() const {
        return genBuffers && deleteBuffers && bindBuffer && bufferData && bindFramebuffer && readBuffer && readPixels && fenceSync && clientWaitSync && deleteSync &&
               mapBufferRange && unmapBuffer;
    }
};
const ReadbackGl& readbackGl() {
    static const ReadbackGl gl;
    return gl;
}
constexpr unsigned kPixelPack = 0x88EB, kReadFramebuffer = 0x8CA8;
} // namespace

bool startReadback(Readback& r, unsigned fbo, int width, int height) {
    const ReadbackGl& gl = readbackGl();
    if (!gl.ok() || r.fence) return false;
    rlDrawRenderBatchActive();
    const auto bytes = static_cast<std::ptrdiff_t>(width) * height * static_cast<std::ptrdiff_t>(sizeof(float));
    if (!r.buffer) gl.genBuffers(1, &r.buffer);
    gl.bindBuffer(kPixelPack, r.buffer);
    if (r.width != width || r.height != height) gl.bufferData(kPixelPack, bytes, nullptr, 0x88E1 /* STREAM_READ */), r.width = width, r.height = height;
    gl.bindFramebuffer(kReadFramebuffer, fbo);
    gl.readBuffer(0x8CE0 /* COLOR_ATTACHMENT0 */);
    gl.readPixels(0, 0, width, height, 0x1903 /* RED */, 0x1406 /* FLOAT */, nullptr); // into the buffer: returns at once
    gl.bindFramebuffer(kReadFramebuffer, 0);
    gl.bindBuffer(kPixelPack, 0);
    r.fence = gl.fenceSync(0x9117 /* SYNC_GPU_COMMANDS_COMPLETE */, 0);
    return r.fence != nullptr;
}

bool startBufferReadback(Readback& r) {
    const ReadbackGl& gl = readbackGl();
    if (!gl.ok() || r.fence || !r.buffer) return false;
    rlDrawRenderBatchActive();
    r.fence = gl.fenceSync(0x9117 /* SYNC_GPU_COMMANDS_COMPLETE */, 0);
    return r.fence != nullptr;
}

bool finishReadback(Readback& r, std::span<float> out) {
    const ReadbackGl& gl = readbackGl();
    if (!r.fence || !gl.ok()) return false;
    const unsigned state = gl.clientWaitSync(r.fence, 0, 0); // just asking
    if (state != 0x911A /* ALREADY_SIGNALED */ && state != 0x911C /* CONDITION_SATISFIED */) return false;
    gl.deleteSync(r.fence), r.fence = nullptr;
    const size_t n = static_cast<size_t>(r.width) * static_cast<size_t>(r.height);
    if (out.size() < n) return false;
    gl.bindBuffer(kPixelPack, r.buffer);
    const void* p = gl.mapBufferRange(kPixelPack, 0, static_cast<std::ptrdiff_t>(n * sizeof(float)), 0x0001 /* MAP_READ */);
    if (p) std::memcpy(out.data(), p, n * sizeof(float)), gl.unmapBuffer(kPixelPack);
    gl.bindBuffer(kPixelPack, 0);
    return p != nullptr;
}

void freeReadback(Readback& r) {
    const ReadbackGl& gl = readbackGl();
    if (r.fence && gl.ok()) gl.deleteSync(r.fence);
    if (r.buffer && gl.ok()) gl.deleteBuffers(1, &r.buffer);
    r = {};
}

// ---- sync and info ----
void finish() {
    rlDrawRenderBatchActive();
    static const auto glFinish = fn<void (*)()>("glFinish");
    if (glFinish) glFinish();
}
std::string rendererName() {
    const auto getString = fn<const unsigned char* (*)(unsigned)>("glGetString");
    if (!getString) return {};
    const auto str = [&](unsigned e) { const unsigned char* s = getString(e); return s ? std::string(reinterpret_cast<const char*>(s)) : std::string{}; };
    const std::string r = str(0x1F01), v = str(0x1F00); // GL_RENDERER, GL_VENDOR
    return r.empty() ? r : v.empty() ? r : r + " (" + v + ")";
}

} // namespace eng::gfx
