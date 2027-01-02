#include "engine/project/Project.hpp"
#include "engine/project/PostJson.hpp"

#include <algorithm>

#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "engine/core/Migration.hpp"
#include "engine/render/ParamJson.hpp"

namespace eng {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

/// project.json's format history (Migration.hpp): add a step here when a change can't be read with
/// value() defaults alone, then bump Project::kFormat.
constexpr std::span<const Migration> kSteps{};

/// Unknown control names are kept out (they'd be dropped on the next save anyway): a newer
/// engine's names, or typos.
InputMap readInput(const json& j) {
    InputMap map;
    for (const auto& [action, controls] : j.items()) {
        if (!controls.is_array()) continue;
        if (!map.find(action)) map.actions.push_back({actionName(action), {}});
        for (const json& name : controls)
            if (name.is_string())
                if (const auto c = parseControl(name.get<std::string>())) map.bind(action, *c);
    }
    std::ranges::sort(map.actions, {}, &InputAction::name); // lower-casing can reorder hand-written keys
    return map;
}

json writeInput(const InputMap& map) {
    json j = json::object();
    for (const InputAction& a : map.actions) {
        json& list = j[a.name] = json::array();
        for (const Control c : a.controls) list.push_back(controlName(c));
    }
    return j;
}

PostEffect readEffect(const json& j, PostEffect e) {
    e.shader = j.value("shader", e.shader);
    e.enabled = j.value("enabled", e.enabled);
    if (const auto p = j.find("params"); p != j.end() && p->is_object())
        for (const auto& [name, value] : p->items()) e.params[name] = material::paramFromJson(value);
    return e;
}

json writeEffect(const PostEffect& e) {
    json params = json::object();
    for (const auto& [name, value] : e.params) params[name] = material::paramToJson(value);
    return {{"shader", e.shader}, {"enabled", e.enabled}, {"params", params}};
}

void readPost(const json& j, PostSettings& p) {
    p.enabled = j.value("enabled", p.enabled);
    p.hdr = j.value("hdr", p.hdr);
    if (const auto t = j.find("tonemap"); t != j.end() && t->is_object()) p.tonemap = readEffect(*t, p.tonemap);
    if (const auto b = j.find("bloom"); b != j.end() && b->is_object()) {
        BloomSettings& d = p.bloom;
        d.intensity = std::clamp(b->value("intensity", d.intensity), 0.0f, 10.0f);
        d.threshold = std::max(0.0f, b->value("threshold", d.threshold));
        d.knee = std::clamp(b->value("knee", d.knee), 0.0f, 1.0f);
        d.levels = std::clamp(b->value("levels", d.levels), 1, 8);
    }
    if (const auto r = j.find("reflections"); r != j.end() && r->is_object()) {
        ScreenReflectionSettings& d = p.reflections;
        d.enabled = r->value("enabled", d.enabled);
        d.intensity = std::clamp(r->value("intensity", d.intensity), 0.0f, 4.0f);
        d.maxRoughness = std::clamp(r->value("maxRoughness", d.maxRoughness), 0.01f, 1.0f);
        d.maxDistance = std::clamp(r->value("maxDistance", d.maxDistance), 0.5f, 1000.0f);
        d.thickness = std::clamp(r->value("thickness", d.thickness), 0.01f, 10.0f);
        d.steps = std::clamp(r->value("steps", d.steps), 8, 128);
        d.halfResolution = r->value("halfResolution", d.halfResolution);
    }
    if (const auto s = j.find("lightShafts"); s != j.end() && s->is_object()) {
        LightShaftSettings& d = p.lightShafts;
        d.enabled = s->value("enabled", d.enabled);
        d.intensity = std::clamp(s->value("intensity", d.intensity), 0.0f, 10.0f);
        d.length = std::clamp(s->value("length", d.length), 0.05f, 1.0f);
        d.threshold = std::clamp(s->value("threshold", d.threshold), 0.0f, 100.0f);
        d.decay = std::clamp(s->value("decay", d.decay), 0.5f, 1.0f);
        d.skyDistance = std::clamp(s->value("skyDistance", d.skyDistance), 1.0f, 100000.0f);
    }
    if (const auto e = j.find("effects"); e != j.end() && e->is_array()) {
        p.effects.clear();
        for (const json& x : *e)
            if (x.is_object() && x.contains("shader")) p.effects.push_back(readEffect(x, {}));
    }
}

// Global illumination: our switches plus every SwaGI field by its reflected name ("gi.raysPerProbe").
json writeGI(const GlobalIlluminationSettings& g) {
    json j{{"enabled", g.enabled}, {"intensity", g.intensity}, {"dynamicEmitters", g.dynamicEmitters},
           {"smoothing", g.smoothing}, {"geometryInterval", g.geometryInterval}, {"quality", SwagGI::qualityName(g.probes.quality)}};
    SwagGI::GISettings probes = g.probes;
    json& out = j["probes"] = json::object();
    for (const SwagGI::SettingField& f : probes.fields())
        switch (f.kind) {
        case SwagGI::SettingField::Kind::Int: out[f.name] = *static_cast<int*>(f.ptr); break;
        case SwagGI::SettingField::Kind::Float: out[f.name] = *static_cast<float*>(f.ptr); break;
        case SwagGI::SettingField::Kind::Bool: out[f.name] = *static_cast<bool*>(f.ptr); break;
        }
    return j;
}

void readGI(const json& j, GlobalIlluminationSettings& g) {
    g.enabled = j.value("enabled", g.enabled);
    g.intensity = std::clamp(j.value("intensity", g.intensity), 0.0f, 8.0f);
    g.dynamicEmitters = j.value("dynamicEmitters", g.dynamicEmitters);
    g.smoothing = std::clamp(j.value("smoothing", g.smoothing), 0.0f, 2.0f);
    g.geometryInterval = std::clamp(j.value("geometryInterval", g.geometryInterval), 0.05f, 5.0f);
    const std::string quality = j.value("quality", std::string(SwagGI::qualityName(g.probes.quality)));
    for (const SwagGI::Quality q : {SwagGI::Quality::Low, SwagGI::Quality::Medium, SwagGI::Quality::High, SwagGI::Quality::Ultra})
        if (quality == SwagGI::qualityName(q)) g.probes.applyPreset(q);
    if (const auto it = j.find("probes"); it != j.end() && it->is_object())
        for (const SwagGI::SettingField& f : g.probes.fields())
            if (const auto v = it->find(f.name); v != it->end() && v->is_primitive()) switch (f.kind) {
                case SwagGI::SettingField::Kind::Int: *static_cast<int*>(f.ptr) = v->get<int>(); break;
                case SwagGI::SettingField::Kind::Float: *static_cast<float*>(f.ptr) = v->get<float>(); break;
                case SwagGI::SettingField::Kind::Bool: *static_cast<bool*>(f.ptr) = v->get<bool>(); break;
                }
    g.probes.sanitize();
    g.probes.refreshQuality();
}

// Contact shadows: SwaGI's AO fields by their reflected names without the "ao." prefix ("radius").
json writeBlobs(const BlobShadowSettings& b) {
    return {{"opacity", b.opacity}, {"direction", b.direction}, {"softness", b.softness}, {"size", b.size},
            {"ambient", b.ambient}, {"distance", b.distance}, {"maxSize", b.maxSize}, {"maxCasters", b.maxCasters}};
}

void readBlobs(const json& j, BlobShadowSettings& b) {
    b.opacity = std::clamp(j.value("opacity", b.opacity), 0.0f, 1.0f);
    b.direction = std::clamp(j.value("direction", b.direction), 0.0f, 0.95f);
    b.softness = std::clamp(j.value("softness", b.softness), 0.01f, 1.0f);
    b.size = std::clamp(j.value("size", b.size), 0.1f, 5.0f);
    b.ambient = std::clamp(j.value("ambient", b.ambient), 0.0f, 1.0f);
    b.distance = std::clamp(j.value("distance", b.distance), 1.0f, 1000.0f);
    b.maxSize = std::clamp(j.value("maxSize", b.maxSize), 0.1f, 100.0f);
    b.maxCasters = std::clamp(j.value("maxCasters", b.maxCasters), 0, kMaxBlobs);
}

json writeReflections(const ReflectionSettings& r) {
    return {{"enabled", r.enabled},       {"quality", kReflectionQualityNames[static_cast<size_t>(r.quality)]},
            {"resolution", r.resolution}, {"fullDistance", r.fullDistance},
            {"distance", r.distance},     {"maxPlanes", r.maxPlanes},
            {"blur", r.blur}};
}

void readReflections(const json& j, ReflectionSettings& r) {
    const std::string q = j.value("quality", std::string(kReflectionQualityNames[static_cast<size_t>(r.quality)]));
    for (size_t i = 0; i < kReflectionQualityNames.size(); ++i)
        if (kReflectionQualityNames[i] == q) r.apply(static_cast<ReflectionSettings::Quality>(i)); // then any saved values on top
    r.enabled = j.value("enabled", r.enabled);
    r.resolution = std::clamp(j.value("resolution", r.resolution), 0.05f, 2.0f);
    r.fullDistance = std::clamp(j.value("fullDistance", r.fullDistance), 0.5f, 500.0f);
    r.distance = std::clamp(j.value("distance", r.distance), 1.0f, 2000.0f);
    r.maxPlanes = std::clamp(j.value("maxPlanes", r.maxPlanes), 0, 8);
    r.blur = std::clamp(j.value("blur", r.blur), 0.0f, 4.0f);
}

json writeContactShadows(const SwagGI::AOSettings& a) {
    SwagGI::GISettings holder;
    holder.ao = a;
    json j = json::object();
    for (const SwagGI::SettingField& f : holder.fields()) {
        if (!f.name.starts_with("ao.")) continue;
        const std::string name = f.name.substr(3);
        switch (f.kind) {
        case SwagGI::SettingField::Kind::Int: j[name] = *static_cast<int*>(f.ptr); break;
        case SwagGI::SettingField::Kind::Float: j[name] = *static_cast<float*>(f.ptr); break;
        case SwagGI::SettingField::Kind::Bool: j[name] = *static_cast<bool*>(f.ptr); break;
        }
    }
    return j;
}

void readContactShadows(const json& j, SwagGI::AOSettings& a) {
    SwagGI::GISettings holder;
    holder.ao = a;
    for (const SwagGI::SettingField& f : holder.fields()) {
        if (!f.name.starts_with("ao.")) continue;
        if (const auto v = j.find(f.name.substr(3)); v != j.end() && v->is_primitive()) switch (f.kind) {
            case SwagGI::SettingField::Kind::Int: *static_cast<int*>(f.ptr) = v->get<int>(); break;
            case SwagGI::SettingField::Kind::Float: *static_cast<float*>(f.ptr) = v->get<float>(); break;
            case SwagGI::SettingField::Kind::Bool: *static_cast<bool*>(f.ptr) = v->get<bool>(); break;
            }
    }
    holder.sanitize();
    a = holder.ao;
}

json writePost(const PostSettings& p) {
    json effects = json::array();
    for (const PostEffect& e : p.effects) effects.push_back(writeEffect(e));
    return {{"enabled", p.enabled},
            {"hdr", p.hdr},
            {"tonemap", writeEffect(p.tonemap)},
            {"bloom", {{"intensity", p.bloom.intensity}, {"threshold", p.bloom.threshold}, {"knee", p.bloom.knee}, {"levels", p.bloom.levels}}},
            {"reflections",
             {{"enabled", p.reflections.enabled}, {"intensity", p.reflections.intensity}, {"maxRoughness", p.reflections.maxRoughness},
              {"maxDistance", p.reflections.maxDistance}, {"thickness", p.reflections.thickness}, {"steps", p.reflections.steps},
              {"halfResolution", p.reflections.halfResolution}}},
            {"lightShafts",
             {{"enabled", p.lightShafts.enabled}, {"intensity", p.lightShafts.intensity}, {"length", p.lightShafts.length},
              {"threshold", p.lightShafts.threshold}, {"decay", p.lightShafts.decay}, {"skyDistance", p.lightShafts.skyDistance}}},
            {"effects", effects}};
}

bool fail(std::string* error, std::string message) {
    if (error) *error = std::move(message);
    return false;
}

} // namespace

ProjectSettings safeSettings(ProjectSettings s) {
    s.lighting.gi.enabled = false;
    s.lighting.contactShadows.enabled = false;
    s.lighting.reflections.enabled = false;
    s.depthPrepass = false;
    s.occlusionCulling = false;
    s.post.enabled = false; // no HDR target, bloom or tonemap pass: the plain 8-bit path
    s.lighting.shadows.resolution = std::min(s.lighting.shadows.resolution, 1024);
    s.lighting.shadows.cascades = std::min(s.lighting.shadows.cascades, 2);
    s.antiAliasing = AntiAliasing::Off;
    s.splitScreenGI = false;
    return s;
}

namespace {

QuickMenu readQuickMenu(const json& j) {
    QuickMenu m;
    for (const json& js : j.value("sections", json::array())) {
        if (!js.is_object() || m.sections.size() >= QuickMenu::kMaxSections) continue;
        QuickMenuSection s;
        s.name = js.value("name", std::string("Section"));
        if (const auto c = js.find("color"); c != js.end() && c->is_array() && c->size() >= 3)
            s.color = {(*c)[0].get<unsigned char>(), (*c)[1].get<unsigned char>(), (*c)[2].get<unsigned char>(), 255};
        s.hidden = js.value("hidden", false);
        s.folder = js.value("folder", std::string());
        for (const json& ji : js.value("items", json::array())) {
            if (!ji.is_object() || s.items.size() >= QuickMenu::kMaxItems) continue;
            s.items.push_back({ji.value("label", std::string()), ji.value("icon", std::string("action")), ji.value("kind", std::string("action")),
                               ji.value("command", std::string())});
        }
        m.sections.push_back(std::move(s));
    }
    return m;
}

json writeQuickMenu(const QuickMenu& m) {
    json sections = json::array();
    for (const QuickMenuSection& s : m.sections) {
        json items = json::array();
        for (const QuickMenuItem& i : s.items) items.push_back({{"label", i.label}, {"icon", i.icon}, {"kind", i.kind}, {"command", i.command}});
        json js{{"name", s.name}, {"color", {s.color.r, s.color.g, s.color.b}}, {"items", items}};
        if (s.hidden) js["hidden"] = true;
        if (!s.folder.empty()) js["folder"] = s.folder;
        sections.push_back(std::move(js));
    }
    return {{"sections", sections}};
}

} // namespace

std::optional<Project> Project::load(const fs::path& path, std::string* error) {
    std::error_code ec;
    const fs::path file = fs::is_directory(path, ec) ? path / kFileName : path;
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        fail(error, "No " + std::string(kFileName) + " in " + file.parent_path().string());
        return std::nullopt;
    }
    try {
        json j = json::parse(in);
        upgrade(j, kSteps, kFormat, "This project", "format"); // throws for a newer engine
        Project p;
        p.root = fs::absolute(file.parent_path(), ec).lexically_normal();
        p.name = j.value("name", p.root.filename().string());
        p.startupScene = j.value("startupScene", p.startupScene);
        if (const auto it = j.find("input"); it != j.end() && it->is_object()) p.input = readInput(*it);
        if (const auto it = j.find("quickMenu"); it != j.end() && it->is_object()) p.quickMenu = readQuickMenu(*it);
        if (const auto it = j.find("plugins"); it != j.end() && it->is_object())
            for (const auto& [name, on] : it->items())
                if (on.is_boolean()) p.plugins[name] = on.get<bool>();
        if (const auto it = j.find("settings"); it != j.end() && it->is_object()) {
            ProjectSettings& s = p.settings;
            s.physicsRate = std::clamp(it->value("physicsRate", s.physicsRate), 10, 1000);
            s.physicsSubSteps = std::clamp(it->value("physicsSubSteps", s.physicsSubSteps), 1, 16);
            s.scriptRate = std::clamp(it->value("scriptRate", s.scriptRate), 1, 1000);
            s.keepPlayChanges = it->value("keepPlayChanges", s.keepPlayChanges);
            s.workerThreads = std::clamp(it->value("workerThreads", s.workerThreads), -1, 64);
            s.localPlayers = std::clamp(it->value("localPlayers", s.localPlayers), 1, kMaxPlayers);
            s.maxPlayers = std::clamp(it->value("maxPlayers", s.maxPlayers), s.localPlayers, kMaxPlayers);
            s.splitScreen = it->value("splitScreen", s.splitScreen);
            s.allowLeaving = it->value("allowLeaving", s.allowLeaving);
            s.splitScreenGI = it->value("splitScreenGI", s.splitScreenGI);
            s.splitLayout = it->value("splitLayout", std::string("sideBySide")) == "stacked" ? SplitLayout::Stacked : SplitLayout::SideBySide;
            s.resolution.scale = std::clamp(it->value("renderScale", s.resolution.scale), 0.1f, 2.0f);
            s.resolution.height = std::clamp(it->value("renderHeight", s.resolution.height), 0, 4320);
            s.resolution.pixelated = it->value("pixelated", s.resolution.pixelated);
            s.nearPlane = std::clamp(it->value("nearPlane", s.nearPlane), 0.001f, 100.0f);
            s.snowDetail = std::clamp(it->value("snowDetail", s.snowDetail), 0.1f, 4.0f);
            s.snowLodDistance = std::clamp(it->value("snowLodDistance", s.snowLodDistance), 1.0f, 500.0f);
            s.snowBudget = std::clamp(it->value("snowBudget", s.snowBudget), 1000, 5000000);
            s.snowMinSize = std::clamp(it->value("snowMinSize", s.snowMinSize), 0.0f, 20.0f);
            s.interactionResolution = std::clamp(it->value("interactionResolution", s.interactionResolution), 128, 2048);
            s.interactionCoverage = std::clamp(it->value("interactionCoverage", s.interactionCoverage), 8.0f, 1024.0f);
            {
                const std::string b = it->value("snowCaps", std::string("auto"));
                s.snowCaps = b == "cpu" ? 1 : b == "gpu" ? 2 : 0;
            }
            s.farPlane = std::clamp(it->value("farPlane", s.farPlane), s.nearPlane * 2.0f, 1.0e6f);
            if (const auto pl = it->find("plugins"); pl != it->end() && pl->is_object())
                for (const auto& [name, value] : pl->items()) s.plugins[name] = value.dump();
            s.maxFps = std::max(0, it->value("maxFps", s.maxFps));
            s.vsync = it->value("vsync", s.vsync);
            s.windowWidth = std::max(320, it->value("windowWidth", s.windowWidth));
            s.windowHeight = std::max(200, it->value("windowHeight", s.windowHeight));
            s.fullscreen = it->value("fullscreen", s.fullscreen);
            const std::string aa = it->value("antiAliasing", std::string(kAntiAliasingNames[0]));
            for (size_t i = 0; i < kAntiAliasingNames.size(); ++i)
                if (kAntiAliasingNames[i] == aa) s.antiAliasing = static_cast<AntiAliasing>(i);
            s.depthPrepass = it->value("depthPrepass", s.depthPrepass);
            s.occlusionCulling = it->value("occlusionCulling", s.occlusionCulling);
            if (const auto r = it->find("retroPrecision"); r != it->end() && r->is_object()) {
                const std::string preset = r->value("preset", std::string("off"));
                for (size_t i = 0; i < kRetroPresetNames.size(); ++i)
                    if (preset == kRetroPresetNames[i]) s.retro.preset = static_cast<RetroPrecision::Preset>(i);
                s.retro.vertexSnap = std::clamp(r->value("vertexSnap", s.retro.vertexSnap), 0, 2160);
                s.retro.worldSnap = std::clamp(r->value("worldSnap", s.retro.worldSnap), 0.0f, 10.0f);
                s.retro.affine = std::clamp(r->value("affine", s.retro.affine), 0.0f, 1.0f);
            }
            if (const auto l = it->find("lod"); l != it->end() && l->is_object()) {
                s.lod.enabled = l->value("enabled", s.lod.enabled);
                s.lod.pixelError = std::clamp(l->value("pixelError", s.lod.pixelError), 0.1f, 50.0f);
                s.lod.fade = std::clamp(l->value("fade", s.lod.fade), 0.0f, 2.0f);
            }
            if (const auto inst = it->find("instancing"); inst != it->end() && inst->is_object()) {
                s.instancing.enabled = inst->value("enabled", s.instancing.enabled);
                s.instancing.minBatch = std::clamp(inst->value("minBatch", s.instancing.minBatch), 2, 1024);
            }
            if (const auto l = it->find("lighting"); l != it->end() && l->is_object()) {
                LightingSettings& lt = s.lighting;
                lt.method = illuminationFrom(l->value("method", std::string(toString(lt.method)))).value_or(lt.method);
                if (const auto sh = l->find("shadows"); sh != l->end() && sh->is_object()) {
                    ShadowSettings& d = lt.shadows;
                    d.cascades = std::clamp(sh->value("cascades", d.cascades), 1, ShadowSettings::kMaxCascades);
                    d.resolution = std::clamp(sh->value("resolution", d.resolution), 256, 8192);
                    d.distance = std::clamp(sh->value("distance", d.distance), 1.0f, 1000.0f);
                    d.splitLambda = std::clamp(sh->value("splitLambda", d.splitLambda), 0.0f, 1.0f);
                    d.bias = sh->value("bias", d.bias);
                    d.normalBias = sh->value("normalBias", d.normalBias);
                    d.softness = std::clamp(sh->value("softness", d.softness), 0, 3);
                    d.strength = std::clamp(sh->value("strength", d.strength), 0.0f, 1.0f);
                    d.blend = std::clamp(sh->value("blend", d.blend), 0.0f, 0.5f);
                    d.farShadows = sh->value("farShadows", d.farShadows);
                    d.farDistance = std::clamp(sh->value("farDistance", d.farDistance), 20.0f, 5000.0f);
                }
                if (const auto gi = l->find("gi"); gi != l->end() && gi->is_object()) readGI(*gi, lt.gi);
                if (const auto bl = l->find("blobs"); bl != l->end() && bl->is_object()) readBlobs(*bl, lt.blobs);
                if (const auto cs = l->find("contactShadows"); cs != l->end() && cs->is_object()) readContactShadows(*cs, lt.contactShadows);
                if (const auto rf = l->find("reflections"); rf != l->end() && rf->is_object()) readReflections(*rf, lt.reflections);
                if (const auto em = l->find("emitters"); em != l->end() && em->is_object()) {
                    lt.emitters.enabled = em->value("enabled", lt.emitters.enabled);
                    lt.emitters.range = std::clamp(em->value("range", lt.emitters.range), 0.5f, 100.0f);
                }
            }
            if (const auto po = it->find("post"); po != it->end() && po->is_object()) readPost(*po, s.post);
        }
        return p;
    } catch (const json::exception& ex) {
        fail(error, std::string(kFileName) + ": " + ex.what());
        return std::nullopt;
    } catch (const std::runtime_error& ex) {
        fail(error, ex.what());
        return std::nullopt;
    }
}

bool Project::save(std::string* error) const {
    const ProjectSettings& s = settings;
    const ShadowSettings& sh = s.lighting.shadows;
    json j{{"format", kFormat},
                 {"name", name},
                 {"startupScene", startupScene},
                 {"input", writeInput(input)},
                 {"plugins", plugins},
                 {"settings",
                  {{"physicsRate", s.physicsRate}, {"physicsSubSteps", s.physicsSubSteps}, {"scriptRate", s.scriptRate}, {"keepPlayChanges", s.keepPlayChanges}, {"workerThreads", s.workerThreads}, {"localPlayers", s.localPlayers}, {"maxPlayers", s.maxPlayers},
                   {"splitScreen", s.splitScreen}, {"allowLeaving", s.allowLeaving}, {"splitScreenGI", s.splitScreenGI}, {"splitLayout", s.splitLayout == SplitLayout::Stacked ? "stacked" : "sideBySide"},
                   {"renderScale", s.resolution.scale}, {"renderHeight", s.resolution.height}, {"pixelated", s.resolution.pixelated}, {"nearPlane", s.nearPlane}, {"farPlane", s.farPlane}, {"snowCaps", s.snowCaps == 1 ? "cpu" : s.snowCaps == 2 ? "gpu" : "auto"}, {"snowDetail", s.snowDetail}, {"snowLodDistance", s.snowLodDistance}, {"snowBudget", s.snowBudget}, {"snowMinSize", s.snowMinSize}, {"interactionResolution", s.interactionResolution}, {"interactionCoverage", s.interactionCoverage},
                   {"maxFps", s.maxFps}, {"vsync", s.vsync}, {"windowWidth", s.windowWidth},
                   {"windowHeight", s.windowHeight}, {"fullscreen", s.fullscreen},
                   {"antiAliasing", kAntiAliasingNames[static_cast<size_t>(s.antiAliasing)]}, {"depthPrepass", s.depthPrepass}, {"occlusionCulling", s.occlusionCulling},
                   {"retroPrecision", {{"preset", kRetroPresetNames[static_cast<size_t>(s.retro.preset)]}, {"vertexSnap", s.retro.vertexSnap}, {"worldSnap", s.retro.worldSnap}, {"affine", s.retro.affine}}},
                   {"lod", {{"enabled", s.lod.enabled}, {"pixelError", s.lod.pixelError}, {"fade", s.lod.fade}}},
                   {"instancing", {{"enabled", s.instancing.enabled}, {"minBatch", s.instancing.minBatch}}},
                   {"lighting",
                    {{"method", toString(s.lighting.method)},
                     {"shadows",
                      {{"cascades", sh.cascades}, {"resolution", sh.resolution}, {"distance", sh.distance},
                       {"splitLambda", sh.splitLambda}, {"bias", sh.bias}, {"normalBias", sh.normalBias},
                       {"softness", sh.softness}, {"strength", sh.strength}, {"blend", sh.blend},
                       {"farShadows", sh.farShadows}, {"farDistance", sh.farDistance}}},
                     {"blobs", writeBlobs(s.lighting.blobs)},
                     {"gi", writeGI(s.lighting.gi)},
                     {"emitters", {{"enabled", s.lighting.emitters.enabled}, {"range", s.lighting.emitters.range}}},
                     {"contactShadows", writeContactShadows(s.lighting.contactShadows)},
                     {"reflections", writeReflections(s.lighting.reflections)}}},
                   {"post", writePost(s.post)}}}};
    for (const auto& [plugin, text] : s.plugins)
        if (json v = json::parse(text, nullptr, false); !v.is_discarded()) j["settings"]["plugins"][plugin] = std::move(v);
    if (!(quickMenu == QuickMenu::defaults())) j["quickMenu"] = writeQuickMenu(quickMenu); // the defaults stay out (so they can improve)
    const std::string text = j.dump(2) + '\n';
    { // unchanged: leave the file (and its timestamp) alone
        std::ifstream in(file(), std::ios::binary);
        std::ostringstream was;
        was << in.rdbuf();
        if (in && was.str() == text) return true;
    }
    std::ofstream out(file(), std::ios::binary | std::ios::trunc);
    out << text;
    return out ? true : fail(error, "Couldn't write " + file().string());
}

std::optional<Project> Project::create(const fs::path& root, std::string name, std::string* error) {
    std::error_code ec;
    if (fs::exists(root / kFileName, ec)) {
        fail(error, "There's already a project in " + root.string());
        return std::nullopt;
    }
    Project p;
    p.root = fs::absolute(root, ec).lexically_normal();
    p.name = std::move(name);
    for (const char* folder : kAssetFolders) fs::create_directories(p.assets() / folder, ec);
    if (ec) {
        fail(error, "Couldn't create " + p.assets().string() + ": " + ec.message());
        return std::nullopt;
    }
    std::ofstream(p.root / ".gitignore") << ".engine/\nPackaged/\n"; // editor scratch and caches; packaged games
    if (!p.save(error)) return std::nullopt;
    return p;
}

nlohmann::json postToJson(const PostSettings& p) { return writePost(p); }
void postFromJson(const nlohmann::json& j, PostSettings& p) { readPost(j, p); }

} // namespace eng
