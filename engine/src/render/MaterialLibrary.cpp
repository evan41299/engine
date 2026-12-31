#include "engine/render/MaterialLibrary.hpp"
#include "engine/gfx/Gfx.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>
#include <raymath.h>

#include "engine/core/Log.hpp"
#include "engine/core/Platform.hpp"
#include "engine/render/FrameBlock.hpp"
#include "engine/render/Instancing.hpp"
#include "engine/render/ParamJson.hpp"

namespace eng {

using json = nlohmann::json;
using material::ParamType;
using material::ParamValue;
namespace fs = std::filesystem;

namespace {

} // namespace

/// The material's text with the files it includes that start with "// @params" spliced in, so their parameters
/// (weather/shaders/weather.glsl's Weather group) are the material's too.
std::string MaterialLibrary::withParamIncludes(const std::string& source) const {
    std::string out;
    std::istringstream lines(source);
    for (std::string line; std::getline(lines, line);) {
        out += line, out += '\n';
        const size_t inc = line.find("#include \""), end = inc == std::string::npos ? inc : line.find('"', inc + 10);
        if (end == std::string::npos || line.find_first_not_of(" \t") != inc) continue;
        if (const auto text = read(line.substr(inc + 10, end - inc - 10)); text && text->starts_with("// @params")) out += *text, out += '\n';
    }
    return out;
}

namespace {

// Material map slots raylib binds as 2D textures (7..9 are cubemap slots); 10 is the clouds' shadow, 11 the shadow map.
constexpr std::array<int, 7> kTextureSlots{0, 1, 2, 3, 4, 5, 6};
constexpr int kCloudShadowUnit = 10;
// Units 16, 17 are past the 16 samplers a shader may use, but that limit counts samplers, not unit numbers: any unit
// below caps().boundUnits (32+ everywhere) binds. A lit shader uses about 11.
constexpr int kShelterUnit = 16;
constexpr int kWeatherTexUnit = 17; // the rain's surface textures (ripples, drops, drips, puddle noise): same
constexpr int kInteractionUnit = 18; // the interaction map (include/interaction.glsl): same
constexpr int kWeatherTexSize = 512;
constexpr std::array<const char*, 4> kWeatherTextures{"ripples", "drops", "drips", "distortion"}; // its layers, in weather.glsl's order
constexpr int kShadowSlot = 11;
// The GI probe atlas: a texture unit past raylib's material maps (0..11), so DrawMesh never touches it.
constexpr int kGIUnit = 12;
// Half-res GI on 7..9 (raylib's cubemap slots: our materials never use them, so DrawMesh leaves them
// alone) and the prepass normals on 13; GL 3.3 guarantees units 0..15.
constexpr std::array<int, 3> kGIBufferUnits{7, 8, 9};
constexpr int kGINormalUnit = 13;
constexpr int kAOUnit = 14; // contact shadows
constexpr int kReflectionUnit = 15; // planar reflection
// Per-program uniforms. The per-view ones (camera, sun, shadows, point lights, blobs...) are the Frame block
// (include/frame.glsl, FrameBlock.hpp), uploaded once per view for every program.
constexpr std::array<const char*, kGlobalCount> kGlobals{
    "shadowMap", "giEnabled", "giIntensity", "swaggiAtlas", "swaggiLevelCount", "swaggiProbeDim", "swaggiLevelSpacing", "swaggiLevelBase",
    "swaggiLatticeOffset", "swaggiLevelFade", "swaggiNormalBias", "swaggiVisMargin",
    "giBufferEnabled", "giBuffer0", "giBuffer1", "giBuffer2", "giNormals", "giFocus", "sceneDepthEnabled",
    "aoEnabled", "aoBuffer", "aoScale", "aoMultiBounce",
    "reflectionEnabled", "reflectionMap", "reflectionVP", "reflectionParams", "reflectionPlane", "lodFade", "lodLevel", "cloudShadowMap", "shelterMap", "weatherTex", "interactionMap"};
enum Global {
    ShadowMap, GIEnabled, GIIntensity, SwaggiAtlas, SwaggiLevelCount, SwaggiProbeDim, SwaggiLevelSpacing, SwaggiLevelBase, SwaggiLatticeOffset,
    SwaggiLevelFade, SwaggiNormalBias, SwaggiVisMargin, GIBufferEnabled, GIBuffer0, GIBuffer1, GIBuffer2, GINormals, GIFocus, SceneDepthEnabled,
    AOEnabled, AOBuffer, AOScale, AOMultiBounce, ReflectionEnabled, ReflectionMap, ReflectionVP, ReflectionParams, ReflectionPlane,
    LodFade, LodLevel, CloudShadowMap, ShelterMap, WeatherTex, InteractionMapTex, GlobalEnd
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
    if (p.valid) gfx::unloadProgram(p.shader);
    p.valid = false;
    if (p.instanced) unloadProgram(*p.instanced);
    if (p.pieces) unloadProgram(*p.pieces);
}

/// Samplers a shader declares (outside #ifdef'd parts too: an upper bound on what it uses).
int samplerCount(std::string_view code) {
    int n = 0;
    for (size_t at = code.find("sampler"); at != std::string_view::npos; at = code.find("sampler", at + 7)) {
        const size_t line = code.rfind('\n', at) + 1; // npos + 1 == 0: the first line
        n += code.substr(line, at - line).find("uniform") != std::string_view::npos;
    }
    return n;
}

void releaseEngineTextureUnits() {
    for (const int unit : {kGIBufferUnits[0], kGIBufferUnits[1], kGIBufferUnits[2], kGIUnit, kGINormalUnit, kAOUnit, kReflectionUnit, kCloudShadowUnit})
        gfx::unbindTexture(unit);
    if (gfx::caps().boundUnits > kShelterUnit) gfx::unbindTexture(kShelterUnit);
    if (gfx::caps().boundUnits > kInteractionUnit) gfx::unbindTexture(kInteractionUnit);
    if (gfx::caps().boundUnits > kWeatherTexUnit) gfx::bindTextureArray(kWeatherTexUnit, 0);
}

MaterialLibrary::MaterialLibrary(AssetManager& assets) : assets_(assets), generation_(assets.generation()) {}

MaterialLibrary::~MaterialLibrary() {
    if (frameBuffer_) gfx::destroyBuffer(frameBuffer_);
    if (weatherTex_) gfx::destroyTexture(weatherTex_);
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
    const auto vsTemplate = post ? kPostVertexTemplate : p.depthVariant ? std::string_view("engine:shaders/shadow.vs") : kVertexTemplate;
    const auto fsTemplate = post ? kPostFragmentTemplate : p.depthVariant ? std::string_view("engine:shaders/shadow.fs") : kFragmentTemplate;
    auto vs = shader::preprocess(std::string(vsTemplate), reader, dialect, post ? std::string() : p.key);
    auto fsb = shader::preprocess(std::string(fsTemplate), reader, dialect, p.depthVariant ? std::string() : p.key);
    if (p.instancedVariant) vs.code = withDefine(std::move(vs.code), "INSTANCED"), fsb.code = withDefine(std::move(fsb.code), "INSTANCED");
    if (p.depthVariant) vs.code = withDefine(std::move(vs.code), "MATERIAL_DEPTH");
    if (p.piecesVariant) vs.code = withDefine(std::move(vs.code), "PIECES");
    // The rain's surface textures (an array sampler) only where there's a unit for them: an array sampler left on unit 0
    // beside 2D ones would fail every draw.
    // ...and only if the shader stays within the samplers a shader may use (a material with many maps of its own may not).
    if (!p.depthVariant && gfx::caps().boundUnits > kWeatherTexUnit && samplerCount(fsb.code) <= gfx::caps().textureUnits) // weatherTex is counted already
        fsb.code = withDefine(std::move(fsb.code), "WEATHER_TEXTURES");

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
        sh = gfx::loadProgram(vs.code.c_str(), fsb.code.c_str(), shader::bindings(vs, fsb));
        const std::vector<std::string>* files = &fsb.files;
        for (const auto& m : capture.messages()) {
            if (m.find("Failed to compile vertex") != std::string::npos) files = &vs.files;
            if (m.find("Failed to compile fragment") != std::string::npos) files = &fsb.files;
            for (const std::string_view tag : {"Compile error: ", "Link error: "})
                if (const size_t at = m.find(tag); at != std::string::npos)
                    std::ranges::move(shader::parseLog(std::string_view(m).substr(at + tag.size()), *files),
                                      std::back_inserter(p.diagnostics));
        }
        ok = sh.id != 0 && !gfx::isDefault(sh);
        if (!ok && !hasError()) p.diagnostics.push_back({p.key, 0, true, "The shader didn't compile (details in the Log)"});
    }

    p.failed = !ok;
    if (!ok) {
        const bool variant = p.instancedVariant || p.depthVariant || p.piecesVariant;
        TraceLog(LOG_WARNING, "MATERIAL: '%s'%s failed to compile%s", p.key.c_str(), p.instancedVariant ? " (instanced)" : p.depthVariant ? " (shadow depth)" : p.piecesVariant ? " (pieces)" : "",
                 p.valid && !variant ? ", keeping the last working version"
                                     : (p.instancedVariant ? ": drawing it without instancing" : p.depthVariant ? ": its shadow doesn't follow its vertex section" : ""));
        return p;
    }

    if (p.valid) gfx::unloadProgram(p.shader);
    p.shader = sh;
    p.valid = true;
    p.params = source ? material::parse(withParamIncludes(*source)) : std::vector<material::ParamDesc>{};
    // Kept out of the depth prepass: what it draws isn't the mesh's own shape (cut-outs, or vertices the
    // material moves: the prepass would draw where the mesh was).
    p.clips = source && (source->find("alphaClip") != std::string::npos || source->find("discard") != std::string::npos ||
                         shader::hasVertexSection(*source));
    p.movesVertices = source && shader::hasVertexSection(*source);
    p.interaction = 0;
    if (source) { // the interaction map channels its own code reads: drawing it asks for them
        const auto uses = [&](std::string_view f) { return source->find(f) != std::string::npos; };
        if (uses("interactionWater") || uses("interactionRipple")) p.interaction |= kInteractWater;
        if (uses("interactionSnow") || uses("trailCeiling") || uses("trailPressed")) p.interaction |= kInteractSnow;
    }
    p.blend = source ? shader::blendOf(*source) : shader::Blend::Opaque;
    p.clips = p.clips || p.blend != shader::Blend::Opaque;
    p.locs.assign(p.params.size(), -1);
    p.slots.assign(p.params.size(), -1);
    for (int i = 0; i < kMaxMaps; ++i) p.shader.locs[SHADER_LOC_MAP_DIFFUSE + i] = -1;
    // A post effect's slot 0 is the image so far (raylib binds it as texture0 when drawing).
    if (post) p.shader.locs[SHADER_LOC_MAP_DIFFUSE] = gfx::uniformLocation(p.shader, "texture0");
    size_t nextSlot = post ? 1 : 0;
    const size_t maxSlots = post ? kPostTextures + 1 : kTextureSlots.size();
    for (size_t i = 0; i < p.params.size(); ++i) {
        p.locs[i] = gfx::uniformLocation(p.shader, p.params[i].name.c_str());
        if (p.params[i].type != ParamType::Texture || p.locs[i] < 0) continue;
        if (nextSlot == maxSlots) {
            p.diagnostics.push_back({p.key, p.params[i].line, false, post ? "Too many textures: only 2 per post effect" : "Too many textures: only 8 per material"});
            continue;
        }
        p.slots[i] = kTextureSlots[nextSlot++];
        p.shader.locs[SHADER_LOC_MAP_DIFFUSE + p.slots[i]] = p.locs[i];
    }
    for (size_t g = 0; g < kGlobals.size(); ++g) p.globals[g] = gfx::uniformLocation(p.shader, kGlobals[g]);
    p.shader.locs[SHADER_LOC_MAP_DIFFUSE + kShadowSlot] = p.globals[ShadowMap]; // raylib binds it with the maps
    p.boundInstance = nullptr;
    p.boundFrame = 0;
    p.warmed = false;
    ++p.revision;
    TraceLog(LOG_INFO, "MATERIAL: compiled '%s'%s (%zu parameters)", p.key.c_str(), p.instancedVariant ? " (instanced)" : p.depthVariant ? " (shadow depth)" : "", p.params.size());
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
    cloudShadow_ = {};
    weather_ = {};
    reflection_ = {};
    blobs_.count = 0;
    lodFade_ = lodLevel_ = 0.0f;
    ++reflectionSerial_;
    pointCount_ = 0;
    hdr_ = false;
    ++frame_;
}

bool MaterialLibrary::shelterOn() const noexcept { return weather_.shelter != 0 && gfx::caps().boundUnits > kShelterUnit; }
bool MaterialLibrary::interactionOn() const noexcept { return interaction_.active() && gfx::caps().boundUnits > kInteractionUnit; }

bool MaterialLibrary::weatherTexOn() {
    if (!weather_.active() || gfx::caps().boundUnits <= kWeatherTexUnit) return false;
    if (!weatherTexTried_) { // loaded the first time it rains, never when weather stays off
        weatherTexTried_ = true;
        std::vector<unsigned char> layers;
        layers.reserve(static_cast<size_t>(kWeatherTexSize) * kWeatherTexSize * 4 * kWeatherTextures.size());
        for (const char* name : kWeatherTextures) {
            const auto file = assets_.path(std::string("engine:weather/textures/") + name + ".png");
            Image img = LoadImage(utf8Generic(file).c_str());
            if (!img.data) {
                TraceLog(LOG_WARNING, "WEATHER: %s is missing: no ripples, puddles, drops or drips", utf8Generic(file).c_str());
                return false;
            }
            ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
            ImageResize(&img, kWeatherTexSize, kWeatherTexSize);
            const auto* p = static_cast<const unsigned char*>(img.data);
            layers.insert(layers.end(), p, p + static_cast<size_t>(kWeatherTexSize) * kWeatherTexSize * 4);
            UnloadImage(img);
        }
        weatherTex_ = gfx::createTextureArray(layers.data(), kWeatherTexSize, kWeatherTexSize, static_cast<int>(kWeatherTextures.size()));
    }
    return weatherTex_ != 0;
}

void MaterialLibrary::setRetro(Vector4 retro) noexcept {
    if (retro.x == retro_.x && retro.y == retro_.y && retro.z == retro_.z && retro.w == retro_.w) return;
    retro_ = retro;
    ++frame_;
}

void MaterialLibrary::setInteraction(const InteractionFrame& frame) noexcept {
    interaction_ = frame;
    ++frame_;
}

void MaterialLibrary::setWeather(const WeatherFrame& weather) noexcept {
    weather_ = weather;
    ++frame_;
}

void MaterialLibrary::setCloudShadow(const CloudShadowFrame& shadow) noexcept {
    cloudShadow_ = shadow;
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
        case ParamType::Float: gfx::setUniform(p.shader, loc, v.v.data(), gfx::Uniform::Float); break;
        case ParamType::Int:
        case ParamType::Bool: {
            const int x = static_cast<int>(std::lround(v.v[0]));
            gfx::setUniform(p.shader, loc, &x, gfx::Uniform::Int);
            break;
        }
        default: {
            std::array<float, 4> f = v.v;
            if (d.color)
                for (int c = 0; c < 3; ++c) f[c] = material::toLinear(f[c]);
            const gfx::Uniform type = d.type == ParamType::Vec2 ? gfx::Uniform::Vec2 : d.type == ParamType::Vec3 ? gfx::Uniform::Vec3 : gfx::Uniform::Vec4;
            gfx::setUniform(p.shader, loc, f.data(), type);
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
        if (v.valid) gfx::unloadProgram(v.shader), v.valid = false; // no stale fallback: a broken variant means ordinary draws
        compileInto(v, {});
        p.instancedFrom = p.revision;
    }
    return p.instanced->valid ? p.instanced.get() : nullptr;
}

MaterialProgram* MaterialLibrary::depthVariant(MaterialProgram& p) {
    if (!p.valid || !p.movesVertices) return nullptr;
    if (!p.depth || p.depthFrom != p.revision) {
        if (!p.depth) p.depth = std::make_unique<MaterialProgram>();
        MaterialProgram& v = *p.depth;
        v.key = p.key;
        v.depthVariant = true;
        if (v.valid) gfx::unloadProgram(v.shader), v.valid = false; // broken: the plain depth shader (undisplaced) instead
        compileInto(v, {});
        p.depthFrom = p.revision;
    }
    return p.depth->valid ? p.depth.get() : nullptr;
}

unsigned MaterialLibrary::readsInteraction(std::string_view instanceKey) {
    MaterialInstance* inst = nullptr;
    return resolve(instanceKey, inst).interaction;
}

bool MaterialLibrary::movesVertices(std::string_view instanceKey) {
    MaterialInstance* inst = nullptr;
    return resolve(instanceKey, inst).movesVertices;
}

const Material* MaterialLibrary::bindDepth(std::string_view instanceKey) {
    if (!scratch_.maps) scratch_ = LoadMaterialDefault();
    MaterialInstance* inst = nullptr;
    MaterialProgram* p = depthVariant(resolve(instanceKey, inst));
    return p ? &bindProgram(p, inst, WHITE) : nullptr;
}

bool MaterialLibrary::instanceable(std::string_view instanceKey) {
    MaterialInstance* inst = nullptr;
    return variant(resolve(instanceKey, inst)) != nullptr;
}

void MaterialLibrary::uploadFrame() {
    if (!frameBuffer_) frameBuffer_ = gfx::createUniformBuffer(sizeof(FrameBlock));
    if (uploadedFrame_ != frame_) {
        FrameBlock f;
        const auto v3 = [](float* out, Vector3 v) { out[0] = v.x, out[1] = v.y, out[2] = v.z; };
        const auto v4 = [](Vector4 v) { return FrameBlock::Vec4{v.x, v.y, v.z, v.w}; };
        const auto m4 = [](const Matrix& m) { // column-major, as GLSL reads it
            FrameBlock::Mat4 r;
            std::ranges::copy(MatrixToFloatV(m).v, r.begin());
            return r;
        };
        f.viewProj = m4(MatrixMultiply(gfx::viewMatrix(), gfx::projectionMatrix())); // the 3D pass's camera
        v3(f.viewPos, viewPos_), f.time = time_;
        v3(f.viewForward, viewForward_), f.exposure = env_.exposure;
        v3(f.lightDir, Vector3Normalize(env_.lightDir)), f.fogDensity = env_.fogDensity;
        v3(f.lightColor, linear(env_.lightColor, env_.lightIntensity)), f.hdrOutput = hdr_ ? 1 : 0;
        v3(f.ambientSky, linear(env_.ambientSky, env_.ambientIntensity)), f.viewMode = viewMode_;
        v3(f.ambientGround, linear(env_.ambientGround, env_.ambientIntensity)), f.shadowCount = shadows_.count;
        v3(f.fogColor, linear(env_.fogColor, 1.0f)), f.pointLightCount = pointCount_;
        v3(f.blobDir, blobs_.dir), f.blobCount = blobs_.count;
        f.blobParams = v4(blobs_.params);
        for (int c = 0; c < blobs_.count; ++c) f.blobCenter[c] = v4(blobs_.centers[c]), f.blobSize[c] = v4(blobs_.sizes[c]);
        if (shadows_.count > 0) {
            const int tiles = shadows_.count + shadows_.far; // the far map is the tile after the cascades
            for (int c = 0; c < tiles; ++c) f.shadowMatrix[c] = m4(shadows_.matrices[c]), f.shadowAtlas[c] = v4(shadows_.atlas[c]);
            std::ranges::copy(shadows_.splits, f.shadowSplits.begin());
            std::ranges::copy(shadows_.texels, f.shadowTexels.begin());
            f.shadowParams = v4(shadows_.params), f.shadowFar = v4(shadows_.farParams);
        }
        for (int i = 0; i < pointCount_; ++i)
            f.pointLightPos[i] = v4(pointPos_[i]), f.pointLightColor[i] = v4(pointColor_[i]), f.pointLightSpot[i] = v4(pointSpot_[i]), f.pointLightFn[i] = v4(pointFn_[i]);
        if (cloudShadow_.active())
            f.cloudShadowArea = v4(cloudShadow_.area), f.cloudShadowParams = {cloudShadow_.strength, cloudShadow_.beyond, 0.0f, 0.0f};
        if (weather_.active()) {
            f.weather = {weather_.wetness, weather_.rain, cloudShadow_.texture && cloudShadow_.rainMask ? 1.0f : 0.0f, weatherTexOn() ? 1.0f : 0.0f};
            if (shelterOn()) f.shelterArea = v4(weather_.shelterArea);
            f.rainDir = {weather_.rainDir.x, weather_.rainDir.y, weather_.rainDir.z, weather_.windSpeed};
            f.snow = {weather_.snow, weather_.snowCover, weather_.snowDepth, weather_.snowSides};
            f.snowStyle = {static_cast<float>(weather_.snowShading), static_cast<float>(weather_.snowBands), weather_.snowPatchScale, weather_.snowPatchEdge};
            f.trample = v4(weather_.trample), f.trampleParams = {weather_.trampleDither, weather_.trampleThinning, 0.0f, 0.0f};
            f.snowSide = {weather_.snowSideIntensity, 0.0f, 0.0f, 0.0f};
        }
        if (interactionOn())
            f.interactionArea = v4(interaction_.area),
            f.interactionChannels = {(interaction_.channels & kInteractSnow) ? 1.0f : 0.0f, (interaction_.channels & kInteractWater) ? 1.0f : 0.0f, interaction_.rippleLook, 0.0f};
        f.retro = v4(retro_);
        gfx::updateUniformBuffer(frameBuffer_, &f, sizeof f);
        uploadedFrame_ = frame_;
    }
    gfx::bindUniformBuffer(kFrameBlockSlot, frameBuffer_);
}

const Material& MaterialLibrary::bind(std::string_view instanceKey, Color tint, bool instanced) {
    if (!scratch_.maps) scratch_ = LoadMaterialDefault();
    MaterialInstance* inst = nullptr;
    MaterialProgram* p = &resolve(instanceKey, inst);
    if (instanced)
        if (MaterialProgram* v = variant(*p)) p = v;
    return bindProgram(p, inst, tint);
}

MaterialProgram* MaterialLibrary::piecesVariant(MaterialProgram& p) {
    if (!p.valid) return nullptr;
    if (!p.pieces || p.piecesFrom != p.revision) { // first use, or recompiled
        if (!p.pieces) p.pieces = std::make_unique<MaterialProgram>();
        MaterialProgram& v = *p.pieces;
        v.key = p.key;
        v.piecesVariant = true;
        if (v.valid) gfx::unloadProgram(v.shader), v.valid = false;
        compileInto(v, {});
        p.piecesFrom = p.revision;
    }
    return p.pieces->valid ? p.pieces.get() : nullptr;
}

const Material& MaterialLibrary::bindPieces(std::string_view instanceKey, Color tint) {
    if (!scratch_.maps) scratch_ = LoadMaterialDefault();
    MaterialInstance* inst = nullptr;
    MaterialProgram* p = &resolve(instanceKey, inst);
    if (MaterialProgram* v = piecesVariant(*p)) p = v;
    return bindProgram(p, inst, tint);
}

bool MaterialLibrary::warm(std::string_view instanceKey, MaterialVariant variant) {
    MaterialInstance* inst = nullptr;
    MaterialProgram& p = resolve(instanceKey, inst);
    MaterialProgram* v = &p;
    switch (variant) {
    case MaterialVariant::Plain: break;
    case MaterialVariant::Instanced: v = this->variant(p); break;
    case MaterialVariant::Pieces: v = piecesVariant(p); break;
    case MaterialVariant::Depth: v = depthVariant(p); break;
    }
    bool work = false;
    if (v && v->valid && !v->warmed) warmUp(v->shader), v->warmed = work = true;
    if (variant == MaterialVariant::Plain && p.movesVertices) work |= warm(instanceKey, MaterialVariant::Depth);
    return work;
}

const Material& MaterialLibrary::bindProgram(MaterialProgram* p, MaterialInstance* inst, Color tint) {
    interactionUse_ |= p->interaction;
    for (int i = 0; i < kMaxMaps; ++i) scratch_.maps[i].texture = Texture2D{};
    scratch_.maps[MATERIAL_MAP_DIFFUSE].texture = {gfx::whiteTexture(), 1, 1, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    scratch_.maps[MATERIAL_MAP_DIFFUSE].color = tint;
    if (!p->valid) { // even MasterLit is broken: raylib's unlit shader keeps things visible
        scratch_.shader = gfx::defaultProgram();
        return scratch_;
    }
    scratch_.shader = p->shader;

    uploadFrame();
    if (p->boundFrame != frame_) {
        const auto set = [&](Global g, const void* v, gfx::Uniform type) {
            if (p->globals[g] >= 0) gfx::setUniform(p->shader, p->globals[g], v, type);
        };
        if (cloudShadow_.active()) set(CloudShadowMap, &kCloudShadowUnit, gfx::Uniform::Int);
        if (shelterOn()) set(ShelterMap, &kShelterUnit, gfx::Uniform::Int);
        if (interactionOn()) set(InteractionMapTex, &kInteractionUnit, gfx::Uniform::Int);
        if (gfx::caps().boundUnits > kWeatherTexUnit) set(WeatherTex, &kWeatherTexUnit, gfx::Uniform::Int); // always: never left on a 2D unit
        const int gi = gi_.active() ? 1 : 0;
        set(GIEnabled, &gi, gfx::Uniform::Int);
        if (gi) {
            const GIFrame& g = gi_;
            set(GIIntensity, &g.intensity, gfx::Uniform::Float);
            set(SwaggiAtlas, &kGIUnit, gfx::Uniform::Int);
            set(SwaggiLevelCount, &g.levels.count, gfx::Uniform::Int);
            set(SwaggiProbeDim, g.levels.dim, gfx::Uniform::IVec3);
            if (p->globals[SwaggiLevelSpacing] >= 0)
                gfx::setUniform(p->shader, p->globals[SwaggiLevelSpacing], g.levels.spacing, gfx::Uniform::Float, SwagGI::MAX_GPU_LEVELS);
            if (p->globals[SwaggiLevelBase] >= 0)
                gfx::setUniform(p->shader, p->globals[SwaggiLevelBase], g.levels.base, gfx::Uniform::IVec3, SwagGI::MAX_GPU_LEVELS);
            set(SwaggiLatticeOffset, &g.levels.offset, gfx::Uniform::Float);
            set(SwaggiLevelFade, &g.levels.fade, gfx::Uniform::Float);
            set(SwaggiNormalBias, &g.normalBias, gfx::Uniform::Float);
            set(SwaggiVisMargin, &g.visMargin, gfx::Uniform::Float);
            set(GIFocus, g.focus.data(), gfx::Uniform::Vec3);
        }
        // Materials that discard pixels aren't in the prepass, so the prepass buffers have nothing for them.
        const int ao = ao_.active() && !p->clips ? 1 : 0;
        set(AOEnabled, &ao, gfx::Uniform::Int);
        if (ao) {
            const int multi = ao_.multiBounce ? 1 : 0;
            set(AOBuffer, &kAOUnit, gfx::Uniform::Int);
            set(AOScale, &ao_.scale, gfx::Uniform::Int);
            set(AOMultiBounce, &multi, gfx::Uniform::Int);
        }
        const int fromBuffer = gi && giBuffer_.active() && !p->clips ? 1 : 0;
        set(GIBufferEnabled, &fromBuffer, gfx::Uniform::Int);
        if (fromBuffer)
            for (int b = 0; b < 3; ++b) set(static_cast<Global>(GIBuffer0 + b), &kGIBufferUnits[static_cast<size_t>(b)], gfx::Uniform::Int);
        const int depthOn = sceneDepth_ ? 1 : 0; // the G-buffer: GI's normals and soft particles' depth
        set(SceneDepthEnabled, &depthOn, gfx::Uniform::Int);
        if (fromBuffer || depthOn) set(GINormals, &kGINormalUnit, gfx::Uniform::Int);
        p->boundFrame = frame_;
    }
    if (p->boundLodFade != lodFade_ || p->boundFrame != frame_) { // also on a new frame: the program may have been rebuilt
        if (p->globals[LodFade] >= 0) gfx::setUniform(p->shader, p->globals[LodFade], &lodFade_, gfx::Uniform::Float);
        p->boundLodFade = lodFade_;
    }
    if (p->boundLodLevel != lodLevel_ || p->boundFrame != frame_) {
        if (p->globals[LodLevel] >= 0) gfx::setUniform(p->shader, p->globals[LodLevel], &lodLevel_, gfx::Uniform::Float);
        p->boundLodLevel = lodLevel_;
    }
    if (p->boundReflection != reflectionSerial_) {
        const int on = reflection_.active() ? 1 : 0;
        if (p->globals[ReflectionEnabled] >= 0) gfx::setUniform(p->shader, p->globals[ReflectionEnabled], &on, gfx::Uniform::Int);
        if (on) {
            const ReflectionFrame& r = reflection_;
            const Vector4 params{r.strength, r.maxLod, r.blurDistance, r.fadeEnd}, plane{r.normal.x, r.normal.y, r.normal.z, r.distortion};
            if (p->globals[ReflectionMap] >= 0) gfx::setUniform(p->shader, p->globals[ReflectionMap], &kReflectionUnit, gfx::Uniform::Int);
            if (p->globals[ReflectionVP] >= 0) gfx::setUniform(p->shader, p->globals[ReflectionVP], r.viewProjection);
            if (p->globals[ReflectionParams] >= 0) gfx::setUniform(p->shader, p->globals[ReflectionParams], &params, gfx::Uniform::Vec4);
            if (p->globals[ReflectionPlane] >= 0) gfx::setUniform(p->shader, p->globals[ReflectionPlane], &plane, gfx::Uniform::Vec4);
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
    if (reflection_.active()) gfx::bindTexture(kReflectionUnit, reflection_.texture);
    if (ao_.active()) gfx::bindTexture(kAOUnit, ao_.texture);
    if (cloudShadow_.active()) gfx::bindTexture(kCloudShadowUnit, cloudShadow_.texture);
    if (shelterOn()) gfx::bindTexture(kShelterUnit, weather_.shelter);
    if (interactionOn()) gfx::bindTexture(kInteractionUnit, interaction_.texture);
    if (weatherTexOn()) gfx::bindTextureArray(kWeatherTexUnit, weatherTex_);
    if (gi_.active()) { // raylib's DrawMesh binds units 0..11 only: put the atlas on its own unit
        gfx::bindTexture(kGIUnit, gi_.texture);
        if (giBuffer_.active())
            for (size_t b = 0; b < 3; ++b) gfx::bindTexture(kGIBufferUnits[b], giBuffer_.irradiance[b]);
    }
    if (const unsigned g = sceneDepth_ ? sceneDepth_ : gi_.active() && giBuffer_.active() ? giBuffer_.normals : 0) gfx::bindTexture(kGINormalUnit, g);
    return scratch_;
}

} // namespace eng
