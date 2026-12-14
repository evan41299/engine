// Headless tests for shader preprocessing, driver-log parsing and material parameters.
#include <cstdio>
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

} // namespace

int main() {
    preprocessExpandsIncludesOnceWithLineMarkers();
    parseLogMapsDriverFormats();
    materialParamsFromUniforms();
    if (failures == 0) std::puts("shader tests: all passed");
    return failures == 0 ? 0 : 1;
}
