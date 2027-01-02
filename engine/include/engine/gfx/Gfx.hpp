#pragma once
// eng::gfx: the engine's only door to the graphics API. Everything below rlgl and raw GL goes through
// here (tests/gfx_boundary_test enforces it: no rlgl.h, no GL entry points outside engine/src/gfx), so a
// second backend means one more implementation of this file, not a hunt through the renderer.
//
// One backend per build (raylib and raygpu export the same symbols, so they can't share an executable):
// today engine/src/gfx/GlBackend.cpp (OpenGL 3.3 / GLES 3 through raylib's rlgl).
//
// Data types are raylib's plain structs (Texture2D, RenderTexture2D, Shader, Mesh, Material, Matrix): raygpu
// declares the same ones. raylib's high-level calls that raygpu also provides (image/texture loading,
// BeginMode3D, ClearBackground, DrawTexturePro, BeginShaderMode) stay where they are.
//
// State setters change state only: flush() first when rlgl's immediate-mode batch may hold draws that must
// see the old state (flushing also unbinds the program and vertex array). Nothing is cached: raylib changes
// state behind our back.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

#include <raylib.h>

#include "engine/render/ShaderBuild.hpp"

namespace eng {
struct GpuTimerBackend;
}

namespace eng::gfx {

// ---- capabilities ----
struct Caps {
    bool desktopGL = false;   // GL 3.3+ (not GLES/WebGL)
    bool baseInstance = false;  // glDrawElementsInstancedBaseInstance (GL 4.2+): per-draw data by instance offset
    bool uniformBuffers = false; // UBOs (GL 3.1+, GLES 3)
    bool compute = false;       // compute shaders + storage buffers (GL 4.3+, GLES 3.1)
    int textureUnits = 16;      // samplers one fragment shader may use (GL 3.3 / GLES 3 promise 16; desktop drivers 32)
    int boundUnits = 32;        // texture units there are to bind to, all stages (GLES 3 promises 32, GL 3.3 48)
};
[[nodiscard]] const Caps& caps();
/// A GL entry point the backend doesn't wrap, or null (headless builds, GLES, a driver without it). For
/// backend code only (GpuTimers): everything else asks for a gfx call instead.
[[nodiscard]] void* glProc(const char* name);

// ---- frame state ----
// Transmit: src + dst * src.alpha (a volume's light over what's behind, alpha its transmittance).
/// Min and Sum are for data targets (float maps): the lower of the two values, or the two added (no alpha weighting).
enum class Blend { Alpha, Additive, Multiplied, AddColors, SubtractColors, Premultiplied, Transmit, Min, Sum };
/// Draws rlgl has batched so far (immediate mode, raylib's shapes and textures): before any direct draw or state change.
void flush();
void setBlending(bool on);      // colour blending at all (G-buffers hold data: off)
void setBlend(Blend mode);
void setDepthTest(bool on);
void setDepthWrite(bool on);
void setCulling(bool backFaces);
void setColorWrite(bool r, bool g, bool b, bool a);
/// The bound target's alpha set to 1 everywhere, its colour and depth untouched: an image shown with blending (the
/// editor's viewport, an ImGui image) must not let what's behind it through where blended effects lowered alpha.
void fillAlpha();
inline void setColorWrite(bool on) { setColorWrite(on, on, on, on); }
void setWireframe(bool on);
void setScissor(bool on, int x = 0, int y = 0, int w = 0, int h = 0);
void scissorRect(int x, int y, int w, int h); // the rectangle only (scissoring already on)
void viewport(int x, int y, int w, int h);
void clearColorAndDepth(); // with the clear colour ClearBackground last set
/// Clears the bound target's colour to (value, 0, 0, 0), any float (a float target's "nothing here"), and its depth.
void clearFloat(float value);

/// The 3D projection's near and far planes (Project Settings > Rendering > Near / Far Plane): rlgl's projection,
/// culling and the passes that rebuild positions from depth all use these. Defaults: 10 cm, not raylib's 1 cm (a
/// 24-bit depth buffer's precision goes as near / d^2: at 1 cm, surfaces a couple of cm apart fight beyond ~35 m; at
/// 10 cm, beyond ~110 m) and 1 km (nothing farther is drawn or culled in).
inline constexpr float kDefaultNear = 0.1f, kDefaultFar = 1000.0f;
void setClipPlanes(float nearPlane, float farPlane); // sets rlgl's too (once a GL context exists)
[[nodiscard]] float clipNear() noexcept;
[[nodiscard]] float clipFar() noexcept;
inline void useClipPlanes() { setClipPlanes(clipNear(), clipFar()); }

// ---- matrices (rlgl's: the 3D camera BeginMode3D set, and the current transform stack) ----
[[nodiscard]] Matrix viewMatrix();
[[nodiscard]] Matrix projectionMatrix();
[[nodiscard]] Matrix transformMatrix();
void setViewMatrix(const Matrix& m);
void setProjectionMatrix(const Matrix& m);
void pushMatrix();
void popMatrix();
void translate(float x, float y, float z);
void rotate(float degrees, float x, float y, float z);
void multiply(const Matrix& m);

// ---- immediate mode (debug lines and tiny helpers; real geometry uses buffers) ----
void beginTriangles();
void vertex(float x, float y, float z);
void end();

// ---- buffers and vertex arrays ----
[[nodiscard]] unsigned createVertexBuffer(const void* data, size_t bytes, bool dynamic);
[[nodiscard]] unsigned createIndexBuffer(const void* data, size_t bytes, bool dynamic);
void updateVertexBuffer(unsigned buffer, const void* data, size_t bytes, size_t offset = 0);
void updateIndexBuffer(unsigned buffer, const void* data, size_t bytes, size_t offset = 0);
/// New storage for the whole buffer (the driver orphans the old contents draws in flight still read). False: not
/// supported here; update in place instead.
bool respecifyVertexBuffer(unsigned buffer, const void* data, size_t bytes);
void destroyBuffer(unsigned buffer);
/// Uniform buffers: std140 blocks shared by every program that declares them (binding = slot).
// ---- compute (caps().compute: GL 4.3 / GLES 3.1) ----
/// A compute program from preprocessed source (shader::Dialect::Compute); 0 if it doesn't compile (the log is traced).
[[nodiscard]] unsigned loadComputeProgram(const char* source);
void unloadComputeProgram(unsigned program);
/// Storage buffers (`layout(std430, binding = n) buffer`). Any buffer can be one: a mesh's vertex buffer too, so a
/// compute shader can write vertices straight into what's drawn (no read back).
[[nodiscard]] unsigned createStorageBuffer(const void* data, size_t bytes);
void bindStorageBuffer(int binding, unsigned buffer); // 0 unbinds
void readStorageBuffer(unsigned buffer, void* out, size_t bytes, size_t offset = 0);
/// Gives an uploaded mesh one more vertex stream (normals at its usual attribute and vboId slot), allocated with
/// nothing copied in: for a compute shader to fill. Returns the buffer (also in mesh.vboId).
unsigned addNormalStream(Mesh& mesh);
/// ...and colors (RGBA8 per vertex, normalized; vboId slot 3), likewise empty for a compute shader to fill.
unsigned addColorStream(Mesh& mesh);
void dispatchCompute(unsigned groupsX, unsigned groupsY = 1, unsigned groupsZ = 1);
enum class Barrier : unsigned { VertexAttributes = 0x1, Storage = 0x2000, BufferUpdate = 0x200, All = 0xFFFFFFFF };
void memoryBarrier(Barrier what); // before reading what compute wrote (as vertices, or by another dispatch)
void setUniformInt(unsigned program, int location, int value);
void setUniformFloat(unsigned program, int location, float value);

[[nodiscard]] unsigned createUniformBuffer(size_t bytes);
void updateUniformBuffer(unsigned buffer, const void* data, size_t bytes); // whole buffer, orphaning the old storage
void bindUniformBuffer(int slot, unsigned buffer);
void bindVertexBuffer(unsigned buffer); // 0: none
void bindIndexBuffer(unsigned buffer);

[[nodiscard]] unsigned createVertexArray();
void destroyVertexArray(unsigned vao);
void bindVertexArray(unsigned vao); // 0: none
enum class Attrib { Float, UNorm8 }; // UNorm8: bytes read as 0..1 (packed colours)
/// Attribute `location` from the bound vertex buffer. divisor 1: one value per instance.
void vertexAttribute(unsigned location, int components, size_t stride, size_t offset, unsigned divisor = 0, Attrib type = Attrib::Float);
void disableVertexAttribute(unsigned location);

// ---- draws (the bound program, vertex array, textures) ----
// baseInstance (caps().baseInstance only): per-instance attributes start that many instances in.
void drawArrays(int first, int count, int instances = 1, unsigned baseInstance = 0);
void drawIndexed16(int count, int instances = 1, int firstIndex = 0, unsigned baseInstance = 0); // the bound 16-bit index buffer (raylib meshes)

// ---- meshes (raylib Mesh: its VAO and buffers) ----
void uploadMesh(Mesh& mesh, bool dynamic);
/// raylib's DrawMesh: mvp/model/normal from the current matrices, colDiffuse, every map. The fallback for
/// materials without an INSTANCED variant.
void drawMesh(const Mesh& mesh, const Material& material, const Matrix& transform);

// ---- programs and uniforms ----
enum class Uniform { Float, Vec2, Vec3, Vec4, Int, IVec2, IVec3, IVec4, Sampler2D };
/// A raylib Shader (the default program on failure). `bindings`: the uniform blocks and samplers the GL dialects
/// took out of the source (shader::Build::bindings), bound after linking.
[[nodiscard]] Shader loadProgram(const char* vs, const char* fs, std::span<const shader::Binding> bindings = {});
/// Where loadProgram keeps linked programs (the driver's binaries, by their sources and the GPU / driver): a program
/// compiled once loads from there in a fraction of the time the next run. Empty: off.
void setProgramCache(const std::filesystem::path& dir);
struct ProgramCacheStats {
    uint32_t hits = 0, misses = 0;
};
[[nodiscard]] ProgramCacheStats programCacheStats();
[[nodiscard]] unsigned compileProgram(const char* vs, const char* fs); // bare program id, 0 on failure
void unloadProgram(const Shader& shader);    // no-op for the default program
void unloadProgram(unsigned program);
[[nodiscard]] bool isDefault(const Shader& shader);
[[nodiscard]] Shader defaultProgram();
[[nodiscard]] int uniformLocation(const Shader& shader, const char* name);
[[nodiscard]] int uniformLocation(unsigned program, const char* name);
void setUniform(const Shader& shader, int location, const void* value, Uniform type, int count = 1);
void setUniform(const Shader& shader, int location, const Matrix& m);
void setUniform(const Shader& shader, int location, const Texture2D& texture); // raylib's next free unit
/// The bound program's uniforms (useProgram first).
void setUniform(int location, const void* value, Uniform type, int count = 1);
void setUniform(int location, const Matrix& m);
void useProgram(unsigned program); // 0: none
/// What rlgl's batch draws its immediate-mode geometry with until reset (resetBatchProgram).
void setBatchProgram(const Shader& shader);
void resetBatchProgram();

// ---- textures ----
enum class Filter { Point, Bilinear, Trilinear };
[[nodiscard]] unsigned createTexture(const void* data, int w, int h, int format, int mips);
[[nodiscard]] unsigned createDepthTexture(int w, int h);
void destroyTexture(unsigned texture);
// Both leave unit 0 the active one (what raylib's own binds expect).
void bindTexture(int unit, unsigned texture, bool cubemap = false);
void unbindTexture(int unit, bool cubemap = false);
void setMinFilterMipmapped(unsigned texture);
/// A tiling 3D texture (RGBA8, trilinear with mips, repeating): volume noise.
[[nodiscard]] unsigned createTexture3D(const void* rgba8, int w, int h, int d);
/// RGBA8 layers stacked (w x h each, `layers` of them, mipmapped, repeating): a sampler2DArray.
[[nodiscard]] unsigned createTextureArray(const void* rgba8, int w, int h, int layers);
void bindTextureArray(int unit, unsigned texture); // 0 unbinds; leaves unit 0 active
/// RGBA8 layers stacked (w x h each, `layers` of them, mipmapped, repeating): a sampler2DArray.
[[nodiscard]] unsigned createTextureArray(const void* rgba8, int w, int h, int layers);
void bindTextureArray(int unit, unsigned texture); // 0 unbinds; leaves unit 0 active
void bindTexture3D(int unit, unsigned texture); // 0 unbinds; leaves unit 0 active // trilinear minification (a blur that reads higher mips)
/// Rebuilds all mip levels from level 0 and returns how many there are (quiet, unlike rlGenTextureMipmaps).
int generateMipmaps(unsigned texture, int width, int height, int format);
/// RGBA pixels of a texture, MemAlloc'd (MemFree them), or null.
[[nodiscard]] void* readPixels(unsigned texture, int w, int h, int format);
[[nodiscard]] unsigned whiteTexture(); // rlgl's 1x1 default

// ---- render targets ----
[[nodiscard]] unsigned createFramebuffer();
void destroyFramebuffer(unsigned fbo);
/// Colour attachment `index` (0..7) or the depth attachment (index -1); texture 0 detaches.
void attach(unsigned fbo, unsigned texture, int index);
[[nodiscard]] bool framebufferComplete(unsigned fbo);
void bindFramebuffer(unsigned fbo); // 0: back to the window
/// A framebuffer's first colour attachment (one float a texel, R32F) copied to memory without waiting for the GPU:
/// start it after drawing, collect it a frame or two later (occlusion culling's depth).
struct Readback {
    unsigned buffer = 0; // the pixel-pack buffer
    void* fence = nullptr;
    int width = 0, height = 0;
};
bool startReadback(Readback& r, unsigned fbo, int width, int height); // false: busy (the last one not collected) or unsupported
/// The same for a buffer a compute shader wrote (r.buffer: a storage buffer of width x height floats, owned by r):
/// only a fence, nothing copied, so it can't stall. false: busy or unsupported.
bool startBufferReadback(Readback& r);
/// When it's done: into `out` (width x height floats, bottom row first) and true. Never waits.
bool finishReadback(Readback& r, std::span<float> out);
void freeReadback(Readback& r);
void drawBuffers(int count);        // colour attachments 0..count-1 written by the bound framebuffer

// ---- sync and info ----
void finish(); // waits for the GPU (after flush)
/// Timestamp queries for the profiler's GPU zones; null where unavailable (WebGL, GLES, no context yet).
[[nodiscard]] const GpuTimerBackend* gpuTimers();
[[nodiscard]] std::string rendererName(); // "NVIDIA GeForce ... (NVIDIA Corporation)", empty before a context

} // namespace eng::gfx
