#include "engine/scene/Sequence.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <unordered_map>

#include <raymath.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/core/Platform.hpp"
#include "engine/scene/ComponentJson.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng::seq {

using json = nlohmann::json;

namespace {

constexpr int width(Kind k) {
    switch (k) {
    case Kind::Vec3: return 3;
    case Kind::Vec4:
    case Kind::Color:
    case Kind::Quat: return 4;
    default: return 1;
    }
}
constexpr bool stepped(Kind k) { return k == Kind::Bool; }

constexpr std::array<const char*, 7> kKinds{"float", "int", "bool", "vec3", "vec4", "color", "quat"};
constexpr std::array<const char*, 3> kInterps{"constant", "linear", "smooth"};

template <size_t N> int indexOf(const std::array<const char*, N>& names, const std::string& s, int fallback) {
    for (size_t i = 0; i < N; ++i)
        if (s == names[i]) return static_cast<int>(i);
    return fallback;
}

Quaternion quat(const Value& v) { return {v.v[0], v.v[1], v.v[2], v.v[3]}; }

/// Auto tangent at key i (Catmull-Rom over uneven spacing), flat at the ends and at peaks / dips
/// so a curve never overshoots its keys.
float tangent(const std::vector<Key>& k, size_t i, int c) {
    if (i == 0 || i + 1 >= k.size()) return 0.0f;
    const float a = k[i - 1].value.v[c], b = k[i].value.v[c], n = k[i + 1].value.v[c];
    if ((b - a) * (n - b) <= 0.0f) return 0.0f;
    const float dt = k[i + 1].time - k[i - 1].time;
    return dt > 0.0f ? (n - a) / dt : 0.0f;
}

Value between(const Track& t, size_t i, float time) {
    const Key& a = t.keys[i];
    const Key& b = t.keys[i + 1];
    const float span = b.time - a.time;
    const float u = span > 0.0f ? std::clamp((time - a.time) / span, 0.0f, 1.0f) : 1.0f;
    if (a.interp == Interp::Constant || stepped(t.kind)) return a.value;
    if (t.kind == Kind::Quat) {
        const float s = a.interp == Interp::Smooth ? u * u * (3.0f - 2.0f * u) : u;
        const Quaternion q = QuaternionSlerp(quat(a.value), quat(b.value), s);
        return {{q.x, q.y, q.z, q.w}};
    }
    Value out;
    for (int c = 0; c < width(t.kind); ++c) {
        const float p0 = a.value.v[c], p1 = b.value.v[c];
        if (a.interp == Interp::Linear) {
            out.v[c] = p0 + (p1 - p0) * u;
            continue;
        }
        const float m0 = tangent(t.keys, i, c) * span, m1 = tangent(t.keys, i + 1, c) * span; // Hermite
        const float u2 = u * u, u3 = u2 * u;
        out.v[c] = (2 * u3 - 3 * u2 + 1) * p0 + (u3 - 2 * u2 + u) * m0 + (-2 * u3 + 3 * u2) * p1 + (u3 - u2) * m1;
    }
    return out;
}

ClipEvaluator gClips = nullptr;

json bindingJson(const Binding& b) {
    json j = json::object();
    if (b.id) j["entity"] = b.id.str();
    else j["path"] = b.path;
    if (!b.name.empty()) j["name"] = b.name;
    return j;
}

Binding bindingFrom(const json& j) {
    Binding b;
    if (const auto id = j.find("entity"); id != j.end() && id->is_string())
        if (const auto parsed = EntityId::parse(id->get<std::string>())) b.id = *parsed;
    b.path = j.value("path", std::string{});
    b.name = j.value("name", std::string{});
    return b;
}

} // namespace

Value sample(const Track& t, float time) {
    if (t.keys.empty()) return {};
    if (time <= t.keys.front().time) return t.keys.front().value;
    if (time >= t.keys.back().time) return t.keys.back().value;
    const auto next = std::ranges::upper_bound(t.keys, time, {}, &Key::time);
    return between(t, static_cast<size_t>(next - t.keys.begin()) - 1, time);
}

size_t setKey(Track& t, float time, const Value& value, float frame, std::optional<Interp> interp) {
    const auto near = std::ranges::find_if(t.keys, [&](const Key& k) { return std::fabs(k.time - time) < frame * 0.5f; });
    if (near != t.keys.end()) {
        near->value = value;
        if (interp) near->interp = *interp;
        return static_cast<size_t>(near - t.keys.begin());
    }
    const auto at = std::ranges::upper_bound(t.keys, time, {}, &Key::time);
    // A new key takes its neighbour's interpolation (how this stretch was being animated).
    const Interp in = interp ? *interp : at != t.keys.begin() ? std::prev(at)->interp : t.kind == Kind::Bool ? Interp::Constant : Interp::Smooth;
    return static_cast<size_t>(t.keys.insert(at, Key{time, value, in}) - t.keys.begin());
}

std::optional<Kind> kindOf(std::string_view component, std::string_view property, const json& v) {
    if (v.is_boolean()) return Kind::Bool;
    if (v.is_number_integer()) return Kind::Int;
    if (v.is_number()) return Kind::Float;
    if (!v.is_array() || !std::ranges::all_of(v, [](const json& x) { return x.is_number(); })) return std::nullopt;
    if (v.size() == 3) return Kind::Vec3;
    if (v.size() != 4) return std::nullopt;
    if (component == "Transform" && property == "rotation") return Kind::Quat;
    if (component == "BonePose" && property.ends_with(".rotation")) return Kind::Quat; // a bone turned by hand
    return std::ranges::all_of(v, [](const json& x) { return x.is_number_integer(); }) ? Kind::Color : Kind::Vec4;
}

Value fromJson(Kind kind, const json& j) {
    Value out;
    if (j.is_boolean()) out.v[0] = j.get<bool>() ? 1.0f : 0.0f;
    else if (j.is_number()) out.v[0] = j.get<float>();
    else if (j.is_array())
        for (size_t c = 0; c < std::min<size_t>(j.size(), static_cast<size_t>(width(kind))); ++c)
            if (j[c].is_number()) out.v[c] = j[c].get<float>();
    return out;
}

json toJson(Kind kind, const Value& v, const json& like) {
    switch (kind) {
    case Kind::Bool: return v.v[0] > 0.5f;
    case Kind::Int: return static_cast<int64_t>(std::lround(v.v[0]));
    case Kind::Float: return like.is_number_integer() ? json(std::lround(v.v[0])) : json(v.v[0]);
    case Kind::Color: {
        json a = json::array();
        for (int c = 0; c < 4; ++c) a.push_back(static_cast<int>(std::clamp(std::lround(v.v[c]), 0L, 255L)));
        return a;
    }
    case Kind::Quat: {
        const Quaternion q = QuaternionNormalize(quat(v));
        return {q.x, q.y, q.z, q.w};
    }
    default: {
        json a = json::array();
        for (int c = 0; c < width(kind); ++c) a.push_back(v.v[c]);
        return a;
    }
    }
}

const json* at(const json& j, std::string_view path) {
    const json* cur = &j;
    while (cur && !path.empty()) {
        const size_t dot = path.find('.');
        const std::string key(path.substr(0, dot));
        const auto it = cur->is_object() ? cur->find(key) : cur->end();
        cur = cur->is_object() && it != cur->end() ? &*it : nullptr;
        path = dot == std::string_view::npos ? std::string_view{} : path.substr(dot + 1);
    }
    return cur;
}

void set(json& j, std::string_view path, json value) {
    json* cur = &j;
    for (size_t dot; (dot = path.find('.')) != std::string_view::npos; path = path.substr(dot + 1)) {
        json& next = (*cur)[std::string(path.substr(0, dot))];
        if (!next.is_object()) next = json::object();
        cur = &next;
    }
    (*cur)[std::string(path)] = std::move(value);
}

entt::entity resolve(const Context& ctx, const Binding& b) {
    if (b.id) return ctx.scene.find(b.id);
    const auto& reg = ctx.scene.registry();
    entt::entity e = ctx.root;
    std::string_view path = b.path;
    while (e != entt::null && !path.empty()) {
        const size_t slash = path.find('/');
        const std::string_view name = path.substr(0, slash);
        entt::entity found = entt::null;
        for (const entt::entity c : hierarchy::childrenOf(reg, e))
            if (const auto* tag = reg.try_get<Tag>(c); tag && tag->name == name) found = c;
        e = found;
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
    }
    return e;
}

std::optional<Value> read(const Context& ctx, const Track& t) {
    const entt::entity e = resolve(ctx, t.target);
    if (e == entt::null) return std::nullopt;
    if (t.component == "Transform")
        if (const auto* tf = ctx.scene.registry().try_get<TransformComponent>(e)) {
            if (t.property == "position") return Value{{tf->position.x, tf->position.y, tf->position.z, 0}};
            if (t.property == "rotation") return Value{{tf->rotation.x, tf->rotation.y, tf->rotation.z, tf->rotation.w}};
            if (t.property == "scale") return Value{{tf->scale.x, tf->scale.y, tf->scale.z, 0}};
        }
    const auto j = scene_io::componentJson(ctx.scene, e, t.component);
    const json* v = j ? at(*j, t.property) : nullptr;
    return v ? std::optional(fromJson(t.kind, *v)) : std::nullopt;
}

void apply(const Context& ctx, const Sequence& s, float time) {
    auto& reg = ctx.scene.registry();
    // Tracks on the same component share one read-modify-write of its JSON; transforms go direct.
    struct Pending {
        entt::entity e;
        const std::string* component;
        json value;
    };
    std::vector<Pending> pending;
    for (const Track& t : s.tracks) {
        if (t.muted || t.keys.empty()) continue;
        const entt::entity e = resolve(ctx, t.target);
        if (e == entt::null) continue;
        const Value v = sample(t, time);
        if (auto* tf = t.component == "Transform" ? reg.try_get<TransformComponent>(e) : nullptr) {
            if (t.property == "position") tf->position = {v.v[0], v.v[1], v.v[2]};
            else if (t.property == "rotation") tf->rotation = QuaternionNormalize(quat(v));
            else if (t.property == "scale") tf->scale = {v.v[0], v.v[1], v.v[2]};
            continue;
        }
        auto p = std::ranges::find_if(pending, [&](const Pending& x) { return x.e == e && *x.component == t.component; });
        if (p == pending.end()) {
            auto j = scene_io::componentJson(ctx.scene, e, t.component);
            if (!j) continue;
            pending.push_back({e, &t.component, std::move(*j)});
            p = std::prev(pending.end());
        }
        const json* now = at(p->value, t.property);
        set(p->value, t.property, toJson(t.kind, v, now ? *now : json{}));
    }
    for (const Pending& p : pending) scene_io::setComponentJson(ctx.scene, p.e, *p.component, p.value);
    if (gClips)
        for (const ClipSection& c : s.clips) {
            if (time < c.start || time > c.end) continue;
            const entt::entity e = resolve(ctx, c.target);
            if (e == entt::null) continue;
            float local = c.offset + (time - c.start) * c.rate;
            if (c.loop && c.end > c.start) local = c.offset + std::fmod((time - c.start) * c.rate, (c.end - c.start) * std::fabs(c.rate));
            gClips(ctx.scene, e, c.clip, local);
        }
}

entt::entity cutCamera(const Context& ctx, const Sequence& s, float time) {
    const CameraCut* cut = nullptr;
    for (const CameraCut& c : s.cuts)
        if (c.time <= time + 1e-4f) cut = &c;
    if (!cut) return entt::null;
    const entt::entity e = resolve(ctx, cut->camera);
    return e != entt::null && ctx.scene.registry().all_of<CameraComponent>(e) ? e : entt::null;
}

void setClipEvaluator(ClipEvaluator evaluator) { gClips = evaluator; }

size_t bind(Sequence& s, const Binding& b) {
    const auto it = std::ranges::find_if(s.bindings, [&](const Binding& x) { return x.same(b); });
    if (it != s.bindings.end()) return static_cast<size_t>(it - s.bindings.begin());
    s.bindings.push_back(b);
    return s.bindings.size() - 1;
}

json toJson(const Sequence& s) {
    json bindings = json::array();
    for (const Binding& b : s.bindings) bindings.push_back(bindingJson(b));
    json tracks = json::array();
    for (const Track& t : s.tracks) {
        json keys = json::array();
        for (const Key& k : t.keys) {
            json v = json::array();
            for (int c = 0; c < width(t.kind); ++c) v.push_back(k.value.v[c]);
            keys.push_back({{"t", k.time}, {"v", v}, {"i", kInterps[static_cast<size_t>(k.interp)]}});
        }
        json jt{{"target", bindingJson(t.target)}, {"component", t.component}, {"property", t.property}, {"kind", kKinds[static_cast<size_t>(t.kind)]}, {"keys", keys}};
        if (t.muted) jt["muted"] = true;
        tracks.push_back(std::move(jt));
    }
    json cuts = json::array();
    for (const CameraCut& c : s.cuts) cuts.push_back({{"t", c.time}, {"camera", bindingJson(c.camera)}});
    json clips = json::array();
    for (const ClipSection& c : s.clips)
        clips.push_back({{"target", bindingJson(c.target)}, {"clip", c.clip}, {"start", c.start}, {"end", c.end}, {"offset", c.offset}, {"rate", c.rate}, {"loop", c.loop}});
    return {{"version", 1}, {"length", s.length}, {"fps", s.fps}, {"bindings", bindings}, {"tracks", tracks}, {"cuts", cuts}, {"clips", clips}};
}

Sequence fromJson(const json& j) {
    Sequence s;
    s.length = std::clamp(j.value("length", s.length), 0.01f, 36000.0f);
    s.fps = std::clamp(j.value("fps", s.fps), 1.0f, 240.0f);
    for (const json& b : j.value("bindings", json::array()))
        if (b.is_object()) bind(s, bindingFrom(b));
    for (const json& jt : j.value("tracks", json::array())) {
        if (!jt.is_object()) continue;
        Track t;
        t.target = bindingFrom(jt.value("target", json::object()));
        t.component = jt.value("component", std::string{});
        t.property = jt.value("property", std::string{});
        t.kind = static_cast<Kind>(indexOf(kKinds, jt.value("kind", std::string("float")), 0));
        t.muted = jt.value("muted", false);
        for (const json& k : jt.value("keys", json::array())) {
            if (!k.is_object()) continue;
            t.keys.push_back({k.value("t", 0.0f), fromJson(t.kind, k.value("v", json::array())),
                              static_cast<Interp>(indexOf(kInterps, k.value("i", std::string("smooth")), 2))});
        }
        std::ranges::stable_sort(t.keys, {}, &Key::time);
        if (!t.component.empty() && !t.property.empty()) bind(s, t.target), s.tracks.push_back(std::move(t)); // older files: no bindings list
    }
    for (const json& c : j.value("cuts", json::array()))
        if (c.is_object()) s.cuts.push_back({c.value("t", 0.0f), bindingFrom(c.value("camera", json::object()))});
    std::ranges::stable_sort(s.cuts, {}, &CameraCut::time);
    for (const json& c : j.value("clips", json::array()))
        if (c.is_object())
            s.clips.push_back({bindingFrom(c.value("target", json::object())), c.value("clip", std::string{}), c.value("start", 0.0f), c.value("end", 1.0f),
                               c.value("offset", 0.0f), c.value("rate", 1.0f), c.value("loop", false)});
    return s;
}

bool save(const Sequence& s, const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary);
    out << toJson(s).dump(2) << '\n';
    return static_cast<bool>(out);
}

std::optional<Sequence> load(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    const json j = json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return std::nullopt;
    return fromJson(j);
}

const Sequence* cached(const AssetManager& assets, const std::string& key) {
    struct Entry {
        std::filesystem::file_time_type stamp;
        std::optional<Sequence> sequence;
    };
    static std::unordered_map<std::string, Entry> cache;
    if (key.empty()) return nullptr;
    const std::filesystem::path file = assets.path(key);
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(file, ec);
    if (ec) return nullptr;
    Entry& e = cache[utf8(file)];
    if (!e.sequence || e.stamp != stamp) e = {stamp, load(file)};
    return e.sequence ? &*e.sequence : nullptr;
}

void updatePlayers(Scene& scene, float dt, void (*ended)(void* user, entt::entity e), void* user) {
    auto& reg = scene.registry();
    entt::entity camera = entt::null;
    std::vector<entt::entity> finished;
    for (auto [e, p] : reg.view<SequencePlayer>(entt::exclude<Inactive>).each()) {
        if (!p.started) p.started = true, p.playing = p.playOnStart, p.time = 0.0f;
        const Sequence* s = cached(scene.assets(), p.sequence);
        if (!s || !p.playing) continue;
        p.time += dt * p.speed;
        bool done = false;
        if (p.time >= s->length || p.time < 0.0f) {
            if (p.loop) p.time = std::fmod(std::fmod(p.time, s->length) + s->length, s->length);
            else p.time = std::clamp(p.time, 0.0f, s->length), p.playing = false, done = true;
        }
        const Context ctx{scene, e};
        apply(ctx, *s, p.time);
        if (p.cameraCuts && camera == entt::null) camera = cutCamera(ctx, *s, p.time);
        if (done) finished.push_back(e);
    }
    // The cut camera takes over the view (playerCamera looks for SequenceCamera) while one plays.
    for (const entt::entity e : reg.view<SequenceCamera>())
        if (e != camera) reg.remove<SequenceCamera>(e);
    if (camera != entt::null) reg.emplace_or_replace<SequenceCamera>(camera);
    for (const entt::entity e : finished) ended(user, e);
}

bool play(Scene& scene, entt::entity e, const std::string& sequence, float time) {
    auto* p = scene.registry().try_get<SequencePlayer>(e);
    if (!p) return false;
    if (!sequence.empty()) p->sequence = sequence;
    p->started = true, p->playing = true, p->time = time;
    return true;
}

void stop(Scene& scene, entt::entity e) {
    if (auto* p = scene.registry().try_get<SequencePlayer>(e)) p->playing = false;
}

} // namespace eng::seq
