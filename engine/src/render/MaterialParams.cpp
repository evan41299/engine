#include "engine/render/MaterialParams.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <regex>
#include <sstream>

namespace eng::material {

namespace {

std::string trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

std::vector<std::string> split(std::string_view s, char sep) {
    std::vector<std::string> out;
    std::istringstream in{std::string(s)};
    for (std::string part; std::getline(in, part, sep);) out.push_back(trim(part));
    return out;
}

bool typeOf(const std::string& glsl, ParamType& out) {
    static constexpr std::pair<std::string_view, ParamType> kTypes[]{
        {"float", ParamType::Float}, {"int", ParamType::Int},   {"bool", ParamType::Bool},
        {"vec2", ParamType::Vec2},   {"vec3", ParamType::Vec3}, {"vec4", ParamType::Vec4},
        {"sampler2D", ParamType::Texture}};
    for (auto [name, type] : kTypes)
        if (glsl == name) return out = type, true;
    return false;
}

float number(const std::string& s) {
    try {
        return std::stof(s);
    } catch (...) {
        return 0.0f;
    }
}

/// `0.5`, `2`, `true`, `vec3(1.0)`, `vec3(1, 0.5, 0)` -> value (vecN(x) broadcasts like GLSL)
void parseDefault(const std::string& init, ParamValue& v) {
    if (init.empty()) return;
    if (init == "true" || init == "false") {
        v.v[0] = init == "true" ? 1.0f : 0.0f;
        return;
    }
    const size_t open = init.find('('), close = init.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close < open) {
        v.v[0] = number(init);
        return;
    }
    const auto args = split(std::string_view(init).substr(open + 1, close - open - 1), ',');
    for (int i = 0; i < v.count; ++i)
        v.v[static_cast<size_t>(i)] = args.empty() ? 0.0f : number(args[std::min(static_cast<size_t>(i), args.size() - 1)]);
}

void annotate(std::string_view comment, ParamDesc& d) {
    static const std::regex tag(R"(@(\w+)(?:\(([^)]*)\))?)");
    const std::string text(comment);
    for (std::sregex_iterator it(text.begin(), text.end(), tag), end; it != end; ++it) {
        const std::string key = (*it)[1], arg = (*it)[2];
        if (key == "range") {
            if (const auto r = split(arg, ','); r.size() == 2) d.min = number(r[0]), d.max = number(r[1]);
        } else if (key == "color") {
            d.color = true;
        } else if (key == "label") {
            d.label = trim(arg);
        } else if (key == "enum") {
            d.options = split(arg, ',');
        } else if (key == "default") {
            d.textureDefault = trim(arg);
        } else if (key == "hidden") {
            d.hidden = true;
        }
    }
}

bool endsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

} // namespace

ParamValue ParamValue::of(ParamType t) {
    ParamValue v;
    v.count = static_cast<uint8_t>(std::max(components(t), 1));
    v.isBool = t == ParamType::Bool;
    return v;
}

std::vector<ParamDesc> parse(std::string_view source) {
    static const std::regex uniform(R"(^\s*uniform\s+(?:(?:lowp|mediump|highp)\s+)?(\w+)\s+(\w+)\s*(?:=\s*([^;]*))?;\s*(?://(.*))?$)");
    static const std::regex group(R"(^\s*//\s*@group\(([^)]*)\)\s*$)");
    std::vector<ParamDesc> out;
    std::string currentGroup;
    std::istringstream in{std::string(source)};
    int n = 0;
    for (std::string line; std::getline(in, line);) {
        ++n;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::smatch m;
        if (std::regex_match(line, m, group)) {
            currentGroup = trim(m[1].str());
            continue;
        }
        if (!std::regex_match(line, m, uniform)) continue;
        ParamDesc d;
        if (!typeOf(m[1], d.type)) continue;
        d.name = m[2];
        d.group = currentGroup;
        d.line = n;
        d.value = ParamValue::of(d.type);
        if (d.type == ParamType::Vec4) d.value.v[3] = 1.0f; // colors default opaque
        parseDefault(trim(m[3].str()), d.value);
        annotate(m[4].str(), d);
        if (d.label.empty()) d.label = prettyName(d.name);
        if ((d.type == ParamType::Vec3 || d.type == ParamType::Vec4) && !d.color) {
            std::string lower = d.name;
            for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            d.color = lower.find("color") != std::string::npos || lower.find("tint") != std::string::npos;
        }
        out.push_back(std::move(d));
    }
    return out;
}

std::string prettyName(std::string_view name) {
    std::string out;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (c == '_') {
            if (!out.empty() && out.back() != ' ') out += ' ';
            continue;
        }
        const bool upper = std::isupper(static_cast<unsigned char>(c));
        if (upper && i > 0 && !out.empty() && out.back() != ' ' && !std::isupper(static_cast<unsigned char>(name[i - 1]))) out += ' ';
        out += out.empty() || out.back() == ' ' ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
    }
    return out;
}

float toLinear(float srgb) { return std::pow(std::max(srgb, 0.0f), 2.2f); }

namespace {
std::string normalizedName(std::string_view s) {
    std::string out;
    for (const char c : s)
        if (c != '_') out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
} // namespace

GISurface deriveGI(const std::vector<ParamDesc>& params, const std::function<const ParamValue&(const ParamDesc&)>& value) {
    const auto find = [&](std::initializer_list<std::string_view> names, bool colour) -> const ParamDesc* {
        for (const std::string_view n : names)
            for (const ParamDesc& d : params) {
                const bool isColour = d.type == ParamType::Vec3 || d.type == ParamType::Vec4;
                if ((colour ? isColour : d.type == ParamType::Float) && normalizedName(d.name) == n) return &d;
            }
        return nullptr;
    };
    const auto linearColour = [&](const ParamDesc& d) {
        const ParamValue& v = value(d);
        std::array<float, 3> c{v.v[0], v.v[1], v.v[2]};
        if (d.color)
            for (float& x : c) x = toLinear(x);
        return c;
    };
    GISurface s;
    if (const ParamDesc* a = find({"albedo", "basecolor", "color", "diffuse", "diffusecolor", "maincolor"}, true)) {
        s.albedo = linearColour(*a);
        const ParamDesc* second = find({"secondcolor"}, true);
        const ParamDesc* variation = find({"colorvariation"}, false);
        if (second && variation) {
            const float t = 0.5f * std::clamp(value(*variation).v[0], 0.0f, 1.0f);
            const auto b = linearColour(*second);
            for (int i = 0; i < 3; ++i) s.albedo[static_cast<size_t>(i)] += (b[static_cast<size_t>(i)] - s.albedo[static_cast<size_t>(i)]) * t;
        }
    }
    if (const ParamDesc* e = find({"emissivecolor", "emissive", "emission", "emissioncolor", "glowcolor"}, true)) {
        s.emissive = linearColour(*e);
        const ParamDesc* k = find({"emissivestrength", "emissionstrength", "emissiveintensity", "emissionintensity", "glowstrength", "glow"}, false);
        s.emissiveStrength = k ? std::max(value(*k).v[0], 0.0f) : 1.0f;
        if (const ParamDesc* m = find({"emissivemask"}, false)) // glows only in part of a pattern: about half the surface
            s.emissiveStrength *= 1.0f - 0.5f * std::clamp(value(*m).v[0], 0.0f, 1.0f);
    }
    for (const ParamDesc& d : params)
        if (d.type == ParamType::Bool && normalizedName(d.name) == "multiplytint") s.tinted = value(d).v[0] != 0.0f;
    return s;
}

GISurface giFrom(const GIOverride& o, bool tinted) {
    GISurface s;
    for (size_t i = 0; i < 3; ++i) s.albedo[i] = toLinear(o.albedo[i]), s.emissive[i] = toLinear(o.emissive[i]);
    s.emissiveStrength = std::max(o.emissiveStrength, 0.0f);
    s.tinted = tinted;
    return s;
}

bool isMaterial(std::string_view key) { return endsWith(key, kMaterialExt); }
bool isInstance(std::string_view key) { return endsWith(key, kInstanceExt); }
bool isPost(std::string_view key) { return endsWith(key, kPostExt); }

std::string materialTemplate() {
    return R"(// A material: fill in the Surface for each pixel. Uniforms below are its parameters
// (edit them per instance in the Material panel). See engine:shaders/include/surface.glsl.
#include "engine:shaders/include/noise.glsl"

// @group(Look)
uniform vec3 color = vec3(0.8, 0.5, 0.3);  // @color
uniform float roughness = 0.5;            // @range(0.03,1)
uniform float metallic = 0.0;             // @range(0,1)
uniform float noiseScale = 3.0;           // @range(0.1,20)

void surface(SurfaceInput i, inout Surface s) {
    float n = fbm(i.worldPos * noiseScale, 4);
    s.albedo = color * (0.6 + 0.4 * n) * i.tint.rgb;
    s.roughness = roughness;
    s.metallic = metallic;
}
)";
}

std::string postTemplate() {
    return R"(// A post effect: return each pixel's color. source(uv) reads the image so far (display
// colors, after tonemapping); uniforms are parameters, edited in Project Settings > Rendering > Post Processing.
// Also available: resolution, renderResolution, time, pixel(). See engine:shaders/post.fs.
// Add a line `// @stage(output)` to run at window resolution instead of render resolution.

uniform float strength = 1.0;             // @range(0,1)
uniform vec3 tint = vec3(1.0, 0.9, 0.8);  // @color

vec3 post(vec2 uv) {
    vec3 c = source(uv);
    return mix(c, c * tint, strength);
}
)";
}

} // namespace eng::material
