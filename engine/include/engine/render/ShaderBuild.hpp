#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// Turning shader files into source a GPU driver accepts, and its error messages back into
/// file:line. Pure text processing (no GPU), so it's unit-tested headless.
namespace eng::shader {

/// Desktop (GL 3.3) or WebGL2 (GLSL ES 3.00). Authors write `#version 330`; ES gets the
/// `#version 300 es` + precision preamble. Everything else in GLSL 3.30 core that we use is
/// valid ES 3.00, except a few rules lint() warns about (e.g. no implicit int -> float).
enum class Dialect { Glsl330, Es300 };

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

struct Build {
    std::string code;                 // what to hand the driver
    std::vector<std::string> files;   // source-string number -> asset key (index 0 = the root)
    std::vector<Diagnostic> problems; // missing includes etc. (found before the driver runs)
};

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
