#include "LevelEdit.hpp"

#include "CoopCard.hpp"
#include "CoopHistory.hpp"
#include "EditActions.hpp"
#include "panels/Panels.hpp"

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <filesystem>
#include <variant>
#include <engine/core/Platform.hpp>
#include <engine/game/Fields.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/game/Registry.hpp>
#include <engine/script/ScriptSystem.hpp>
#include <engine/scene/ComponentJson.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/scene/Sequence.hpp>

namespace webedit {

using json = nlohmann::json;
using eng::EntityId;

namespace {

json fail(std::string why, int status = 400) { return {{"error", std::move(why)}, {"status", status}}; }

std::string nameOf(const eng::Scene& scene, entt::entity e) {
    const auto* tag = scene.registry().try_get<eng::Tag>(e);
    return tag && !tag->name.empty() ? tag->name : "Entity";
}

// A dotted path into a component's JSON, numbers indexing lists ("options.0.label").
json* walk(json& j, std::string_view path) {
    json* at = &j;
    while (!path.empty()) {
        const size_t dot = std::min(path.find('.'), path.size());
        const std::string key(path.substr(0, dot));
        if (at->is_array()) {
            char* end = nullptr;
            const unsigned long i = std::strtoul(key.c_str(), &end, 10);
            if (end == key.c_str() || *end || i >= at->size()) return nullptr;
            at = &(*at)[i];
        } else if (at->is_object()) {
            const auto it = at->find(key);
            if (it == at->end()) return nullptr;
            at = &*it;
        } else {
            return nullptr;
        }
        path.remove_prefix(std::min(dot + 1, path.size()));
    }
    return at;
}

// A game component's fields, for the page: named choices (enums), entities to pick (references), tips,
// slider ranges; by path, into its lists ("options.0.button").
struct FieldMeta : eng::Fields {
    using Fields::field;
    json& out;
    const json& entities;
    std::string prefix;
    FieldMeta(json& o, const json& ents, std::string p) : out(o), entities(ents), prefix(std::move(p)) {}
    json& at(const char* n) { return out[prefix + n]; }
    void info(const char* n, const eng::FieldInfo& i) {
        json& m = at(n);
        if (i.tip) m["tip"] = i.tip;
        if (i.max > i.min) m["min"] = i.min, m["max"] = i.max;
    }
    void field(const char* n, bool&, const eng::FieldInfo& i) override { info(n, i); }
    void field(const char* n, float&, const eng::FieldInfo& i) override { info(n, i); }
    void field(const char* n, std::string&, const eng::FieldInfo& i) override { info(n, i); }
    void field(const char* n, Vector2&, const eng::FieldInfo& i) override { info(n, i); }
    void field(const char* n, Vector3&, const eng::FieldInfo& i) override { info(n, i); }
    void field(const char* n, Color&, const eng::FieldInfo& i) override { info(n, i); }
    void field(const char* n, int32_t&, const eng::FieldInfo& i) override {
        info(n, i);
        if (!i.names.empty()) {
            json names = json::array();
            for (const char* s : i.names) names.push_back(s);
            at(n)["choices"] = std::move(names);
        }
    }
    void field(const char* n, eng::EntityRef&, const eng::FieldInfo& i) override {
        info(n, i);
        at(n)["choices"] = entities, at(n)["entity"] = true;
    }
    void list(const char* n, void* v, const eng::ListAccess& a, const eng::FieldInfo& i) override {
        info(n, i);
        for (size_t k = 0, size = a.size(v); k < size; ++k) {
            FieldMeta inner(out, entities, prefix + n + "." + std::to_string(k) + ".");
            a.fields(a.at(v, k), inner);
        }
    }
};

json paramJson(const eng::material::ParamDesc& d, const eng::material::ParamValue& v) {
    using T = eng::material::ParamType;
    switch (d.type) {
    case T::Bool: return v.v[0] != 0.0f;
    case T::Int: return static_cast<int>(v.v[0]);
    case T::Float: return v.v[0];
    case T::Texture: return v.texture;
    default: return json(std::vector<float>(v.v.begin(), v.v.begin() + eng::material::components(d.type)));
    }
}

std::optional<eng::material::ParamValue> paramFrom(const eng::material::ParamDesc& d, const json& j) {
    using T = eng::material::ParamType;
    auto v = eng::material::ParamValue::of(d.type);
    if (d.type == T::Texture) {
        if (!j.is_string()) return std::nullopt;
        v.texture = j.get<std::string>();
    } else if (d.type == T::Bool) {
        if (!j.is_boolean()) return std::nullopt;
        v.v[0] = j.get<bool>() ? 1.0f : 0.0f;
    } else if (j.is_number()) {
        v.v[0] = j.get<float>();
    } else if (j.is_array() && j.size() == static_cast<size_t>(eng::material::components(d.type))) {
        for (size_t i = 0; i < j.size(); ++i)
            if (j[i].is_number()) v.v[i] = j[i].get<float>();
    } else {
        return std::nullopt;
    }
    return v;
}

// World Settings as sections: the scene file's "world" keys each belongs to (the rest: plugins', by their key).
struct WorldSection {
    const char* name;
    const char* key;                   // an object in "world"; null: the loose keys below
    std::initializer_list<const char*> loose;
};
const WorldSection kWorldSections[] = {
    {"Sky", "sky", {}},
    {"Lighting", nullptr, {"lightDir", "lightColor", "lightIntensity", "ambientSky", "ambientGround", "ambientIntensity", "fogColor", "fogDensity", "fogHeight", "exposure", "background"}},
    {"Clouds", "clouds", {}},
    {"Weather", "weather", {}},
    {"Players", nullptr, {"playerPrefab"}},
    {"Player Settings", "players", {}},
    {"Physics", nullptr, {"gravity"}},
    {"Partition", "partition", {}},
};
const WorldSection* worldSection(std::string_view name) {
    const auto it = std::ranges::find(kWorldSections, name, &WorldSection::name);
    return it == std::end(kWorldSections) ? nullptr : &*it;
}
bool worldKeyTaken(const std::string& key) {
    for (const WorldSection& s : kWorldSections)
        if ((s.key && key == s.key) || std::ranges::find(s.loose, key) != s.loose.end()) return true;
    return false;
}
json sectionOf(const json& world, const WorldSection& s) {
    if (s.key) return world.value(s.key, json::object());
    json j = json::object();
    for (const char* k : s.loose)
        if (world.contains(k)) j[k] = world[k];
    return j;
}

// Every float in a component's JSON marked in meta ("Comp.path": {float: true}): 1.0 reaches the page as 1, and
// would be stepped as a whole number.
void markFloats(json& meta, const std::string& at, const json& v) {
    if (v.is_number_float()) meta[at]["float"] = true;
    else if (v.is_object()) for (const auto& [k, x] : v.items()) markFloats(meta, at + "." + k, x);
    else if (v.is_array() && !v.empty() && v.front().is_object()) for (size_t i = 0; i < v.size(); ++i) markFloats(meta, at + "." + std::to_string(i), v[i]);
}

bool hiddenComponent(const std::string& name) {
    return name == "Id" || name == "Parent";
} // the page edits names, not identities

} // namespace

const nlohmann::json& LevelEdit::scripts(EditorContext& ctx) const {
    if (now_ - scriptsAt_ < 10.0 && !scripts_.is_null()) return scripts_;
    namespace fs = std::filesystem;
    std::vector<std::string> list{""};
    std::error_code ec;
    const fs::path root = ctx.scripts.scriptRoot();
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->path().extension() == ".swag") list.push_back(eng::utf8Generic(fs::relative(it->path(), root, ec)));
    std::ranges::sort(list);
    scripts_ = list, scriptsAt_ = now_;
    return scripts_;
}

json LevelEdit::world(EditorContext& ctx, int who) const {
    const json w = json::parse(eng::scene_io::worldToJson(ctx.scene));
    json components = json::object(), order = json::array();
    for (const WorldSection& s : kWorldSections) components[s.name] = sectionOf(w, s), order.push_back(s.name);
    for (const auto& [key, v] : w.items()) // plugins' own
        if (!worldKeyTaken(key)) components[key] = v, order.push_back(key);
    const auto names = [](std::initializer_list<const char*> list) {
        json j = json::array();
        int i = 0;
        for (const char* n : list) j.push_back(json::array({i++, n}));
        return j;
    };
    json meta = json::object();
    for (const auto& [comp, v] : components.items()) markFloats(meta, comp, v);
    json choices = {{"Weather.snowShading", names({"Faceted", "Smooth", "Pixel Bands"})}, {"Clouds.quality", names({"Low", "Medium", "High"})}};
    const auto [undo, redo] = ctx.remote.counts ? ctx.remote.counts(who) : std::pair<size_t, size_t>{0, 0};
    return {{"id", "world"}, {"name", "World Settings"}, {"world", true}, {"components", components}, {"order", order},
            {"addable", json::array()}, {"removable", json::array()}, {"choices", choices}, {"meta", meta},
            {"held", ""}, {"undo", undo}, {"redo", redo}};
}

json LevelEdit::setWorld(EditorContext& ctx, const json& args) {
    const std::string comp = args.value("component", std::string{}), path = args.value("path", std::string{});
    json w = json::parse(eng::scene_io::worldToJson(ctx.scene));
    const WorldSection* s = worldSection(comp);
    json* target = nullptr;
    if (s && !s->key) { // a loose key: the path's first part
        const std::string first = path.substr(0, path.find('.'));
        if (std::ranges::find(s->loose, first) == s->loose.end()) return fail("No " + comp + "." + path, 404);
        target = walk(w, path);
    } else {
        json* section = walk(w, s ? s->key : comp);
        target = section && !path.empty() ? walk(*section, path) : section;
    }
    if (!target || !args.contains("value")) return fail("No " + comp + "." + path, 404);
    if (target->is_number() && !args["value"].is_number()) return fail(comp + "." + path + " takes a number");
    *target = args["value"];
    try {
        eng::scene_io::worldFromJson(ctx.scene, w.dump());
    } catch (const std::exception& ex) {
        return fail(std::string("The editor didn't take that value: ") + ex.what());
    }
    worldChanged_ = now_;
    if (args.value("done", false) && ctx.actions) ctx.actions->commit(), worldChanged_ = -1.0;
    const json now = json::parse(eng::scene_io::worldToJson(ctx.scene));
    return {{"component", comp}, {"value", s ? sectionOf(now, *s) : now.value(comp, json())}, {"name", "World Settings"}};
}

int LevelEdit::member(const std::string& name) {
    const auto [it, made] = members_.try_emplace(name, kFirstMember + static_cast<int>(members_.size()));
    return it->second;
}

void LevelEdit::finish(EditorContext& ctx, int who) {
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (it->member != who) {
            ++it;
            continue;
        }
        if (ctx.remote.record) ctx.remote.record(it->member, it->label, it->id, it->before);
        it = pending_.erase(it);
    }
}

void LevelEdit::tick(EditorContext& ctx, double now) {
    now_ = now;
    std::vector<int> done;
    for (const Pending& p : pending_)
        if (now - p.last > kPause) done.push_back(p.member);
    for (const int m : done)
        finish(ctx, m);
    if (worldChanged_ >= 0.0 && now - worldChanged_ > kPause) { // a World Settings drag paused: one undo step
        if (ctx.actions) ctx.actions->commit();
        worldChanged_ = -1.0;
    }
}

json LevelEdit::entity(EditorContext& ctx, EntityId id, int who) const {
    eng::Scene& scene = ctx.scene;
    const entt::entity e = scene.find(id);
    if (e == entt::null) return fail("It isn't in the level any more", 404);
    json components = json::object(), order = json::array(), addable = json::array(), removable = json::array();
    const json all = eng::scene_io::componentsJson(scene, e);
    for (auto it = all.begin(); it != all.end(); ++it) {
        if (hiddenComponent(it.key())) continue;
        components[it.key()] = *it;
        order.push_back(it.key());
    }
    std::stable_partition(order.begin(), order.end(), [](const json& n) { return n == "Tag" || n == "Transform"; }); // its name and where it is first
    for (const editor::CoopCard::Addable& a : editor::CoopCard::addables())
        (a.has(scene, e, a.name) ? removable : addable).push_back(a.name);
    json choices = json::object();
    json entities = json::array({json::array({"", "(none)"})}); // for entity references
    for (const auto x : scene.registry().view<const eng::Tag>()) entities.push_back(json::array({scene.idOf(x).str(), nameOf(scene, x)}));
    json meta = json::object(); // tips and ranges, by "Component.path"
    for (auto& [comp, j] : components.items()) {
        if (!j.is_object()) continue;
        if (const eng::game::ComponentType* t = eng::game::registry().component(comp)) { // a game component: its fields say it all
            if (void* data = t->get(scene.registry(), e)) {
                json m = json::object();
                FieldMeta visit(m, entities, "");
                t->fields(data, visit);
                for (auto& [path, info] : m.items()) {
                    if (info.contains("choices")) choices[comp + "." + path] = info["choices"], info.erase("choices");
                    if (!info.empty()) meta[comp + "." + path] = info;
                }
            }
            continue;
        }
        for (const auto& [key, v] : j.items()) // named values (a collider's shape, a body's type, a mesh's material)
            if (v.is_string())
                if (auto names = editor::CoopCard::choicesFor(scene, e, comp, key); !names.empty()) choices[comp + "." + key] = std::move(names);
    }
    for (const auto& [comp, v] : components.items()) markFloats(meta, comp, v);
    if (const auto* script = scene.registry().try_get<eng::Script>(e)) {
        choices["Script.path"] = scripts(ctx);
        // Its args with the script's defaults filled in (the level file only keeps the ones changed).
        json& args = components["Script"]["args"];
        if (!args.is_object()) args = json::object();
        for (const eng::ScriptArgInfo& a : ctx.scripts.args(script->path)) {
            if (std::holds_alternative<eng::EntityRef>(a.value)) choices["Script.args." + a.name + ".entity"] = entities;
            if (args.contains(a.name)) continue;
            std::visit(
                [&]<class T>(const T& x) {
                    if constexpr (std::is_same_v<T, eng::EntityRef>) args[a.name] = json{{"entity", x ? json(x.id.str()) : json("")}};
                    else if constexpr (std::is_same_v<T, Color>) args[a.name] = json::array({x.r, x.g, x.b, x.a});
                    else args[a.name] = x;
                },
                a.value);
        }
        if (args.empty()) components["Script"].erase("args");
    }
    const auto [undo, redo] = ctx.remote.counts ? ctx.remote.counts(who) : std::pair<size_t, size_t>{0, 0};
    const int held = ctx.remote.holder ? ctx.remote.holder(id) : -1;
    return {{"id", id.str()},
            {"name", nameOf(scene, e)},
            {"components", components},
            {"order", order},
            {"addable", addable}, {"removable", removable},
            {"choices", choices}, {"meta", meta},
            {"held", held >= 0 ? "P" + std::to_string(held + 1) : ""},
            {"undo", undo},
            {"redo", redo}};
}

json LevelEdit::handle(EditorContext& ctx, const std::string& action, const json& args) {
    eng::Scene& scene = ctx.scene;
    const int who = member(args.value("name", std::string("someone")));
    const auto idArg = EntityId::parse(args.value("id", std::string{}));
    const entt::entity e = idArg ? scene.find(*idArg) : entt::null;
    const auto heldBy = [&]() -> int { return idArg && ctx.remote.holder ? ctx.remote.holder(*idArg) : -1; };

    if (action == "tree") {
        auto& reg = scene.registry();
        std::map<entt::entity, std::vector<entt::entity>> kids; // one pass, not childrenOf() per entity
        std::vector<entt::entity> roots;
        for (const entt::entity x : reg.view<const eng::Tag>()) {
            const entt::entity p = eng::hierarchy::parentOf(reg, x);
            (p == entt::null ? roots : kids[p]).push_back(x);
        }
        const auto byId = [&](entt::entity a, entt::entity b) {
            return scene.idOf(a).value < scene.idOf(b).value;
        };
        std::ranges::sort(roots, byId);
        json list = json::array();
        const auto walk = [&](auto& self, entt::entity x, int depth, const std::string& parent) -> void {
            const EntityId id = scene.idOf(x);
            const int held = ctx.remote.holder ? ctx.remote.holder(id) : -1;
            list.push_back({{"id", id.str()},
                            {"name", nameOf(scene, x)},
                            {"parent", parent},
                            {"depth", depth},
                            {"held", held >= 0 ? "P" + std::to_string(held + 1) : ""}});
            auto& c = kids[x];
            std::ranges::sort(c, byId);
            for (const entt::entity k : c)
                self(self, k, depth + 1, id.str());
        };
        for (const entt::entity r : roots)
            walk(walk, r, 0, "");
        return {{"entities", list}};
    }
    if (action == "undo" || action == "redo") {
        finish(ctx, who);
        const std::string what = ctx.remote.step ? ctx.remote.step(who, action == "undo") : std::string{};
        const auto [u, r] = ctx.remote.counts ? ctx.remote.counts(who) : std::pair<size_t, size_t>{0, 0};
        return {{"label", what}, {"undo", u}, {"redo", r}};
    }
    if (action.starts_with("material")) { // a material instance's parameters (MeshRenderer's Edit material)
        if (!ctx.materials) return fail("No materials here");
        const std::string key = args.value("key", std::string{});
        eng::MaterialInstance* inst = key.empty() ? nullptr : ctx.materials->instance(key);
        if (!inst) return fail("No material " + key, 404);
        const eng::MaterialProgram& prog = ctx.materials->program(inst->material);
        const bool editable = !key.starts_with("engine:") && key.ends_with(eng::material::kInstanceExt);
        if (action != "material") {
            if (!editable) return fail("The engine's materials can't be changed (pick or make one in the project)", 403);
            const std::string name = args.value("param", std::string{});
            const auto d = std::ranges::find(prog.params, name, &eng::material::ParamDesc::name);
            if (d == prog.params.end()) return fail("No parameter " + name, 404);
            if (action == "materialreset") inst->reset(name);
            else if (const auto v = paramFrom(*d, args.value("value", json()))) inst->set(name, *v);
            else return fail("That isn't a value for " + name);
            if (args.value("done", true) && !ctx.materials->save(*inst)) return fail("Couldn't save " + key, 500);
        }
        json params = json::array();
        for (const auto& d : prog.params) {
            if (d.hidden) continue;
            json p = {{"name", d.name},     {"label", d.label}, {"group", d.group},           {"value", paramJson(d, inst->value(d))},
                      {"default", paramJson(d, d.value)}, {"set", inst->overrides.contains(d.name)}, {"color", d.color},
                      {"type", static_cast<int>(d.type)}};
            if (d.hasRange()) p["min"] = d.min, p["max"] = d.max;
            if (!d.options.empty()) p["options"] = d.options;
            params.push_back(std::move(p));
        }
        return {{"key", key}, {"master", inst->material}, {"editable", editable}, {"params", params}};
    }
    if (args.value("id", std::string{}) == "world") {
        if (action == "entity") return world(ctx, who);
        if (action == "set") return setWorld(ctx, args);
        return fail("World Settings can't be " + action, 400);
    }
    if (e == entt::null) return fail("It isn't in the level any more", 404);
    if (action == "entity") return entity(ctx, *idArg, who);
    if (const int held = heldBy(); held >= 0)
        return fail("P" + std::to_string(held + 1) + " is holding it", 409);

    const std::string component = args.value("component", std::string{});
    if (action == "set") {
        const std::string path = args.value("path", std::string{}); // "": the whole component (a name: Tag)
        if (component.empty() || hiddenComponent(component)) return fail("Which value?");
        auto j = eng::scene_io::componentJson(scene, e, component);
        const bool scriptArg = component == "Script" && path.starts_with("args."); // may only be a default so far
        if (!j || (!path.empty() && !scriptArg && !walk(*j, path)) || (path.empty() && j->is_object())) return fail("No " + component + "." + path, 404);
        // One drag, one undo step: the first change keeps what it was.
        auto p = std::ranges::find_if(pending_,
                                      [&](const Pending& x) { return x.member == who && x.id == *idArg; });
        if (p == pending_.end()) {
            finish(ctx, who); // a different entity: the last one's step is done
            pending_.push_back({who, *idArg, editor::CoopHistory::capture(scene, e),
                                nameOf(scene, e) + ": " + component + (path.empty() ? "" : "." + path), now_});
            p = std::prev(pending_.end());
        }
        p->last = now_;
        if (path.empty()) *j = args.at("value");
        else if (json* at = walk(*j, path)) *at = args.at("value");
        else eng::seq::set(*j, path, args.at("value")); // a script arg that was only a default
        if (!eng::scene_io::setComponentJson(scene, e, component, *j))
            return fail("The editor didn't take that value");
        if (args.value("done", false)) finish(ctx, who);
        const auto now = eng::scene_io::componentJson(scene, e, component);
        return {{"component", component}, {"value", now ? *now : json()}, {"name", nameOf(scene, e)}};
    }
    if (action == "add" || action == "remove") {
        const auto list = editor::CoopCard::addables();
        const auto a = std::ranges::find(list, component, &editor::CoopCard::Addable::name);
        if (a == list.end())
            return fail("Not a component that can be " + std::string(action == "add" ? "added" : "removed") +
                        ": " + component);
        if ((action == "add") == a->has(scene, e, a->name)) return entity(ctx, *idArg, who); // already so
        finish(ctx, who);
        const std::string before = editor::CoopHistory::capture(scene, e);
        (action == "add" ? a->add : a->remove)(scene, e, a->name);
        if (ctx.remote.record)
            ctx.remote.record(who,
                              (action == "add" ? "Add " : "Remove ") + component + " to " + nameOf(scene, e),
                              *idArg, before);
        return entity(ctx, *idArg, who);
    }
    return fail("Unknown action " + action, 404);
}

} // namespace webedit
