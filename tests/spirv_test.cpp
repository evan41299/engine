// Every engine shader, as the Vulkan450 dialect, compiled and linked to SPIR-V by glslang (Vulkan 1.1 / SPIR-V 1.3,
// relaxed Vulkan rules: loose uniforms in one default block, bindings and locations mapped by name). This is the
// Vulkan / WebGPU backend's shader path; the GL dialects are checked by the drivers in the render tests.
#include <cstdio>
#include <algorithm>
#include <filesystem>
#include <optional>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <SPIRV/GlslangToSpv.h>

#include "engine/render/ShaderBuild.hpp"

namespace fs = std::filesystem;
using namespace eng;

namespace {

int failures = 0, passes = 0;

std::optional<std::string> slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Asset keys as the engine resolves them: engine:, swaggi:, and plain keys in a project's or plugin's content.
shader::Reader reader(const fs::path& contentRoot) {
    return [contentRoot](const std::string& key) -> std::optional<std::string> {
        if (key.starts_with("engine:")) return slurp(fs::path(ENGINE_CONTENT_DIR) / key.substr(7));
        if (key.starts_with("swaggi:")) { // with our G-buffer decode where SwaGI marks it (ViewBuffers::build)
            auto text = slurp(fs::path(SWAGGI_SHADER_DIR) / key.substr(7));
            const std::string mark = "//#include \"swaggi_gbuf_common.glsl\"";
            if (const size_t at = text ? text->find(mark) : std::string::npos; at != std::string::npos)
                text->replace(at, mark.size(), "#include \"engine:shaders/include/gtao_gbuffer.glsl\"");
            return text;
        }
        return slurp(contentRoot / key);
    };
}

constexpr auto kMessages = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);

bool compile(glslang::TShader& sh, const std::string& code) {
    const char* src = code.c_str();
    sh.setStrings(&src, 1);
    sh.setEnvInput(glslang::EShSourceGlsl, sh.getStage(), glslang::EShClientVulkan, 100);
    sh.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
    sh.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
    sh.setEnvInputVulkanRulesRelaxed();
    sh.setAutoMapBindings(true);
    sh.setAutoMapLocations(true);
    sh.setGlobalUniformBinding(15); // the default block of loose uniforms; 0.. for explicit blocks (Frame = 0)
    return sh.parse(GetDefaultResources(), 450, ECoreProfile, false, false, kMessages);
}

/// The first error line, mapped back to file:line through the build's #line numbering.
std::string firstError(const std::string& log, const shader::Build& b) {
    for (const auto& d : shader::parseLog(log, b.files))
        if (d.error) return (d.file.empty() ? "" : d.file + ":" + std::to_string(d.line) + ": ") + d.message;
    return log.substr(0, 300);
}

void program(const std::string& name, const std::string& vsKey, const std::string& fsKey, const shader::Reader& read,
             const std::string& material = {}, const char* define = nullptr) {
    const bool depth = vsKey.ends_with("shadow.vs") && !material.empty(); // a material's shadow depth variant (MaterialLibrary::bindDepth)
    auto vs = shader::preprocess(vsKey, read, shader::Dialect::Vulkan450, vsKey.ends_with("lit.vs") || depth ? material : std::string{});
    auto fsb = shader::preprocess(fsKey, read, shader::Dialect::Vulkan450, depth ? std::string{} : material);
    if (depth) vs.code.insert(vs.code.find('\n') + 1, "#define MATERIAL_DEPTH\n");
    std::string what;
    for (const auto* b : {&vs, &fsb})
        for (const auto& p : b->problems) what = p.file + ":" + std::to_string(p.line) + ": " + p.message;
    if (define) {
        const auto add = [&](std::string& c) { c.insert(c.find('\n') + 1, std::string("#define ") + define + "\n"); };
        add(vs.code), add(fsb.code);
    }
    glslang::TShader v(EShLangVertex), f(EShLangFragment);
    glslang::TProgram prog;
    if (what.empty() && !compile(v, vs.code)) what = "vertex: " + firstError(v.getInfoLog(), vs);
    if (what.empty() && !compile(f, fsb.code)) what = "fragment: " + firstError(f.getInfoLog(), fsb);
    if (what.empty()) {
        prog.addShader(&v), prog.addShader(&f);
        if (!prog.link(kMessages) || !prog.mapIO()) what = std::string("link: ") + prog.getInfoLog();
    }
    std::vector<unsigned> spirv;
    if (what.empty()) {
        glslang::GlslangToSpv(*prog.getIntermediate(EShLangFragment), spirv);
        if (spirv.empty()) what = "no SPIR-V";
    }
    const std::string label = name + (define ? std::string(" (") + define + ")" : std::string{});
    if (what.empty()) ++passes, std::printf("PASS %s\n", label.c_str());
    else ++failures, std::printf("FAIL %s\n     %s\n", label.c_str(), what.c_str());
}

std::vector<std::string> materialKeys(const fs::path& root, const std::string& prefix, const char* suffix) {
    std::vector<std::string> keys;
    std::error_code ec;
    for (const auto& e : fs::recursive_directory_iterator(root, ec))
        if (e.path().string().ends_with(suffix) && e.path().string().find("/.engine/") == std::string::npos)
            keys.push_back(prefix + fs::relative(e.path(), root).generic_string());
    std::ranges::sort(keys);
    return keys;
}

} // namespace

int main() {
    glslang::InitializeProcess();
    const fs::path content = ENGINE_CONTENT_DIR;
    const auto engine = reader(content);
    for (const char* inst : {static_cast<const char*>(nullptr), "INSTANCED"}) {
        program("depth", "engine:shaders/depth.vs", "engine:shaders/depth.fs", engine, {}, inst);
        program("shadow", "engine:shaders/shadow.vs", "engine:shaders/shadow.fs", engine, {}, inst);
    }
    program("sky", "engine:shaders/sky.vs", "engine:shaders/sky.fs", engine);
    // The weather (content/weather): rain, snow, the shelter map and the raised snow's height grid, and its material.
    program("rain", "engine:weather/shaders/rain.vs", "engine:weather/shaders/rain.fs", engine);
    program("snow", "engine:weather/shaders/snow.vs", "engine:weather/shaders/snow.fs", engine);
    program("shelter", "engine:weather/shaders/shelter.vs", "engine:weather/shaders/shelter.fs", engine);
    program("snowtop", "engine:weather/shaders/shelter.vs", "engine:weather/shaders/snowtop.fs", engine);
    program("interaction", "engine:shaders/interaction.vs", "engine:shaders/interaction.fs", engine);
    for (const char* inst : {static_cast<const char*>(nullptr), "INSTANCED"}) {
        program("Snow material", "engine:shaders/lit.vs", "engine:shaders/lit.fs", engine, "engine:weather/materials/Snow.material.glsl", inst);
        program("Snow material shadow", "engine:shaders/shadow.vs", "engine:shaders/shadow.fs", engine, "engine:weather/materials/Snow.material.glsl", inst);
        program("Spray material", "engine:shaders/lit.vs", "engine:shaders/lit.fs", engine, "engine:weather/materials/Spray.material.glsl", inst);
    }
    for (const char* pass : {"bloom.fs", "dof.fs", "screenfx.fs", "post.fs", "gi_resolve.fs", "clouds.fs", "clouds_composite.fs", "cloud_shadow.fs"})
        program(pass, "engine:shaders/post.vs", std::string("engine:shaders/") + pass, engine, pass == std::string("post.fs") ? "engine:post/CRT.post.glsl" : "");
    for (const char* pass : {"swaggi_gtao.fs", "swaggi_ao_blur.fs"}) program(pass, "engine:shaders/post.vs", std::string("swaggi:") + pass, engine);
    // Materials: the engine's, the demo project's, the plugins' (each through the lit templates, both variants)
    struct Source { fs::path root; std::string prefix; };
    const std::vector<Source> sources{{content, "engine:"}, {fs::path(ENGINE_SOURCE_DIR) / "projects/Demo/assets", ""},
                                      {fs::path(ENGINE_SOURCE_DIR) / "plugins/Terrain/content", ""}};
    for (const auto& src : sources) {
        const auto read = reader(src.root);
        for (const auto& key : materialKeys(src.root / "materials", src.prefix + "materials/", ".material.glsl"))
            for (const char* inst : {static_cast<const char*>(nullptr), "INSTANCED"}) {
                program(key, "engine:shaders/lit.vs", "engine:shaders/lit.fs", read, key, inst);
                if (const auto text = read(key); text && shader::hasVertexSection(*text)) // its shadow follows its vertex section
                    program(key + " shadow", "engine:shaders/shadow.vs", "engine:shaders/shadow.fs", read, key, inst);
            }
        for (const auto& key : materialKeys(src.root / "post", src.prefix + "post/", ".post.glsl"))
            program(key, "engine:shaders/post.vs", "engine:shaders/post.fs", read, key);
    }
    glslang::FinalizeProcess();
    std::printf("%d passed, %d failed\n", passes, failures);
    return failures ? 1 : 0;
}
