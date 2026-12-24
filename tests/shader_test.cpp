// Headless tests for shader preprocessing, driver-log parsing and material parameters.
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <map>
#include <string>

#include <engine/render/MaterialParams.hpp>
#include <engine/render/ShaderBuild.hpp>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

using namespace eng;

void preprocessExpandsIncludesOnceWithLineMarkers() {
    const std::map<std::string, std::string> files{
        {"engine:shaders/lit.fs", "// lead comment\n#version 330\n#include \"include/a.glsl\"\nuniform float k = 2.0;\n#pragma material\nvoid main() {}\n"},
        {"engine:shaders/include/a.glsl", "#include \"a.glsl\"\n#include \"../include/b.glsl\"\nfloat a;\n"},
        {"engine:shaders/include/b.glsl", "float b;\n"},
        {"materials/M.material.glsl", "#include \"engine:shaders/include/b.glsl\"\nuniform vec3 c = vec3(1.0);\n"}};
    const shader::Reader read = [&](const std::string& k) -> std::optional<std::string> {
        const auto it = files.find(k);
        return it == files.end() ? std::nullopt : std::optional{it->second};
    };
    const auto es = shader::preprocess("engine:shaders/lit.fs", read, shader::Dialect::Es300, "materials/M.material.glsl");
    check(es.problems.empty(), "no preprocess problems");
    check(es.code.starts_with("#version 300 es\nprecision highp float;"), "ES version + precision first, before comments");
    check(es.files.size() == 4, "each file numbered once (self/duplicate includes skipped)");
    check(has(es.code, "uniform float k;\n") && has(es.code, "uniform vec3 c;\n"), "uniform initializers stripped");
    check(has(es.code, "#line 4 0\n"), "back in the root file at the right line after an include");
    check(es.files[3] == "materials/M.material.glsl", "material spliced at #pragma material");

    const auto gl = shader::preprocess("engine:shaders/lit.fs", read, shader::Dialect::Glsl330);
    check(gl.code.starts_with("#version 330\n"), "desktop version line");
    check(gl.problems.size() == 1, "#pragma material without a material is reported");

    const auto missing = shader::preprocess("materials/M.material.glsl", [](const std::string&) { return std::optional<std::string>{}; },
                                            shader::Dialect::Glsl330);
    check(missing.problems.size() == 1, "missing root reported");
}

void vertexSectionsSplit() {
    const std::map<std::string, std::string> files{
        {"engine:shaders/lit.vs", "#version 330\nstruct Vertex { vec3 worldPos; };\n#pragma vertexhook\nvoid main() {}\n"},
        {"engine:shaders/lit.fs", "#version 330\n#pragma material\nvoid main() {}\n"},
        {"engine:shaders/include/bb.glsl", "void faceCamera(inout Vertex v) {}\n"},
        {"materials/S.material.glsl",
         "uniform float a;\n#pragma vertex\n#include \"engine:shaders/include/bb.glsl\"\nvoid vertex(inout Vertex v) { faceCamera(v); }\n#pragma endvertex\n"
         "void surface() {}\n"},
        {"materials/Plain.material.glsl", "void surface() {}\n"}};
    const shader::Reader read = [&](const std::string& k) -> std::optional<std::string> {
        const auto it = files.find(k);
        return it == files.end() ? std::nullopt : std::optional{it->second};
    };
    const auto vs = shader::preprocess("engine:shaders/lit.vs", read, shader::Dialect::Glsl330, "materials/S.material.glsl");
    const auto fs = shader::preprocess("engine:shaders/lit.fs", read, shader::Dialect::Glsl330, "materials/S.material.glsl");
    check(vs.problems.empty() && fs.problems.empty(), "vertex sections: no problems");
    check(has(vs.code, "#define MATERIAL_VERTEX 1") && has(vs.code, "void vertex(inout Vertex v)") && has(vs.code, "void faceCamera") &&
              !has(vs.code, "void surface()") && !has(vs.code, "uniform float a;"),
          "the vertex template gets only the material's vertex section (and its includes)");
    check(!has(fs.code, "void vertex(") && !has(fs.code, "faceCamera") && has(fs.code, "void surface()") && has(fs.code, "uniform float a;"),
          "the fragment template gets everything else");
    const auto plain = shader::preprocess("engine:shaders/lit.vs", read, shader::Dialect::Glsl330, "materials/Plain.material.glsl");
    check(!has(plain.code, "MATERIAL_VERTEX") && !has(plain.code, "void surface()"), "materials without one leave the vertex template alone");
    check(shader::hasVertexSection(files.at("materials/S.material.glsl")) && !shader::hasVertexSection(files.at("materials/Plain.material.glsl")),
          "hasVertexSection");
}

void parseLogMapsDriverFormats() {
    const std::vector<std::string> files{"lit.fs", "include/noise.glsl", "materials/Rock.material.glsl"};
    const auto d = shader::parseLog("2:14(7): error: `nope' undeclared\n"
                                    "2:14(7): error: no matching function; candidates are:\n"
                                    "2:14(7): error:    float max(float, float)\n"
                                    "1(30) : warning C7050: \"x\" might be used uninitialized\n"
                                    "ERROR: 2:9: 'y' : undeclared identifier\n"
                                    "something else\n",
                                    files);
    check(d.size() == 5, "five diagnostics (continuation merged)");
    check(d[0].file == "materials/Rock.material.glsl" && d[0].line == 14 && d[0].error, "Mesa format");
    check(has(d[1].message, "float max"), "Mesa continuation lines appended");
    check(d[2].file == "include/noise.glsl" && d[2].line == 30 && !d[2].error, "NVIDIA format");
    check(d[3].file == "materials/Rock.material.glsl" && d[3].line == 9, "ANGLE/AMD format");
    check(d[4].file.empty() && d[4].line == 0, "unparsed line kept");
    check(shader::lint("k", "float a = 1;\nfloat b = 1.0;\n").size() == 1, "int literal into float flagged for WebGL2");
    check(shader::resolveInclude("engine:shaders/a/b.glsl", "../c.glsl") == "engine:shaders/c.glsl", "relative include in engine content");
    check(shader::resolveInclude("materials/x.glsl", "lib/y.glsl") == "materials/lib/y.glsl", "relative include in project");
}

void materialParamsFromUniforms() {
    const auto params = material::parse("// @group(Look)\n"
                                        "uniform vec3 baseColor = vec3(0.5, 0.25, 1.0); // @color\n"
                                        "uniform float roughness = 0.4; // @range(0.03, 1) @label(Rough)\n"
                                        "uniform int mode = 1; // @enum(A, B, C)\n"
                                        "uniform bool glow = true;\n"
                                        "// @group(Maps)\n"
                                        "uniform sampler2D mask; // @default(black)\n"
                                        "uniform vec4 tintColor = vec4(0.2);\n"
                                        "uniform mat4 skipped;\n"
                                        "uniform float secret = 1.0; // @hidden\n");
    check(params.size() == 7, "seven params (mat4 skipped)");
    check(params[0].color && params[0].group == "Look" && params[0].value.v[1] == 0.25f && params[0].value.count == 3, "vec3 color");
    check(params[1].hasRange() && params[1].max == 1.0f && params[1].label == "Rough" && params[1].value.v[0] == 0.4f, "float range/label");
    check(params[2].options.size() == 3 && params[2].options[1] == "B" && params[2].value.v[0] == 1.0f, "enum");
    check(params[3].value.isBool && params[3].value.v[0] == 1.0f && params[3].label == "Glow", "bool");
    check(params[4].type == material::ParamType::Texture && params[4].textureDefault == "black" && params[4].group == "Maps", "texture");
    check(params[5].color && params[5].value.v[3] == 0.2f, "vec4(x) broadcasts; 'Color' in the name means color");
    check(params[6].hidden, "hidden");
    check(material::prettyName("roughnessScale") == "Roughness Scale" && material::prettyName("ao_strength") == "Ao Strength", "pretty names");
    check(material::isInstance("a/b.mat.json") && material::isMaterial("engine:x.material.glsl") && !material::isMaterial("x.glsl"), "kinds");
    check(!material::parse(material::materialTemplate()).empty(), "template has parameters");
}

// What GI sees on a material: derived from its parameters, or an instance's own colours.
void giSurfaceFromParameters() {
    const auto params = material::parse(R"(
uniform vec3 baseColor = vec3(0.5, 0.5, 0.5);   // @color
uniform vec3 secondColor = vec3(0.0, 0.0, 0.0); // @color
uniform float colorVariation = 1.0;
uniform bool multiplyTint = false;
uniform vec3 emissiveColor = vec3(1.0, 0.5, 0.0); // @color
uniform float emissiveStrength = 4.0;
uniform float emissiveMask = 1.0;
)");
    const auto defaults = [](const material::ParamDesc& d) -> const material::ParamValue& { return d.value; };
    const material::GISurface s = material::deriveGI(params, defaults);
    const float half = material::toLinear(0.5f);
    check(std::abs(s.albedo[0] - half * 0.5f) < 1e-5f, "albedo: base colour, linear, mixed halfway to the second colour by variation");
    check(!s.tinted, "multiplyTint = false: not tinted");
    check(s.emissive[0] == 1.0f && std::abs(s.emissive[1] - half) < 1e-5f && s.emissiveStrength == 2.0f, "emission: colour x strength, halved by the mask");

    std::unordered_map<std::string, material::ParamValue> overrides;
    material::ParamValue red = material::ParamValue::of(material::ParamType::Vec3);
    red.v = {1, 0, 0, 0};
    overrides["baseColor"] = red;
    const auto withOverrides = [&](const material::ParamDesc& d) -> const material::ParamValue& {
        const auto it = overrides.find(d.name);
        return it == overrides.end() ? d.value : it->second;
    };
    check(material::deriveGI(params, withOverrides).albedo[0] == 0.5f, "instance overrides feed the derivation");

    const auto glow = material::parse("uniform vec3 glowColor = vec3(0.2, 0.9, 1.0); // @color\nuniform float glow = 4.0;\n");
    const material::GISurface g = material::deriveGI(glow, defaults);
    check(g.emissiveStrength == 4.0f && g.albedo[0] == 0.8f && g.tinted, "glowColor x glow; no albedo parameter = 0.8 grey; tinted by default");

    const material::GISurface none = material::deriveGI({}, defaults);
    check(none.emissiveStrength == 0.0f && none.albedo[1] == 0.8f, "no parameters: grey, no glow");

    material::GIOverride o;
    o.custom = true;
    o.albedo = {1.0f, 0.5f, 0.0f};
    o.emissiveStrength = 3.0f;
    const material::GISurface c = material::giFrom(o, false);
    check(c.albedo[0] == 1.0f && std::abs(c.albedo[1] - half) < 1e-5f && c.emissiveStrength == 3.0f && !c.tinted, "custom colours: sRGB to linear");
}

} // namespace

// GLSL 4.50 sources: what each dialect gets.
void dialectsFrom450() {
    const std::map<std::string, std::string> files{
        {"s.vs", "#version 450\nlayout(location = 0) in vec3 vertexPosition;\nlayout(location = 3) out vec2 uv;\n"
                 "layout(std140, binding = 0) uniform Frame { mat4 viewProj; };\nvoid main() { int i = gl_VertexIndex; int gl_VertexIndexed = 1; }\n"},
        {"s.fs", "#version 450\nlayout(location = 3) flat in vec2 uv;\nlayout(location = 0) out vec4 color;\n"
                 "layout(binding = 5) uniform sampler2D tex;\nlayout(set = 0, binding = 0, std140) uniform Frame { mat4 viewProj; };\nvoid main() {}\n"},
        {"old.vs", "#version 330\nvoid main() { int i = gl_VertexID + gl_InstanceID; }\n"}};
    const shader::Reader read = [&](const std::string& k) -> std::optional<std::string> {
        const auto it = files.find(k);
        return it == files.end() ? std::nullopt : std::optional{it->second};
    };
    const auto vs = shader::preprocess("s.vs", read, shader::Dialect::Glsl330);
    const auto fs = shader::preprocess("s.fs", read, shader::Dialect::Es300);
    check(has(vs.code, "#version 330\n") && has(vs.code, "layout(location = 0) in vec3 vertexPosition;"), "GL: vertex inputs keep their locations");
    check(has(vs.code, "\nout vec2 uv;") && has(fs.code, "\nflat in vec2 uv;"), "GL: varyings lose theirs (GL 3.3 can't take them)");
    check(has(fs.code, "layout(location = 0) out vec4 color;"), "GL: fragment outputs keep theirs");
    check(has(vs.code, "layout(std140) uniform Frame {") && has(fs.code, "layout(std140) uniform Frame {"), "GL: block bindings (and sets) leave the layout");
    check(has(fs.code, "\nuniform sampler2D tex;"), "GL: sampler bindings leave theirs");
    check(has(vs.code, "int i = gl_VertexID;") && has(vs.code, "int gl_VertexIndexed"), "GL: gl_VertexIndex -> gl_VertexID, whole words only");
    const auto all = shader::bindings(vs, fs);
    check(all.size() == 2 && all[0].name == "Frame" && all[0].block && all[0].slot == 0 && all[1].name == "tex" && !all[1].block && all[1].slot == 5,
          "GL: the bindings come back for the backend (each name once)");
    const auto vk = shader::preprocess("s.vs", read, shader::Dialect::Vulkan450);
    check(vk.code.starts_with("#version 450\n") && has(vk.code, "layout(location = 3) out vec2 uv;") && has(vk.code, "binding = 0") && vk.bindings.empty(),
          "Vulkan: the source as written");
    const auto old = shader::preprocess("old.vs", read, shader::Dialect::Vulkan450);
    check(has(old.code, "gl_VertexIndex + gl_InstanceIndex"), "Vulkan: 330 files get the Vulkan built-ins");
}

int main() {
    dialectsFrom450();
    vertexSectionsSplit();
    giSurfaceFromParameters();
    preprocessExpandsIncludesOnceWithLineMarkers();
    parseLogMapsDriverFormats();
    materialParamsFromUniforms();
    if (failures == 0) std::puts("shader tests: all passed");
    return failures == 0 ? 0 : 1;
}
