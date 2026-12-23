#include "engine/render/MaterialLibrary.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>
#include <raymath.h>
#include <rlgl.h>

#include "engine/core/Log.hpp"
#include "engine/render/Instancing.hpp"
#include "engine/render/ParamJson.hpp"

namespace eng {

using json = nlohmann::json;
using material::ParamType;
using material::ParamValue;
namespace fs = std::filesystem;

namespace {

// Material map slots raylib binds as 2D textures (7..9 are cubemap slots); 11 is the shadow map.
constexpr std::array<int, 8> kTextureSlots{0, 1, 2, 3, 4, 5, 6, 10};
constexpr int kShadowSlot = 11;
// The GI probe atlas: a texture unit past raylib's material maps (0..11), so DrawMesh never touches it.
constexpr int kGIUnit = 12;
// Half-res GI on 7..9 (raylib's cubemap slots: our materials never use them, so DrawMesh leaves them
// alone) and the prepass normals on 13; GL 3.3 guarantees units 0..15.
constexpr std::array<int, 3> kGIBufferUnits{7, 8, 9};
constexpr int kGINormalUnit = 13;
constexpr int kAOUnit = 14; // contact shadows
constexpr int kReflectionUnit = 15; // planar reflection
constexpr std::array<const char*, kGlobalCount> kGlobals{
    "viewPos",      "lightDir",     "lightColor",   "ambientSky",   "ambientGround", "fogColor",     "fogDensity",
    "exposure",     "time",         "viewForward",  "shadowCount",  "shadowAtlas",   "shadowSplits", "shadowTexels",
    "shadowParams", "shadowMap",    "shadowMatrix[0]", "shadowMatrix[1]", "shadowMatrix[2]", "shadowMatrix[3]",
    "shadowMatrix[4]", "shadowFar", "hdrOutput",
    "giEnabled", "giIntensity", "swaggiAtlas", "swaggiLevelCount", "swaggiProbeDim", "swaggiLevelSpacing", "swaggiLevelBase",
    "swaggiLatticeOffset", "swaggiLevelFade", "swaggiNormalBias", "swaggiVisMargin", "pointLightCount", "pointLightPos", "pointLightColor", "pointLightSpot", "pointLightFn",
    "giBufferEnabled", "giBuffer0", "giBuffer1", "giBuffer2", "giNormals", "giFocus", "sceneDepthEnabled",
    "aoEnabled", "aoBuffer", "aoScale", "aoMultiBounce",
    "reflectionEnabled", "reflectionMap", "reflectionVP", "reflectionParams", "reflectionPlane",
    "blobCount", "blobCenter", "blobSize", "blobParams", "blobDir", "lodFade", "viewMode", "lodLevel", "viewProj"};
enum Global {
    ViewPos, LightDir, LightColor, AmbientSky, AmbientGround, FogColor, FogDensity, Exposure, Time, ViewForward,
    ShadowCount, ShadowAtlas, ShadowSplits, ShadowTexels, ShadowParams, ShadowMap, ShadowMatrix0,
    ShadowFar = ShadowMatrix0 + 5, HdrOutput,
    GIEnabled, GIIntensity, SwaggiAtlas, SwaggiLevelCount, SwaggiProbeDim, SwaggiLevelSpacing, SwaggiLevelBase, SwaggiLatticeOffset,
    SwaggiLevelFade, SwaggiNormalBias, SwaggiVisMargin, PointLightCount, PointLightPos, PointLightColor, PointLightSpot, PointLightFn, GIBufferEnabled, GIBuffer0, GIBuffer1, GIBuffer2, GINormals, GIFocus, SceneDepthEnabled, AOEnabled, AOBuffer, AOScale, AOMultiBounce,
    ReflectionEnabled, ReflectionMap, ReflectionVP, ReflectionParams, ReflectionPlane,
    BlobCount, BlobCenter, BlobSize, BlobParams, BlobDir, LodFade, ViewModeG, LodLevel, ViewProj, GlobalEnd
};
static_assert(GlobalEnd == kGlobalCount);
constexpr double kPollInterval = 0.5;
constexpr int kMaxMaps = 12; // raylib MAX_MATERIAL_MAPS (config.h, not public)

fs::file_time_type stampOf(const fs::path& p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    return ec ? fs::file_time_type{} : t;
}

Vector3 linear(Color c, float k) {
    return {material::toLinear(c.r / 255.0f) * k, material::toLinear(c.g / 255.0f) * k, material::toLinear(c.b / 255.0f) * k};
}

} // namespace

void unloadProgram(MaterialProgram& p) {
    if (p.valid) UnloadShader(p.shader);
    p.valid = false;
    if (p.instanced) unloadProgram(*p.instanced);
}

void releaseEngineTextureUnits() {
    for (const int unit : {kGIBufferUnits[0], kGIBufferUnits[1], kGIBufferUnits[2], kGIUnit, kGINormalUnit, kAOUnit, kReflectionUnit}) {
        rlActiveTextureSlot(unit);
        rlDisableTexture();
    }
    rlActiveTextureSlot(0);
}

MaterialLibrary::MaterialLibrary(AssetManager& assets) : assets_(assets), generation_(assets.generation()) {}

MaterialLibrary::~MaterialLibrary() {
    for (auto& [key, p] : programs_) unloadProgram(*p);
    for (auto& [name, t] : fallbacks_) UnloadTexture(t);
    if (scratch_.maps) MemFree(scratch_.maps); // textures/shader belong to others
}

std::optional<std::string> MaterialLibrary::read(std::string_view key) const {
    std::ifstream in(assets_.path(key), std::ios::binary);
    if (!in) return std::nullopt;
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void MaterialLibrary::checkGeneration() {
    if (assets_.generation() == generation_) return;
    generation_ = assets_.generation();
    instances_.clear(); // their textures were unloaded with the old root
    std::erase_if(programs_, [](auto& kv) {
        kv.second->boundInstance = nullptr; // instances are gone (and their addresses may be reused)
        if (kv.first.starts_with("engine:")) return false;
        unloadProgram(*kv.second);
        return true;
    });
}

MaterialProgram& MaterialLibrary::program(std::string_view materialKey) {
    checkGeneration();
    const std::string key(materialKey);
    if (const auto it = programs_.find(key); it != programs_.end()) return *it->second;
    auto& p = *programs_.emplace(key, std::make_unique<MaterialProgram>()).first->second;
    p.key = key;
    return compileInto(p, {});
}

const std::vector<shader::Diagnostic>& MaterialLibrary::compile(std::string_view materialKey, const std::optional<std::string>& source) {
    auto& p = program(materialKey); // compiles from disk if new; cheap enough to then redo
    std::unordered_map<std::string, std::string> overlay;
    if (source) overlay.emplace(p.key, *source);
    return compileInto(p, overlay).diagnostics;
}

std::vector<shader::Diagnostic> MaterialLibrary::compileDependents(std::string_view fileKey, const std::optional<std::string>& source) {
    const std::string key(fileKey);
    std::unordered_map<std::string, std::string> overlay;
    if (source) overlay.emplace(key, *source);
    std::vector<shader::Diagnostic> out;
    for (auto& [k, p] : programs_) {
        if (std::ranges::find(p->files, key) == p->files.end()) continue;
        for (auto& d : compileInto(*p, overlay).diagnostics) {
            const bool dup = std::ranges::any_of(out, [&](auto& o) { return o.line == d.line && o.message == d.message; });
            if (d.file == key && !dup) out.push_back(d);
        }
    }
    return out;
}

std::vector<const MaterialProgram*> MaterialLibrary::programs() const {
    std::vector<const MaterialProgram*> out;
    for (auto& [k, p] : programs_) out.push_back(p.get());
    std::ranges::sort(out, {}, &MaterialProgram::key);
    return out;
}

MaterialProgram& MaterialLibrary::compileInto(MaterialProgram& p, const std::unordered_map<std::string, std::string>& overlay) {
    const shader::Reader reader = [&](const std::string& k) -> std::optional<std::string> {
        if (const auto it = overlay.find(k); it != overlay.end()) return it->second;
        return read(k);
    };
    const auto dialect = shader::native();
    const bool post = material::isPost(p.key); // post effects go into the full-screen template instead
    auto vs = shader::preprocess(std::string(post ? kPostVertexTemplate : kVertexTemplate), reader, dialect, post ? std::string() : p.key);
    auto fsb = shader::preprocess(std::string(post ? kPostFragmentTemplate : kFragmentTemplate), reader, dialect, p.key);
    if (p.instancedVariant) vs.code = withDefine(std::move(vs.code), "INSTANCED"), fsb.code = withDefine(std::move(fsb.code), "INSTANCED");

    p.diagnostics = vs.problems;
    p.diagnostics.insert(p.diagnostics.end(), fsb.problems.begin(), fsb.problems.end());
    const auto source = reader(p.key);
    if (source) std::ranges::move(shader::lint(p.key, *source), std::back_inserter(p.diagnostics));

    // Watch every file it was built from, even when this attempt fails, so fixing any retries.
    p.files = fsb.files;
    for (auto& f : vs.files)
        if (std::ranges::find(p.files, f) == p.files.end()) p.files.push_back(f);
    p.stamps.clear();
    for (auto& f : p.files) p.stamps.push_back(stampOf(assets_.path(f)));

    const auto hasError = [&] { return std::ranges::any_of(p.diagnostics, &shader::Diagnostic::error); };
    Shader sh{};
    bool ok = !hasError();
    if (ok) {
        log::Capture capture;
        sh = LoadShaderFromMemory(vs.code.c_str(), fsb.code.c_str());
        const std::vector<std::string>* files = &fsb.files;
        for (const auto& m : capture.messages()) {
            if (m.find("Failed to compile vertex") != std::string::npos) files = &vs.files;
            if (m.find("Failed to compile fragment") != std::string::npos) files = &fsb.files;
            for (const std::string_view tag : {"Compile error: ", "Link error: "})
                if (const size_t at = m.find(tag); at != std::string::npos)
                    std::ranges::move(shader::parseLog(std::string_view(m).substr(at + tag.size()), *files),
                                      std::back_inserter(p.diagnostics));
        }
        ok = sh.id != 0 && sh.id != rlGetShaderIdDefault();
        if (!ok && !hasError()) p.diagnostics.push_back({p.key, 0, true, "The shader didn't compile (details in the Log)"});
    }

    p.failed = !ok;
    if (!ok) {
        TraceLog(LOG_WARNING, "MATERIAL: '%s'%s failed to compile%s", p.key.c_str(), p.instancedVariant ? " (instanced)" : "",
                 p.valid && !p.instancedVariant ? ", keeping the last working version" : (p.instancedVariant ? ": drawing it without instancing" : ""));
        return p;
    }

    if (p.valid) UnloadShader(p.shader);
    p.shader = sh;
    p.valid = true;
    p.params = source ? material::parse(*source) : std::vector<material::ParamDesc>{};
    // Kept out of the depth prepass: what it draws isn't the mesh's own shape (cut-outs, or vertices the
    // material moves: the prepass would draw where the mesh was).
    p.clips = source && (source->find("alphaClip") != std::string::npos || source->find("discard") != std::string::npos ||
                         shader::hasVertexSection(*source));
    p.blend = source ? shader::blendOf(*source) : shader::Blend::Opaque;
    p.clips = p.clips || p.blend != shader::Blend::Opaque;
    p.locs.assign(p.params.size(), -1);
    p.slots.assign(p.params.size(), -1);
    for (int i = 0; i < kMaxMaps; ++i) p.shader.locs[SHADER_LOC_MAP_DIFFUSE + i] = -1;
    // A post effect's slot 0 is the image so far (raylib binds it as texture0 when drawing).
    if (post) p.shader.locs[SHADER_LOC_MAP_DIFFUSE] = GetShaderLocation(p.shader, "texture0");
    size_t nextSlot = post ? 1 : 0;
    const size_t maxSlots = post ? kPostTextures + 1 : kTextureSlots.size();
    for (size_t i = 0; i < p.params.size(); ++i) {
        p.locs[i] = GetShaderLocation(p.shader, p.params[i].name.c_str());
        if (p.params[i].type != ParamType::Texture || p.locs[i] < 0) continue;
        if (nextSlot == maxSlots) {
            p.diagnostics.push_back({p.key, p.params[i].line, false, post ? "Too many textures: only 2 per post effect" : "Too many textures: only 8 per material"});
            continue;
        }
        p.slots[i] = kTextureSlots[nextSlot++];
        p.shader.locs[SHADER_LOC_MAP_DIFFUSE + p.slots[i]] = p.locs[i];
    }
    for (size_t g = 0; g < kGlobals.size(); ++g) p.globals[g] = GetShaderLocation(p.shader, kGlobals[g]);
    p.shader.locs[SHADER_LOC_MAP_DIFFUSE + kShadowSlot] = p.globals[ShadowMap]; // raylib binds it with the maps
    p.boundInstance = nullptr;
    p.boundFrame = 0;
    ++p.revision;
    TraceLog(LOG_INFO, "MATERIAL: compiled '%s'%s (%zu parameters)", p.key.c_str(), p.instancedVariant ? " (instanced)" : "", p.params.size());
    return p;
}

MaterialInstance* MaterialLibrary::instance(std::string_view key) {
    checkGeneration();
    const std::string k(key);
    if (const auto it = instances_.find(k); it != instances_.end()) return it->second.get();
    auto inst = std::make_unique<MaterialInstance>();
    inst->key = k;
    if (material::isMaterial(k)) inst->material = k;
    else if (!k.empty() && !loadInstance(*inst)) inst.reset(); // remembered as missing until poll()
    return instances_.emplace(k, std::move(inst)).first->second.get();
}

bool MaterialLibrary::loadInstance(MaterialInstance& inst) {
    if (!material::isInstance(inst.key)) return false;
    const auto text = read(inst.key);
    if (!text) return false;
    const json j = json::parse(*text, nullptr, false);
    if (!j.is_object()) {
        TraceLog(LOG_WARNING, "MATERIAL: '%s' isn't valid JSON", inst.key.c_str());
        return false;
    }
    inst.material = j.value("material", std::string(material::kDefaultMaterial));
    inst.gi = {};
    if (const auto g = j.find("gi"); g != j.end() && g->is_object()) {
        const auto rgb = [&](const char* k, std::array<float, 3> fallback) {
            const auto it = g->find(k);
            if (it == g->end() || !it->is_array() || it->size() < 3) return fallback;
            return std::array<float, 3>{(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>()};
        };
        inst.gi.custom = g->value("custom", false);
        inst.gi.albedo = rgb("albedo", inst.gi.albedo);
        inst.gi.emissive = rgb("emissive", inst.gi.emissive);
        inst.gi.emissiveStrength = g->value("emissiveStrength", 0.0f);
    }
    inst.overrides.clear();
    if (const auto it = j.find("params"); it != j.end() && it->is_object())
        for (const auto& [name, value] : it->items()) inst.overrides[name] = material::paramFromJson(value);
    inst.stamp = stampOf(assets_.path(inst.key));
    inst.dirty = false;
    ++inst.revision;
    return true;
}

bool MaterialLibrary::save(MaterialInstance& inst) {
    if (!material::isInstance(inst.key)) return false;
    json params = json::object();
    for (const auto& [name, value] : inst.overrides) params[name] = material::paramToJson(value);
    json j{{"material", inst.material}, {"params", params}};
    if (inst.gi != material::GIOverride{})
        j["gi"] = {{"custom", inst.gi.custom}, {"albedo", inst.gi.albedo}, {"emissive", inst.gi.emissive}, {"emissiveStrength", inst.gi.emissiveStrength}};
    const fs::path path = assets_.path(inst.key);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!(out << j.dump(2) << '\n')) return false;
    out.close();
    inst.stamp = stampOf(path);
    inst.dirty = false;
    return true;
}

bool MaterialLibrary::createInstance(std::string_view key, std::string_view materialKey) {
    const fs::path path = assets_.path(key);
    std::error_code ec;
    if (!material::isInstance(key) || fs::exists(path, ec)) return false;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    out << json{{"material", materialKey}, {"params", json::object()}}.dump(2) << '\n';
    instances_.erase(std::string(key)); // forget a cached "missing"
    return static_cast<bool>(out);
}

material::GISurface MaterialLibrary::derivedGISurface(std::string_view instanceKey) {
    MaterialInstance* inst = instance(instanceKey);
    if (!inst) inst = instance("");
    MaterialProgram& p = program(inst->material);
    return material::deriveGI(p.params, [&](const material::ParamDesc& d) -> const ParamValue& { return inst->value(d); });
}

material::GISurface MaterialLibrary::giSurface(std::string_view instanceKey) {
    const material::GISurface derived = derivedGISurface(instanceKey);
    const MaterialInstance* inst = instance(instanceKey);
    return inst && inst->gi.custom ? material::giFrom(inst->gi, derived.tinted) : derived;
}

void MaterialLibrary::poll() {
    checkGeneration();
    const double now = GetTime();
    if (now < nextPoll_) return;
    nextPoll_ = now + kPollInterval;

    std::vector<std::string> stale;
    for (auto& [key, p] : programs_)
        for (size_t i = 0; i < p->files.size(); ++i)
            if (stampOf(assets_.path(p->files[i])) != p->stamps[i]) {
                stale.push_back(key);
                break;
            }
    for (auto& key : stale) compileInto(*programs_[key], {});

    std::erase_if(instances_, [](auto& kv) { return kv.second == nullptr; }); // retry missing ones
    for (auto& [key, inst] : instances_)
        if (material::isInstance(key) && !inst->dirty && stampOf(assets_.path(key)) != inst->stamp) loadInstance(*inst);
}

void MaterialLibrary::setEnvironment(const Environment& env) noexcept {
    env_ = env;
    ++frame_; // re-upload globals
}

void MaterialLibrary::setBlobShadows(const BlobFrame& blobs) noexcept {
    blobs_ = blobs;
    ++frame_; // per-frame globals: programs re-upload
}

void MaterialLibrary::setReflection(const ReflectionFrame* reflection) noexcept {
    const unsigned texture = reflection ? reflection->texture : 0;
    if (!texture && !reflection_.texture) return; // none before, none now: the usual case, nothing to re-upload
    if (reflection && texture == reflection_.texture && reflection->normal.x == reflection_.normal.x &&
        reflection->normal.y == reflection_.normal.y && reflection->normal.z == reflection_.normal.z && reflection->strength == reflection_.strength)
        return; // same plane (draws are sorted by material, so runs of one floor's meshes stay bound)
    reflection_ = reflection ? *reflection : ReflectionFrame{};
    ++reflectionSerial_;
}

void MaterialLibrary::beginFrame(Vector3 viewPos, Vector3 viewForward, float time) noexcept {
    if (assets_.textureRevision() != textureRevision_) { // a texture was swapped for a new one: bind it again
        textureRevision_ = assets_.textureRevision();
        for (auto& [key, inst] : instances_) ++inst->revision;
    }
    viewPos_ = viewPos;
    viewForward_ = Vector3Normalize(viewForward);
    time_ = time;
    shadows_ = {};
    gi_ = {};
    giBuffer_ = {};
    sceneDepth_ = 0;
    ao_ = {};
    reflection_ = {};
    blobs_.count = 0;
    lodFade_ = lodLevel_ = 0.0f;
    ++reflectionSerial_;
    pointCount_ = 0;
    hdr_ = false;
    ++frame_;
}

void MaterialLibrary::setContactShadows(const AOFrame& ao) noexcept {
    ao_ = ao;
    ++frame_;
}

void MaterialLibrary::setGIBuffer(const GIBuffer& buffer) noexcept {
    giBuffer_ = buffer;
    ++frame_;
}

void MaterialLibrary::setSceneDepth(unsigned gbuffer) noexcept {
    sceneDepth_ = gbuffer;
    ++frame_;
}

Vector2 MaterialLibrary::reflectivity(std::string_view instanceKey) {
    MaterialInstance* inst = instance(instanceKey);
    if (!inst) inst = instance("");
    Vector2 r{0.6f, 0.0f};
    for (const material::ParamDesc& d : program(inst->material).params)
        if (d.type == material::ParamType::Float && (d.name == "roughness" || d.name == "metallic"))
            (d.name == "roughness" ? r.x : r.y) = inst->value(d).v[0];
    return r;
}

void MaterialLibrary::setPointLights(const std::vector<PointLight>& lights) noexcept {
    pointCount_ = static_cast<int>(std::min(lights.size(), pointPos_.size()));
    for (int i = 0; i < pointCount_; ++i) {
        const PointLight& l = lights[static_cast<size_t>(i)];
        pointPos_[static_cast<size_t>(i)] = {l.position.x, l.position.y, l.position.z, l.radius};
        pointColor_[static_cast<size_t>(i)] = {l.color.x, l.color.y, l.color.z, l.range};
        pointSpot_[static_cast<size_t>(i)] = {l.direction.x, l.direction.y, l.direction.z, l.cosOuter};
        // The pattern's number with its intensity in the fraction (0..0.9): one vec4 per light.
        pointFn_[static_cast<size_t>(i)] = {l.cosInner, static_cast<float>(l.pattern) + std::clamp(l.patternIntensity, 0.0f, 1.0f) * 0.9f, l.patternScale, l.patternSpeed};
    }
    ++frame_;
}

void MaterialLibrary::setGI(const GIFrame& frame) noexcept {
    gi_ = frame;
    ++frame_;
}

void MaterialLibrary::setHdrOutput(bool hdr) noexcept {
    hdr_ = hdr;
    ++frame_;
}

MaterialProgram* MaterialLibrary::post(std::string_view effectKey, MaterialInstance& inst) {
    MaterialProgram& p = program(effectKey);
    if (!p.valid) return nullptr;
    if (p.boundInstance != &inst || p.boundRevision != inst.revision) {
        upload(p, inst);
        p.boundInstance = &inst;
        p.boundRevision = inst.revision;
    }
    return &p;
}

void MaterialLibrary::setShadows(const ShadowFrame& frame) noexcept {
    shadows_ = frame;
    ++frame_;
}

Texture2D MaterialLibrary::fallback(const std::string& name) {
    if (const auto it = fallbacks_.find(name); it != fallbacks_.end()) return it->second;
    const Color c = name == "black" ? BLACK : name == "gray" ? Color{128, 128, 128, 255} : name == "normal" ? Color{128, 128, 255, 255} : WHITE;
    Image img = GenImageColor(1, 1, c);
    const Texture2D t = LoadTextureFromImage(img);
    UnloadImage(img);
    return fallbacks_[name] = t;
}

void MaterialLibrary::upload(MaterialProgram& p, MaterialInstance& inst) {
    inst.textures.clear();
    for (size_t i = 0; i < p.params.size(); ++i) {
        const auto& d = p.params[i];
        const ParamValue& v = inst.value(d);
        const int loc = p.locs[i];
        if (d.type == ParamType::Texture) {
            if (p.slots[i] < 0) continue;
            Texture2D t{};
            if (!v.texture.empty())
                if (const Texture2D* tex = assets_.get(assets_.texture(v.texture))) t = *tex;
            inst.textures.emplace_back(p.slots[i], t.id ? t : fallback(d.textureDefault));
            continue;
        }
        if (loc < 0) continue;
        switch (d.type) {
        case ParamType::Float: SetShaderValue(p.shader, loc, v.v.data(), SHADER_UNIFORM_FLOAT); break;
        case ParamType::Int:
        case ParamType::Bool: {
            const int x = static_cast<int>(std::lround(v.v[0]));
            SetShaderValue(p.shader, loc, &x, SHADER_UNIFORM_INT);
            break;
        }
        default: {
            std::array<float, 4> f = v.v;
            if (d.color)
                for (int c = 0; c < 3; ++c) f[c] = material::toLinear(f[c]);
            const int type = d.type == ParamType::Vec2 ? SHADER_UNIFORM_VEC2 : d.type == ParamType::Vec3 ? SHADER_UNIFORM_VEC3 : SHADER_UNIFORM_VEC4;
            SetShaderValue(p.shader, loc, f.data(), type);
        }
        }
    }
}

bool MaterialLibrary::twoSided(std::string_view instanceKey) {
    MaterialInstance* inst = instance(instanceKey);
    if (!inst) inst = instance("");
    for (const material::ParamDesc& d : program(inst->material).params)
        if (d.type == material::ParamType::Bool && d.name == "twoSided") return inst->value(d).v[0] != 0.0f;
    return false;
}

bool MaterialLibrary::opaque(std::string_view instanceKey) {
    MaterialInstance* inst = instance(instanceKey);
    if (!inst) inst = instance("");
    const MaterialProgram& p = program(inst->material);
    return !p.valid || !p.clips; // a broken one draws with MasterLit (opaque)
}

shader::Blend MaterialLibrary::blend(std::string_view instanceKey) {
    MaterialInstance* inst = nullptr;
    return resolve(instanceKey, inst).blend;
}

MaterialProgram& MaterialLibrary::resolve(std::string_view instanceKey, MaterialInstance*& inst) {
    inst = instance(instanceKey);
    if (!inst) inst = instance("");
    MaterialProgram* p = &program(inst->material);
    return p->valid ? *p : program(material::kDefaultMaterial);
}

MaterialProgram* MaterialLibrary::variant(MaterialProgram& p) {
    if (!p.valid) return nullptr;
    if (!p.instanced || p.instancedFrom != p.revision) { // first use, or the material was recompiled
        if (!p.instanced) p.instanced = std::make_unique<MaterialProgram>();
        MaterialProgram& v = *p.instanced;
        v.key = p.key;
        v.instancedVariant = true;
        if (v.valid) UnloadShader(v.shader), v.valid = false; // no stale fallback: a broken variant means ordinary draws
        compileInto(v, {});
        p.instancedFrom = p.revision;
    }
    return p.instanced->valid ? p.instanced.get() : nullptr;
}

bool MaterialLibrary::instanceable(std::string_view instanceKey) {
    MaterialInstance* inst = nullptr;
    return variant(resolve(instanceKey, inst)) != nullptr;
}

const Material& MaterialLibrary::bind(std::string_view instanceKey, Color tint, bool instanced) {
    if (!scratch_.maps) scratch_ = LoadMaterialDefault();
    MaterialInstance* inst = nullptr;
    MaterialProgram* p = &resolve(instanceKey, inst);
    if (instanced)
        if (MaterialProgram* v = variant(*p)) p = v;

    for (int i = 0; i < kMaxMaps; ++i) scratch_.maps[i].texture = Texture2D{};
    scratch_.maps[MATERIAL_MAP_DIFFUSE].texture = {rlGetTextureIdDefault(), 1, 1, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    scratch_.maps[MATERIAL_MAP_DIFFUSE].color = tint;
    if (!p->valid) { // even MasterLit is broken: raylib's unlit shader keeps things visible
        scratch_.shader = {rlGetShaderIdDefault(), rlGetShaderLocsDefault()};
        return scratch_;
    }
    scratch_.shader = p->shader;

    if (p->boundFrame != frame_) {
        const auto set = [&](Global g, const void* v, int type) {
            if (p->globals[g] >= 0) SetShaderValue(p->shader, p->globals[g], v, type);
        };
        const Vector3 dir = Vector3Normalize(env_.lightDir);
        const Vector3 light = linear(env_.lightColor, env_.lightIntensity), sky = linear(env_.ambientSky, env_.ambientIntensity),
                      ground = linear(env_.ambientGround, env_.ambientIntensity), fog = linear(env_.fogColor, 1.0f);
        set(ViewPos, &viewPos_, SHADER_UNIFORM_VEC3);
        set(LightDir, &dir, SHADER_UNIFORM_VEC3);
        set(LightColor, &light, SHADER_UNIFORM_VEC3);
        set(AmbientSky, &sky, SHADER_UNIFORM_VEC3);
        set(AmbientGround, &ground, SHADER_UNIFORM_VEC3);
        set(FogColor, &fog, SHADER_UNIFORM_VEC3);
        set(FogDensity, &env_.fogDensity, SHADER_UNIFORM_FLOAT);
        set(Exposure, &env_.exposure, SHADER_UNIFORM_FLOAT);
        set(Time, &time_, SHADER_UNIFORM_FLOAT);
        set(ViewForward, &viewForward_, SHADER_UNIFORM_VEC3);
        if (p->globals[ViewProj] >= 0) // the 3D pass's camera (vertex sections place vertices in world space)
            SetShaderValueMatrix(p->shader, p->globals[ViewProj], MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection()));
        set(ShadowCount, &shadows_.count, SHADER_UNIFORM_INT);
        set(BlobCount, &blobs_.count, SHADER_UNIFORM_INT);
        if (blobs_.count > 0) {
            if (p->globals[BlobCenter] >= 0) SetShaderValueV(p->shader, p->globals[BlobCenter], blobs_.centers.data(), SHADER_UNIFORM_VEC4, blobs_.count);
            if (p->globals[BlobSize] >= 0) SetShaderValueV(p->shader, p->globals[BlobSize], blobs_.sizes.data(), SHADER_UNIFORM_VEC4, blobs_.count);
            set(BlobParams, &blobs_.params, SHADER_UNIFORM_VEC4);
            set(BlobDir, &blobs_.dir, SHADER_UNIFORM_VEC3);
        }
        const int hdr = hdr_ ? 1 : 0;
        set(HdrOutput, &hdr, SHADER_UNIFORM_INT);
        set(ViewModeG, &viewMode_, SHADER_UNIFORM_INT);
        if (shadows_.count > 0) {
            const int tiles = shadows_.count + shadows_.far; // the far map is the tile after the cascades
            if (p->globals[ShadowAtlas] >= 0) SetShaderValueV(p->shader, p->globals[ShadowAtlas], shadows_.atlas.data(), SHADER_UNIFORM_VEC4, tiles);
            set(ShadowSplits, shadows_.splits.data(), SHADER_UNIFORM_VEC4);
            set(ShadowTexels, shadows_.texels.data(), SHADER_UNIFORM_VEC4);
            set(ShadowParams, &shadows_.params, SHADER_UNIFORM_VEC4);
            set(ShadowFar, &shadows_.farParams, SHADER_UNIFORM_VEC4);
            for (size_t c = 0; c < static_cast<size_t>(tiles); ++c) // one at a time: raylib's array upload transposes wrongly on WebGL
                if (const int loc = p->globals[static_cast<size_t>(ShadowMatrix0) + c]; loc >= 0) SetShaderValueMatrix(p->shader, loc, shadows_.matrices[c]);
        }
        set(PointLightCount, &pointCount_, SHADER_UNIFORM_INT);
        if (pointCount_ > 0) {
            if (p->globals[PointLightPos] >= 0) SetShaderValueV(p->shader, p->globals[PointLightPos], pointPos_.data(), SHADER_UNIFORM_VEC4, pointCount_);
            if (p->globals[PointLightColor] >= 0)
                SetShaderValueV(p->shader, p->globals[PointLightColor], pointColor_.data(), SHADER_UNIFORM_VEC4, pointCount_);
            if (p->globals[PointLightSpot] >= 0) SetShaderValueV(p->shader, p->globals[PointLightSpot], pointSpot_.data(), SHADER_UNIFORM_VEC4, pointCount_);
            if (p->globals[PointLightFn] >= 0) SetShaderValueV(p->shader, p->globals[PointLightFn], pointFn_.data(), SHADER_UNIFORM_VEC4, pointCount_);
        }
        const int gi = gi_.active() ? 1 : 0;
        set(GIEnabled, &gi, SHADER_UNIFORM_INT);
        if (gi) {
            const GIFrame& g = gi_;
            set(GIIntensity, &g.intensity, SHADER_UNIFORM_FLOAT);
            set(SwaggiAtlas, &kGIUnit, SHADER_UNIFORM_INT);
            set(SwaggiLevelCount, &g.levels.count, SHADER_UNIFORM_INT);
            set(SwaggiProbeDim, g.levels.dim, SHADER_UNIFORM_IVEC3);
            if (p->globals[SwaggiLevelSpacing] >= 0)
                SetShaderValueV(p->shader, p->globals[SwaggiLevelSpacing], g.levels.spacing, SHADER_UNIFORM_FLOAT, SwagGI::MAX_GPU_LEVELS);
            if (p->globals[SwaggiLevelBase] >= 0)
                SetShaderValueV(p->shader, p->globals[SwaggiLevelBase], g.levels.base, SHADER_UNIFORM_IVEC3, SwagGI::MAX_GPU_LEVELS);
            set(SwaggiLatticeOffset, &g.levels.offset, SHADER_UNIFORM_FLOAT);
            set(SwaggiLevelFade, &g.levels.fade, SHADER_UNIFORM_FLOAT);
            set(SwaggiNormalBias, &g.normalBias, SHADER_UNIFORM_FLOAT);
            set(SwaggiVisMargin, &g.visMargin, SHADER_UNIFORM_FLOAT);
            set(GIFocus, g.focus.data(), SHADER_UNIFORM_VEC3);
        }
        // Materials that discard pixels aren't in the prepass, so the prepass buffers have nothing for them.
        const int ao = ao_.active() && !p->clips ? 1 : 0;
        set(AOEnabled, &ao, SHADER_UNIFORM_INT);
        if (ao) {
            const int multi = ao_.multiBounce ? 1 : 0;
            set(AOBuffer, &kAOUnit, SHADER_UNIFORM_INT);
            set(AOScale, &ao_.scale, SHADER_UNIFORM_INT);
            set(AOMultiBounce, &multi, SHADER_UNIFORM_INT);
        }
        const int fromBuffer = gi && giBuffer_.active() && !p->clips ? 1 : 0;
        set(GIBufferEnabled, &fromBuffer, SHADER_UNIFORM_INT);
        if (fromBuffer)
            for (int b = 0; b < 3; ++b) set(static_cast<Global>(GIBuffer0 + b), &kGIBufferUnits[static_cast<size_t>(b)], SHADER_UNIFORM_INT);
        const int depthOn = sceneDepth_ ? 1 : 0; // the G-buffer: GI's normals and soft particles' depth
        set(SceneDepthEnabled, &depthOn, SHADER_UNIFORM_INT);
        if (fromBuffer || depthOn) set(GINormals, &kGINormalUnit, SHADER_UNIFORM_INT);
        p->boundFrame = frame_;
    }
    if (p->boundLodFade != lodFade_ || p->boundFrame != frame_) { // also on a new frame: the program may have been rebuilt
        if (p->globals[LodFade] >= 0) SetShaderValue(p->shader, p->globals[LodFade], &lodFade_, SHADER_UNIFORM_FLOAT);
        p->boundLodFade = lodFade_;
    }
    if (p->boundLodLevel != lodLevel_ || p->boundFrame != frame_) {
        if (p->globals[LodLevel] >= 0) SetShaderValue(p->shader, p->globals[LodLevel], &lodLevel_, SHADER_UNIFORM_FLOAT);
        p->boundLodLevel = lodLevel_;
    }
    if (p->boundReflection != reflectionSerial_) {
        const int on = reflection_.active() ? 1 : 0;
        if (p->globals[ReflectionEnabled] >= 0) SetShaderValue(p->shader, p->globals[ReflectionEnabled], &on, SHADER_UNIFORM_INT);
        if (on) {
            const ReflectionFrame& r = reflection_;
            const Vector4 params{r.strength, r.maxLod, r.blurDistance, r.fadeEnd}, plane{r.normal.x, r.normal.y, r.normal.z, r.distortion};
            if (p->globals[ReflectionMap] >= 0) SetShaderValue(p->shader, p->globals[ReflectionMap], &kReflectionUnit, SHADER_UNIFORM_INT);
            if (p->globals[ReflectionVP] >= 0) SetShaderValueMatrix(p->shader, p->globals[ReflectionVP], r.viewProjection);
            if (p->globals[ReflectionParams] >= 0) SetShaderValue(p->shader, p->globals[ReflectionParams], &params, SHADER_UNIFORM_VEC4);
            if (p->globals[ReflectionPlane] >= 0) SetShaderValue(p->shader, p->globals[ReflectionPlane], &plane, SHADER_UNIFORM_VEC4);
        }
        p->boundReflection = reflectionSerial_;
    }
    if (p->boundInstance != inst || p->boundRevision != inst->revision) {
        upload(*p, *inst);
        p->boundInstance = inst;
        p->boundRevision = inst->revision;
    }
    for (const auto& [slot, tex] : inst->textures) scratch_.maps[slot].texture = tex;
    if (shadows_.count > 0) scratch_.maps[kShadowSlot].texture = shadows_.map;
    if (reflection_.active()) {
        rlActiveTextureSlot(kReflectionUnit);
        rlEnableTexture(reflection_.texture);
        rlActiveTextureSlot(0);
    }
    if (ao_.active()) {
        rlActiveTextureSlot(kAOUnit);
        rlEnableTexture(ao_.texture);
        rlActiveTextureSlot(0);
    }
    if (gi_.active()) { // raylib's DrawMesh binds units 0..11 only: put the atlas on its own unit
        rlActiveTextureSlot(kGIUnit);
        rlEnableTexture(gi_.texture);
        if (giBuffer_.active()) {
            for (size_t b = 0; b < 3; ++b) {
                rlActiveTextureSlot(kGIBufferUnits[b]);
                rlEnableTexture(giBuffer_.irradiance[b]);
            }
        }
        rlActiveTextureSlot(0);
    }
    if (const unsigned g = sceneDepth_ ? sceneDepth_ : gi_.active() && giBuffer_.active() ? giBuffer_.normals : 0) {
        rlActiveTextureSlot(kGINormalUnit);
        rlEnableTexture(g);
        rlActiveTextureSlot(0);
    }
    return scratch_;
}

} // namespace eng
