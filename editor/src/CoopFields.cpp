#include "CoopFields.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <engine/game/Registry.hpp>
#include <engine/render/MaterialParams.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>

using namespace eng;

namespace editor::coopfields {
namespace {

using Row = CoopCard::Row;
using K = Row::Kind;
constexpr const char* kAxes[]{"x", "y", "z", "w"};
constexpr const char* kChannels[]{"r", "g", "b", "a"};

std::string fmt(float v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", static_cast<double>(v));
    return b;
}

std::string nameOf(const Scene& scene, EntityRef r) {
    const entt::entity e = r ? scene.find(r.id) : entt::null;
    if (e == entt::null) return "(none)";
    const auto* tag = scene.registry().try_get<Tag>(e);
    return tag && !tag->name.empty() ? tag->name : "Entity";
}

/// Walks a struct's fields at `prefix` ("options/1/"), keeping its entity refs for "call:<ref>" fields.
struct Walk : Fields {
    using Fields::field;
    Scene& scene;
    entt::entity self;
    const CoopCard::Calls& calls;
    std::string prefix;
    std::vector<std::pair<std::string, EntityRef>> refs;
    Walk(Scene& s, entt::entity e, const CoopCard::Calls& c, std::string at) : scene(s), self(e), calls(c), prefix(std::move(at)) {}

    std::vector<std::string> callChoices(const FieldInfo& i) const {
        const std::string_view hint = i.hint ? i.hint : "";
        if (!hint.starts_with("call:")) return {};
        const auto it = std::ranges::find(refs, hint.substr(5), &std::pair<std::string, EntityRef>::first);
        const entt::entity target = it != refs.end() && it->second ? scene.find(it->second.id) : self; // none: this entity
        std::vector<std::string> out{""};
        if (calls && target != entt::null)
            for (std::string& c : calls(scene, target)) out.push_back(std::move(c));
        return out;
    }
};

struct Build final : Walk {
    std::vector<Row>& out;
    std::string component;
    int depth;
    Build(Scene& s, entt::entity e, const CoopCard::Calls& c, std::string at, std::vector<Row>& o, std::string comp, int d)
        : Walk(s, e, c, std::move(at)), out(o), component(std::move(comp)), depth(d) {}

    Row& add(K kind, const char* n, std::string value, const FieldInfo& i = {}) {
        Row r;
        r.kind = kind, r.label = material::prettyName(n), r.component = component, r.field = prefix + n, r.value = std::move(value), r.depth = depth;
        r.min = i.min, r.max = i.max;
        out.push_back(std::move(r));
        return out.back();
    }
    void field(const char* n, bool& v, const FieldInfo& i) override { add(K::Toggle, n, v ? "on" : "off", i); }
    void field(const char* n, int32_t& v, const FieldInfo& i) override {
        if (i.names.empty()) return void(add(K::Integer, n, std::to_string(v), i));
        Row& r = add(K::Choice, n, v >= 0 && static_cast<size_t>(v) < i.names.size() ? i.names[static_cast<size_t>(v)] : "?", i);
        r.choices.assign(i.names.begin(), i.names.end());
        r.chosen = v;
    }
    void field(const char* n, float& v, const FieldInfo& i) override { add(K::Number, n, fmt(v), i); }
    void field(const char* n, std::string& v, const FieldInfo& i) override {
        auto choices = callChoices(i);
        if (choices.empty()) return void(add(K::Text, n, v.empty() ? "(empty)" : v, i));
        Row& r = add(K::Choice, n, v.empty() ? "(just the event)" : v, i);
        if (const auto it = std::ranges::find(choices, v); it != choices.end()) r.chosen = static_cast<int>(it - choices.begin());
        r.choices = std::move(choices);
    }
    void vec(const char* n, float* v, int count, const FieldInfo& i) {
        for (int k = 0; k < count; ++k) {
            Row& r = add(K::Number, n, fmt(v[k]), i);
            r.label += std::string(" ") + kAxes[k], r.channel = k;
        }
    }
    void field(const char* n, Vector2& v, const FieldInfo& i) override { vec(n, &v.x, 2, i); }
    void field(const char* n, Vector3& v, const FieldInfo& i) override { vec(n, &v.x, 3, i); }
    void field(const char* n, Color& v, const FieldInfo& i) override {
        const unsigned char c[]{v.r, v.g, v.b, v.a};
        for (int k = 0; k < 4; ++k) {
            Row& r = add(K::Integer, n, std::to_string(c[k]), i);
            r.label += std::string(" ") + kChannels[k], r.channel = k, r.min = 0, r.max = 255;
        }
    }
    void field(const char* n, EntityRef& v, const FieldInfo& i) override {
        add(K::Entity, n, nameOf(scene, v), i);
        refs.emplace_back(n, v);
    }
    void list(const char* n, void* v, const ListAccess& a, const FieldInfo& i) override {
        const std::string path = prefix + n, title = material::prettyName(n);
        for (size_t k = 0, count = a.size(v); k < count; ++k) {
            const std::string at = path + "/" + std::to_string(k);
            Row& head = add(K::Item, n, "", i);
            head.label = title + " " + std::to_string(k + 1), head.field = at;
            Build inner(scene, self, calls, at + "/", out, component, depth + 1);
            a.fields(a.at(v, k), inner);
            Row& rm = add(K::RemoveItem, n, "", i);
            rm.label = "Remove " + title + " " + std::to_string(k + 1), rm.field = at, rm.depth = depth + 1;
        }
        Row& plus = add(K::AddItem, n, "", i);
        plus.label = "+ Add to " + title;
    }
};

struct Apply final : Walk {
    const Row& row;
    const Edit& e;
    bool changed = false;
    Apply(Scene& s, entt::entity owner, const CoopCard::Calls& c, std::string at, const Row& r, const Edit& ed) : Walk(s, owner, c, std::move(at)), row(r), e(ed) {}

    bool mine(const char* n) const { return e.op != Edit::Op::Add && e.op != Edit::Op::Remove && row.field == prefix + n; }
    float number(float v, const FieldInfo& i) const {
        const bool ranged = i.max > i.min;
        const float span = ranged ? (i.max - i.min) * 0.5f : std::max(std::abs(v), 1.0f) * 1.5f;
        float now = v + e.a * span + static_cast<float>(e.step) * (ranged ? span * 0.1f : 0.1f);
        if (ranged) now = std::clamp(now, i.min, i.max);
        return std::round(now * 1000.0f) / 1000.0f;
    }
    long long whole(float rate) const {
        if (!e.carry) return 0;
        *e.carry += e.a * rate;
        const auto w = static_cast<long long>(*e.carry);
        *e.carry -= static_cast<float>(w);
        return w;
    }
    template <class T>
    void set(T& v, T now) {
        if (now != v) v = now, changed = true;
    }
    void field(const char* n, bool& v, const FieldInfo&) override {
        if (mine(n) && (e.press || e.step)) set(v, !v);
    }
    void field(const char* n, int32_t& v, const FieldInfo& i) override {
        if (!mine(n)) return;
        if (const auto c = static_cast<int32_t>(i.names.size())) {
            if (e.choose >= 0) set(v, std::min<int32_t>(e.choose, c - 1));
            else if (e.press || e.step) set(v, ((v + (e.step < 0 ? -1 : 1)) % c + c) % c);
            return;
        }
        long long now = v + whole(6.0f) + e.step;
        if (i.max > i.min) now = std::clamp(now, static_cast<long long>(i.min), static_cast<long long>(i.max));
        set(v, static_cast<int32_t>(now));
    }
    void field(const char* n, float& v, const FieldInfo& i) override {
        if (mine(n)) set(v, number(v, i));
    }
    void field(const char* n, std::string& v, const FieldInfo& i) override {
        if (!mine(n) || !(e.press || e.step || e.choose >= 0)) return;
        const auto choices = callChoices(i);
        if (choices.empty()) return;
        if (e.choose >= 0) return static_cast<size_t>(e.choose) < choices.size() ? set(v, choices[static_cast<size_t>(e.choose)]) : void();
        const auto it = std::ranges::find(choices, v);
        const int at = it == choices.end() ? 0 : static_cast<int>(it - choices.begin()), c = static_cast<int>(choices.size());
        set(v, choices[static_cast<size_t>(((at + (e.step < 0 ? -1 : 1)) % c + c) % c)]);
    }
    void vec(const char* n, float* v, int count, const FieldInfo& i) {
        if (mine(n) && row.channel >= 0 && row.channel < count) set(v[row.channel], number(v[row.channel], i));
    }
    void field(const char* n, Vector2& v, const FieldInfo& i) override { vec(n, &v.x, 2, i); }
    void field(const char* n, Vector3& v, const FieldInfo& i) override { vec(n, &v.x, 3, i); }
    void field(const char* n, Color& v, const FieldInfo&) override {
        if (!mine(n) || row.channel < 0 || row.channel > 3) return;
        unsigned char* c[]{&v.r, &v.g, &v.b, &v.a};
        set(*c[row.channel], static_cast<unsigned char>(std::clamp<long long>(*c[row.channel] + whole(160.0f) + e.step * 8, 0, 255)));
    }
    void field(const char* n, EntityRef& v, const FieldInfo&) override {
        if (mine(n) && e.op == Edit::Op::Set && !(v == e.ref)) v = e.ref, changed = true;
        refs.emplace_back(n, v);
    }
    void list(const char* n, void* v, const ListAccess& a, const FieldInfo&) override {
        const std::string path = prefix + n;
        if (e.op == Edit::Op::Add && row.field == path) return a.resize(v, a.size(v) + 1), void(changed = true);
        if (!row.field.starts_with(path + "/")) return;
        const std::string rest = row.field.substr(path.size() + 1);
        const size_t k = std::strtoul(rest.c_str(), nullptr, 10);
        if (k >= a.size(v)) return;
        if (e.op == Edit::Op::Remove && rest.find('/') == std::string::npos) return a.erase(v, k), void(changed = true);
        Apply inner(scene, self, calls, path + "/" + std::to_string(k) + "/", row, e);
        a.fields(a.at(v, k), inner);
        changed |= inner.changed;
    }
};

} // namespace

void rows(Scene& scene, entt::entity e, const game::ComponentType& type, const CoopCard::Calls& calls, std::vector<Row>& out) {
    void* c = type.get(scene.registry(), e);
    if (!c) return;
    Build b(scene, e, calls, "", out, type.name, 1);
    type.fields(c, b);
}

bool edit(Scene& scene, entt::entity e, const game::ComponentType& type, const Row& row, const CoopCard::Calls& calls, const Edit& ed) {
    void* c = type.get(scene.registry(), e);
    if (!c) return false;
    Apply a(scene, e, calls, "", row, ed);
    type.fields(c, a);
    return a.changed;
}

} // namespace editor::coopfields
