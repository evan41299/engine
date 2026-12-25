#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// Turning shader files into source a GPU driver accepts, and its error messages back into
/// file:line. Pure text processing (no GPU), so it's unit-tested headless.
namespace eng::shader {

/// What the source is turned into. Authors write GLSL 4.50 (`#version 450`; older files may still say 330):
///  - Glsl330 (desktop GL 3.3) and Es300 (WebGL2 / GLES 3, with a precision preamble): `binding =` and `set =`
///    leave the layout qualifiers and come back as Build::bindings (the backend applies them after linking),
///    in/out locations GL 3.3 can't take (vertex outputs, fragment inputs) go, gl_VertexIndex /
///    gl_InstanceIndex become gl_VertexID / gl_InstanceID. lint() warns about what ES 3.00 rejects.
///  - Vulkan450 (Vulkan, and WebGPU through SPIR-V): the source as written (330 files get the Vulkan
///    built-ins), for glslang with relaxed Vulkan rules: loose uniforms are packed into one default
///    uniform block, unbound samplers and varyings get bindings and locations by name (tests/spirv_test.cpp).
///  - Compute (GL 4.3 / GLES 3.1 compute shaders): the source as written, layouts and all (storage buffers need
///    their bindings), under `#version 430` (`310 es` on GLES).
enum class Dialect { Glsl330, Es300, Vulkan450, Compute };

/// The dialect for the current build (WebGL2 when compiled for the web).
[[nodiscard]] constexpr Dialect native() {
#if defined(PLATFORM_WEB) || defined(GRAPHICS_API_OPENGL_ES3)
    return Dialect::Es300;
#else
    return Dialect::Glsl330;
#endif
}

struct Diagnostic {
    std::string file; // asset key ("materials/Rock.material.glsl", "engine:shaders/include/noise.glsl")
    int line = 0;     // 1-based; 0 = unknown
    bool error = true;
    std::string message;
};

/// A `binding =` the GL dialects took out of the source: a uniform block's or a sampler's.
struct Binding {
    std::string name; // block name ("Frame") or sampler name
    int slot = 0;
    bool block = false;
};

struct Build {
    std::string code;                 // what to hand the driver
    std::vector<Binding> bindings;    // GL dialects: what the backend binds after linking
    std::vector<std::string> files;   // source-string number -> asset key (index 0 = the root)
    std::vector<Diagnostic> problems; // missing includes etc. (found before the driver runs)
};

/// Both stages' bindings, for one program.
[[nodiscard]] inline std::vector<Binding> bindings(const Build& vs, const Build& fs) {
    std::vector<Binding> all = vs.bindings;
    for (const Binding& b : fs.bindings)
        if (std::ranges::none_of(all, [&](const Binding& a) { return a.name == b.name; })) all.push_back(b);
    return all;
}

/// Returns a file's text by asset key, or nullopt if it doesn't exist.
using Reader = std::function<std::optional<std::string>(const std::string& key)>;

/// Does a material have a vertex section (`#pragma vertex` ... `#pragma endvertex`)? It goes into the
/// vertex template's `#pragma vertexhook` (with MATERIAL_VERTEX defined), and out of the fragment one.
[[nodiscard]] bool hasVertexSection(std::string_view source);

/// How a material's pixels go onto what's behind them: `#pragma blend additive` (glow: adds light,
/// order doesn't matter) or `#pragma blend alpha` (see-through by alpha). Both draw after the solid
/// meshes, test depth but don't write it, and stay out of the depth prepass. Default: opaque.
enum class Blend : uint8_t { Opaque, Alpha, Additive };
[[nodiscard]] Blend blendOf(std::string_view source);

/// Expands `#include "file"` (relative to the including file, or an absolute "engine:" key; each
/// file once) and `#pragma material` (replaced by `materialKey`), strips uniform initializers
/// (`uniform float x = 1.0;` -> `uniform float x;`, not allowed in ES), and emits
/// `#line <line> <file-number>` around every file so driver errors name the real file and line.
[[nodiscard]] Build preprocess(const std::string& rootKey, const Reader& read, Dialect dialect,
                               const std::string& materialKey = {});

/// Turns a driver's info log (Mesa, NVIDIA, AMD/Intel/ANGLE/Apple formats) into diagnostics,
/// mapping source-string numbers through `files`. Lines it can't parse become file-less errors.
[[nodiscard]] std::vector<Diagnostic> parseLog(std::string_view log, const std::vector<std::string>& files);

/// Portability warnings for one file (things GL 3.3 accepts but WebGL2 rejects).
[[nodiscard]] std::vector<Diagnostic> lint(const std::string& key, std::string_view source);

/// `dir/of/key` + relative include -> key ("engine:" stays engine).
[[nodiscard]] std::string resolveInclude(const std::string& fromKey, const std::string& include);

} // namespace eng::shader
