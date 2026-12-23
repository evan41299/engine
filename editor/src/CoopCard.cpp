#include "CoopCard.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

#include <raylib.h>
#include <raymath.h>

#include <engine/game/Registry.hpp>
#include <engine/scene/ComponentJson.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Particles.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "CoopHistory.hpp"

using namespace eng;
using json = nlohmann::json;

namespace editor {
namespace {

constexpr const char* kAxes[]{"x", "y", "z", "w"};
constexpr const char* kChannels[]{"r", "g", "b", "a"};
constexpr const char* kAngles[]{"pitch", "yaw", "roll"};

std::string fmt(const char* f, double v) {
    char b[48];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

bool isColor(const json& a) {
    return a.is_array() && (a.size() == 3 || a.size() == 4) &&
           std::ranges::all_of(a, [](const json& v) { return v.is_number_integer() && v.get<int>() >= 0 && v.get<int>() <= 255; });
}

void flatten(Scene& scene, entt::entity e, const std::string& comp, const json& v, const json::json_pointer& at, const std::string& label, int depth,
             std::vector<CoopCard::Row>& out) {
    using K = CoopCard::Row::Kind;
    const auto row = [&](K k, std::string text, std::string shown) {
        CoopCard::Row r;
        r.kind = k, r.label = std::move(text), r.component = comp, r.path = at, r.value = std::move(shown), r.depth = depth;
        return r;
    };
    if (comp == "Transform" && label == "rotation" && v.is_array() && v.size() == 4) { // degrees, not a quaternion
        const Vector3 eu = Vector3Scale(QuaternionToEuler({v[0], v[1], v[2], v[3]}), RAD2DEG);
        const float deg[]{eu.x, eu.y, eu.z};
        for (int i = 0; i < 3; ++i) {
            CoopCard::Row r = row(K::Angle, std::string("rotation ") + kAngles[i], fmt("%.0f deg", deg[i]));
            r.axis = i;
            out.push_back(std::move(r));
        }
        return;
    }
    if (v.is_boolean()) return out.push_back(row(K::Toggle, label, v.get<bool>() ? "on" : "off"));
    if (v.is_number_integer()) return out.push_back(row(K::Integer, label, std::to_string(v.get<long long>())));
    if (v.is_number()) return out.push_back(row(K::Number, label, fmt("%.2f", v.get<double>())));
    if (v.is_string()) {
        const std::string key = at.empty() ? label : at.back();
        CoopCard::Row r = row(K::Text, label, v.get<std::string>());
        r.choices = CoopCard::choicesFor(scene, e, comp, key);
        if (!r.choices.empty()) r.kind = K::Choice;
        return out.push_back(std::move(r));
    }
    if (depth > 3) return;
    if (v.is_array()) {
        const bool color = isColor(v), small = v.size() <= 4 && std::ranges::all_of(v, [](const json& x) { return x.is_number(); });
        for (size_t i = 0; i < v.size() && i < 16; ++i) {
            const std::string name = color ? label + " " + kChannels[i] : small ? label + " " + kAxes[i] : label + "[" + std::to_string(i) + "]";
            flatten(scene, e, comp, v[i], at / i, name, depth + (small ? 0 : 1), out);
        }
        return;
    }
    if (v.is_object())
        for (const auto& [k, x] : v.items()) flatten(scene, e, comp, x, at / k, label.empty() ? k : label + "." + k, depth, out);
}

struct EnumNames : Fields { // a game component field's enum names
    using Fields::field;
    std::string key;
    std::vector<std::string> names;
    void field(const char* n, int32_t&, const FieldInfo& info) override {
        if (key == n)
            for (const char* s : info.names) names.emplace_back(s);
    }
};

template <class C>
CoopCard::Addable builtIn() {
    return {C::kName, [](Scene& s, entt::entity e, const std::string&) { return s.registry().all_of<C>(e); },
            [](Scene& s, entt::entity e, const std::string&) {
                if constexpr (std::is_same_v<C, MeshRenderer>) s.registry().emplace<C>(e, MeshRenderer{s.assets().model("builtin:cube"), WHITE, {}, false});
                else s.registry().emplace<C>(e);
            }};
}

// A script arg's value as the entity has it (an override, else the script's default; numbers follow
// the script when it changed an arg's type), as the inspector does.
ScriptValue argValue(const Script& s, const ScriptArgInfo& a) {
    const auto it = s.args.find(a.name);
    ScriptValue v = it != s.args.end() ? it->second : a.value;
    if (v.index() == a.value.index()) return v;
    if (const auto* d = std::get_if<double>(&v); d && std::holds_alternative<int64_t>(a.value)) return static_cast<int64_t>(std::llround(*d));
    if (const auto* i = std::get_if<int64_t>(&v); i && std::holds_alternative<double>(a.value)) return static_cast<double>(*i);
    return a.value;
}

} // namespace

std::vector<CoopCard::Addable> CoopCard::addables() {
    std::vector<Addable> out{builtIn<MeshRenderer>(),     builtIn<RigidBody>(),    builtIn<Collider>(),       builtIn<Script>(),
                             builtIn<Light>(),            builtIn<ParticleEmitter>(), builtIn<CameraComponent>(), builtIn<CameraArm>(),
                             builtIn<Owner>(),            builtIn<PlayerStart>(),  builtIn<PlanarReflection>(), builtIn<Streaming>(),
                             builtIn<PostProcess>(),      builtIn<SequencePlayer>()};
    for (const game::ComponentType& t : game::registry().components()) // the game's C++ components
        out.push_back({t.name, [](Scene& s, entt::entity e, const std::string& n) { const auto* c = game::registry().component(n); return c && c->get(s.registry(), e); },
                       [](Scene& s, entt::entity e, const std::string& n) { if (const auto* c = game::registry().component(n)) c->emplace(s.registry(), e); }});
    return out;
}

void CoopCard::scriptRows(Scene& scene, entt::entity e, std::vector<Row>& out) const {
    const Script& s = scene.registry().get<Script>(e);
    Row path;
    path.kind = Row::Kind::Text, path.label = "script", path.component = "Script", path.value = s.path.empty() ? "(none)" : s.path, path.depth = 1;
    out.push_back(path);
    if (s.path.empty()) return;
    for (const ScriptArgInfo& a : scripts_->args(s.path)) {
        Row r;
        r.component = "Script", r.arg = a.name, r.label = a.label.empty() ? a.name : a.label, r.depth = 1;
        const ScriptValue v = argValue(s, a);
        if (const auto* b = std::get_if<bool>(&v)) r.kind = Row::Kind::Toggle, r.value = *b ? "on" : "off";
        else if (const auto* i = std::get_if<int64_t>(&v)) r.kind = Row::Kind::Integer, r.value = std::to_string(*i);
        else if (const auto* d = std::get_if<double>(&v)) r.kind = Row::Kind::Number, r.value = fmt("%.2f", *d);
        else if (const auto* str = std::get_if<std::string>(&v)) r.kind = Row::Kind::Text, r.value = *str;
        else if (const auto* c = std::get_if<EntityRef>(&v)) {
            const entt::entity t = c->id ? scene.find(c->id) : entt::null;
            const auto* tag = t != entt::null ? scene.registry().try_get<Tag>(t) : nullptr;
            r.kind = Row::Kind::Text, r.value = tag ? tag->name : "(none)";
        } else if (const auto* col = std::get_if<Color>(&v)) {
            const unsigned char ch[]{col->r, col->g, col->b, col->a};
            for (int k = 0; k < 4; ++k) {
                Row cr = r;
                cr.kind = Row::Kind::Integer, cr.channel = k, cr.label = r.label + " " + kChannels[k], cr.value = std::to_string(ch[k]);
                out.push_back(std::move(cr));
            }
            continue;
        }
        out.push_back(std::move(r));
    }
}

bool CoopCard::editArg(Scene& scene, entt::entity e, const Row& r, float a, int step, bool press) {
    Script& s = scene.registry().get<Script>(e);
    const auto& infos = scripts_->args(s.path);
    const auto info = std::ranges::find(infos, r.arg, &ScriptArgInfo::name);
    if (info == infos.end()) return false;
    ScriptValue v = argValue(s, *info);
    const auto clampTo = [&](double x) { return info->hasRange() ? std::clamp(x, static_cast<double>(info->min), static_cast<double>(info->max)) : x; };
    const auto wholes = [&](float rate) {
        carry_ += a * rate;
        const auto w = static_cast<long long>(carry_);
        carry_ -= static_cast<float>(w);
        return w;
    };
    bool changed = false;
    if (auto* b = std::get_if<bool>(&v); b && (press || step)) *b = !*b, changed = true;
    else if (auto* d = std::get_if<double>(&v)) {
        const double span = info->hasRange() ? static_cast<double>(info->max - info->min) * 0.5 : std::max(std::abs(*d), 1.0) * 1.5;
        const double now = clampTo(*d + static_cast<double>(a) * span + step * (info->hasRange() ? span * 0.1 : 0.1));
        if (now != *d) *d = std::round(now * 1000.0) / 1000.0, changed = true;
    } else if (auto* i = std::get_if<int64_t>(&v)) {
        const auto now = static_cast<int64_t>(clampTo(static_cast<double>(*i + wholes(6.0f) + step)));
        if (now != *i) *i = now, changed = true;
    } else if (auto* c = std::get_if<Color>(&v); c && r.channel >= 0) {
        unsigned char* ch[]{&c->r, &c->g, &c->b, &c->a};
        const auto now = static_cast<unsigned char>(std::clamp<long long>(*ch[r.channel] + wholes(160.0f) + step * 8, 0, 255));
        if (now != *ch[r.channel]) *ch[r.channel] = now, changed = true;
    }
    if (!changed) return false;
    s.args[r.arg] = v;
    scripts_->applyArgs(e); // live while simulating; otherwise used at the next Play
    return true;
}

std::vector<std::string> CoopCard::choicesFor(Scene& scene, entt::entity e, const std::string& component, const std::string& key) {
    static const std::map<std::pair<std::string, std::string>, std::vector<std::string>> builtIn{
        {{"RigidBody", "type"}, {"static", "kinematic", "dynamic"}},
        {{"Collider", "shape"}, {"box", "sphere", "capsule", "hull"}},
        {{"Light", "type"}, {"point", "spot"}},
        {{"Light", "function"}, {"none", "pulse", "strobe", "siren", "blinds", "leaves", "caustics"}},
        {{"ParticleEmitter", "shape"}, {"point", "sphere", "box"}},
    };
    if (const auto it = builtIn.find({component, key}); it != builtIn.end()) return it->second;
    if (const game::ComponentType* t = game::registry().component(component))
        if (void* c = t->get(scene.registry(), e)) {
            EnumNames n;
            n.key = key;
            t->fields(c, n);
            return n.names;
        }
    return {};
}

void CoopCard::open(Scene& scene, entt::entity e, ScriptSystem* scripts) {
    scripts_ = scripts, adding_ = false, held_ = 0.0f;
    open_ = scene.registry().valid(e);
    if (!open_) return;
    id_ = scene.idOf(e);
    before_ = CoopHistory::capture(scene, e);
    const auto* tag = scene.registry().try_get<Tag>(e);
    title_ = tag && !tag->name.empty() ? tag->name : "Entity";
    cursor_ = 0, carry_ = 0.0f;
    expanded_ = {"Transform"};
}

std::vector<CoopCard::Row> CoopCard::rows(Scene& scene) const {
    std::vector<Row> out;
    const entt::entity e = scene.find(id_);
    if (!open_ || e == entt::null) return out;
    if (adding_) { // what it doesn't have yet
        for (const Addable& a : addables())
            if (!a.has(scene, e, a.name)) {
                Row r;
                r.kind = Row::Kind::Add, r.label = a.name, r.component = a.name;
                out.push_back(std::move(r));
            }
        return out;
    }
    const json all = scene_io::componentsJson(scene, e);
    for (const auto& [comp, v] : all.items()) {
        if (comp == "Id" || comp == "Tag") continue;
        const bool open = expanded_.contains(comp);
        Row head;
        head.kind = Row::Kind::Component, head.label = comp, head.component = comp, head.path = json::json_pointer("/" + comp), head.value = open ? "-" : "+";
        out.push_back(std::move(head));
        if (open && comp == "Script" && scripts_) scriptRows(scene, e, out);
        else if (open) flatten(scene, e, comp, v, json::json_pointer("/" + comp), "", 1, out);
    }
    Row add;
    add.kind = Row::Kind::AddMenu, add.label = "Add component";
    out.push_back(std::move(add));
    Row del;
    del.kind = Row::Kind::Delete, del.label = "Delete";
    out.push_back(std::move(del));
    return out;
}

CoopCard::Outcome CoopCard::update(Scene& scene, const Input& in) {
    const entt::entity e = scene.find(id_);
    if (!open_ || e == entt::null) return open_ = false, Outcome::None;
    using K = Row::Kind;
    if (in.back) {
        if (!adding_) return Outcome::Close;
        adding_ = false;
        return Outcome::None;
    }
    const std::vector<Row> list = rows(scene);
    const int n = static_cast<int>(list.size());
    int& at = adding_ ? addCursor_ : cursor_;
    if (n == 0) return adding_ = false, Outcome::None; // nothing left to add
    if (in.move) at = (at + in.move + n) % n, carry_ = 0.0f, held_ = 0.0f;
    at = std::clamp(at, 0, n - 1);
    const Row& r = list[static_cast<size_t>(at)];
    if (r.kind == K::Delete) return in.press ? Outcome::Delete : Outcome::None;
    if (r.kind == K::AddMenu) {
        if (in.press) adding_ = true, addCursor_ = 0;
        return Outcome::None;
    }
    if (r.kind == K::Add) {
        if (!in.press) return Outcome::None;
        for (const Addable& a : addables())
            if (a.name == r.label) a.add(scene, e, a.name);
        if (scene.simulating()) scene.invalidateBody(e);
        adding_ = false, expanded_.insert(r.label);
        const auto now = rows(scene); // the cursor on what was added
        if (const auto it = std::ranges::find_if(now, [&](const Row& x) { return x.kind == K::Component && x.label == r.label; }); it != now.end())
            cursor_ = static_cast<int>(it - now.begin());
        return Outcome::Changed;
    }
    // The stick: finer near the middle, and faster the longer it's held (x2 after 1 s, x10 after 3 s).
    held_ = std::abs(in.adjust) > 0.2f ? held_ + in.dt : 0.0f;
    const float boost = 1.0f + std::min(held_ * held_, 19.0f);
    const float a = std::abs(in.adjust) > 0.2f ? in.adjust * std::abs(in.adjust) * boost : 0.0f;
    if (!r.arg.empty()) return scripts_ && editArg(scene, e, r, a * in.dt, in.step, in.press) ? Outcome::Changed : Outcome::None;
    if (r.kind == K::Component) {
        if (in.press && !expanded_.erase(r.component)) expanded_.insert(r.component);
        return Outcome::None;
    }
    json all = scene_io::componentsJson(scene, e);
    if (!all.contains(r.path)) return Outcome::None;
    json& v = all[r.path];
    bool changed = false;
    switch (r.kind) {
    case K::Number: {
        const double was = v.get<double>(), rate = std::max(std::abs(was), 1.0) * 1.5;
        const double now = was + static_cast<double>(a) * rate * static_cast<double>(in.dt) + in.step * 0.1;
        if (now != was) v = std::round(now * 1000.0) / 1000.0, changed = true;
        break;
    }
    case K::Integer: {
        const auto parent = r.path.parent_pointer();
        const bool color = all.contains(parent) && isColor(all[parent]);
        carry_ += a * (color ? 160.0f : 6.0f) * in.dt;
        const auto whole = static_cast<long long>(carry_);
        carry_ -= static_cast<float>(whole);
        long long now = v.get<long long>() + whole + in.step * (color ? 8 : 1);
        if (color) now = std::clamp(now, 0LL, 255LL);
        if (now != v.get<long long>()) v = now, changed = true;
        break;
    }
    case K::Toggle:
        if (in.press || in.step) v = !v.get<bool>(), changed = true;
        break;
    case K::Choice:
        if (in.press || in.step) {
            const auto it = std::ranges::find(r.choices, v.get<std::string>());
            const int i = it == r.choices.end() ? 0 : static_cast<int>(it - r.choices.begin());
            const int c = static_cast<int>(r.choices.size());
            v = r.choices[static_cast<size_t>((i + (in.step < 0 ? -1 : 1) + c) % c)], changed = true;
        }
        break;
    case K::Angle:
        if (const float deg = a * 90.0f * in.dt + static_cast<float>(in.step) * 15.0f; deg != 0.0f) {
            static constexpr Vector3 kAxis[]{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            const Quaternion q{v[0], v[1], v[2], v[3]};
            const Quaternion turn = QuaternionFromAxisAngle(kAxis[r.axis], deg * DEG2RAD);
            const Quaternion out = QuaternionNormalize(r.axis == 1 ? QuaternionMultiply(turn, q) : QuaternionMultiply(q, turn)); // yaw around the world's up
            v = {out.x, out.y, out.z, out.w}, changed = true;
        }
        break;
    default: break;
    }
    if (!changed) return Outcome::None;
    scene_io::setComponentJson(scene, e, r.component, all[r.component]);
    if (scene.simulating()) scene.invalidateBody(e);
    return Outcome::Changed;
}

} // namespace editor
