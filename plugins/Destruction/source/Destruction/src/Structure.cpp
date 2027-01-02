#include "destruction/Structure.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>

#include "destruction/Destruction.hpp"

#include <raymath.h>

namespace eng {

namespace {

constexpr float kGravity = 9.81f;
constexpr float kTouch = 0.05f; // m: boxes this close count as touching
constexpr uint32_t kNoDepth = std::numeric_limits<uint32_t>::max();
constexpr uint32_t kFallsPerStep = 4; // parts letting go in one physics step (the rest follow, a step a group)

/// 0..1, the same for the same part of the same structure (who crumbles and who falls whole).
float chance(uint32_t seed, uint32_t part) {
    uint32_t h = seed * 0x9E3779B1u ^ (part + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12;
    return static_cast<float>(h & 0xFFFFFF) / static_cast<float>(0x1000000);
}

bool touching(Vector3 alo, Vector3 ahi, Vector3 blo, Vector3 bhi) {
    return alo.x <= bhi.x + kTouch && blo.x <= ahi.x + kTouch && alo.y <= bhi.y + kTouch && blo.y <= ahi.y + kTouch && alo.z <= bhi.z + kTouch &&
           blo.z <= ahi.z + kTouch;
}

} // namespace

void Structure::fields(Fields& f) {
    f("carries", carries, {.min = 10, .max = 100000, .tip = "kN each square metre of a part's footprint holds before it gives way: a 40 x 40 cm column "
                                                          "at 3000 holds 480 kN (about 49 tonnes). Lower: it comes down under less"});
    f("crumble", crumble, {.min = 0, .max = 1, .tip = "What loses its support: 0 falls whole (and breaks where it lands), 1 crumbles as it lets go"});
    f("delay", delay, {.min = 0, .max = 3, .tip = "Seconds between one part giving way and the next: a collapse spreads, not all at once"});
    f("overhang", overhang, {.min = 0, .max = 20, .tip = "Metres a floor (a flat part) may reach past what holds it up: a balcony. Its middle farther out than "
                                                        "this and it lets go (a slab held along one edge only)"});
    f("debrisDamage", debrisDamage, {.min = 0, .max = 1, .tip = "How hard falling debris hits its parts: 1 the full impact, lower and rubble raining down doesn't knock out "
                                                               "what's left standing (blasts and direct hits still count in full)"});
}

const Structure* Structures::settingsOf(entt::entity e) const {
    const auto it = partOf_.find(e);
    return it == partOf_.end() ? nullptr : &built_[it->second.first].settings;
}

void Structures::clear() {
    built_.clear(), partOf_.clear();
    clock_ = 0.0f;
}

bool Structures::gone(entt::entity e) const {
    const auto& reg = scene_.registry();
    return !reg.valid(e) || reg.all_of<Broken>(e) || reg.all_of<Inactive>(e) || !reg.all_of<Destructible>(e);
}

void Structures::collect() {
    clear();
    auto& reg = scene_.registry();
    for (auto [root, settings] : reg.view<const Structure>().each()) {
        Built s;
        s.root = root, s.settings = settings, s.seed = static_cast<uint32_t>(entt::to_integral(root)) + 1;
        std::vector<entt::entity> todo{root}; // every Destructible under it (the root too)
        while (!todo.empty()) {
            const entt::entity e = todo.back();
            todo.pop_back();
            for (const entt::entity c : hierarchy::childrenOf(reg, e)) todo.push_back(c);
            if (!reg.all_of<Destructible, RigidBody>(e) || gone(e)) continue;
            reg.get<RigidBody>(e).type = BodyType::Static; // held where it stands (Play only: Stop brings the level back)
            s.parts.emplace_back().e = e;
        }
        if (s.parts.empty()) continue;
        const auto index = static_cast<uint32_t>(built_.size());
        for (uint32_t i = 0; i < s.parts.size(); ++i) partOf_[s.parts[i].e] = {index, i};
        built_.push_back(std::move(s));
    }
}

void Structures::build() {
    auto& reg = scene_.registry();
    for (Built& s : built_) {
        for (Part& p : s.parts) {
            const entt::entity e = p.e;
            if (gone(e)) {
                p.gone = true;
                continue;
            }
            // Its box in the world: the fracture asset's (or a unit cube's), placed as its mesh is.
            const auto& d = reg.get<Destructible>(e);
            const auto f = d.asset.empty() ? nullptr : owner_.library().get(d.asset);
            const Vector3 lo = f ? f->geometry.min : Vector3{-0.5f, -0.5f, -0.5f}, hi = f ? f->geometry.max : Vector3{0.5f, 0.5f, 0.5f};
            const auto* mr = reg.try_get<MeshRenderer>(e);
            const Vector3 pivot = mr ? mr->pivot : Vector3{};
            const Matrix at = MatrixMultiply(MatrixTranslate(-pivot.x, -pivot.y, -pivot.z), hierarchy::worldMatrix(reg, e));
            p.lo = {INFINITY, INFINITY, INFINITY}, p.hi = {-INFINITY, -INFINITY, -INFINITY};
            for (int k = 0; k < 8; ++k) {
                const Vector3 w = Vector3Transform({(k & 1) ? hi.x : lo.x, (k & 2) ? hi.y : lo.y, (k & 4) ? hi.z : lo.z}, at);
                p.lo = Vector3Min(p.lo, w), p.hi = Vector3Max(p.hi, w);
            }
            const hierarchy::Pose pose = hierarchy::worldPose(reg, e);
            const Vector3 size = Vector3Multiply(Vector3Subtract(hi, lo), pose.scale);
            p.weight = std::fabs(size.x * size.y * size.z) * std::max(reg.get<RigidBody>(e).density, 1.0f) * kGravity;
            p.capacity = std::fabs(size.x * size.z) * s.settings.carries * 1000.0f;
            p.anchored = owner_.onTheGround(e);
        }
        for (uint32_t a = 0; a < s.parts.size(); ++a) // what touches what
            for (uint32_t b = a + 1; b < s.parts.size(); ++b)
                if (touching(s.parts[a].lo, s.parts[a].hi, s.parts[b].lo, s.parts[b].hi)) s.parts[a].links.push_back(b), s.parts[b].links.push_back(a);
        // Breaking frees all of one off the ground (its bottom row holds on only on the ground).
        for (const Part& p : s.parts)
            if (!p.gone && !p.anchored) reg.get<Destructible>(p.e).anchor = Destructible::Anchor::None;
        solve(s);
        const Built& b = s;
        const entt::entity root = s.root;
        const auto anchors = std::ranges::count_if(b.parts, [](const Part& p) { return p.anchored; });
        float worst = 0.0f;
        for (const Part& p : b.parts) worst = std::max(worst, p.carried / std::max(p.capacity, 1e-3f));
        const auto* tag = reg.try_get<Tag>(root);
        TraceLog(LOG_INFO, "DESTRUCTION: structure '%s': %zu parts, %td on the ground; the most loaded carries %.0f%% of what it can",
                 tag ? tag->name.c_str() : "?", b.parts.size(), anchors, worst * 100.0f);
        if (worst > 1.0f)
            TraceLog(LOG_WARNING, "DESTRUCTION: structure '%s' is already overloaded: it will start coming down (raise Carries)", tag ? tag->name.c_str() : "?");
    }
}

void Structures::solve(Built& s) {
    auto& parts = s.parts;
    const auto n = static_cast<uint32_t>(parts.size());
    // How far each part is from the ground, through what's still standing.
    // A floor held too far from its middle doesn't count as held (and what rests on it then isn't either): again until none.
    std::vector<uint32_t> depth, order;
    std::vector<bool> dropped(n, false);
    for (int pass = 0; pass < 16; ++pass) {
        depth.assign(n, kNoDepth), order.clear();
        for (uint32_t i = 0; i < n; ++i)
            if (!parts[i].gone && !dropped[i] && parts[i].anchored) depth[i] = 0, order.push_back(i);
        for (size_t k = 0; k < order.size(); ++k)
            for (const uint32_t j : parts[order[k]].links)
                if (!parts[j].gone && !dropped[j] && depth[j] == kNoDepth) depth[j] = depth[order[k]] + 1, order.push_back(j);
        bool more = false;
        for (const uint32_t i : order) {
            const Part& p = parts[i];
            const Vector3 size = Vector3Subtract(p.hi, p.lo);
            if (depth[i] == 0) continue;
            if (size.y > 0.35f * std::min(size.x, size.z)) { // a wall or a column: stands on something (doesn't hang off its side)
                const bool standing = std::ranges::any_of(p.links, [&](uint32_t j) {
                    return !parts[j].gone && !dropped[j] && depth[j] != kNoDepth && parts[j].hi.y <= p.lo.y + 2.0f * kTouch;
                });
                if (!standing) dropped[i] = more = true;
                continue;
            }
            // Where it's held: where it meets the parts holding it (one step nearer the ground). What's under it, and walls
            // and columns beside it, hold it together; another floor beside it holds it only as a ledge (a balcony off a
            // slab), each on its own: floors side by side don't make a bridge.
            const float mx = (p.lo.x + p.hi.x) * 0.5f, mz = (p.lo.z + p.hi.z) * 0.5f, mid = (p.lo.y + p.hi.y) * 0.5f, reach = s.settings.overhang;
            const auto within = [&](Vector3 lo, Vector3 hi) { return mx >= lo.x - reach && mx <= hi.x + reach && mz >= lo.z - reach && mz <= hi.z + reach; };
            Vector3 lo{INFINITY, 0, INFINITY}, hi{-INFINITY, 0, -INFINITY};
            bool held = false;
            for (const uint32_t j : p.links) {
                const Part& q = parts[j];
                if (q.gone || dropped[j] || depth[j] + 1 != depth[i]) continue;
                const Vector3 clo{std::max(p.lo.x, q.lo.x), 0, std::max(p.lo.z, q.lo.z)}, chi{std::min(p.hi.x, q.hi.x), 0, std::min(p.hi.z, q.hi.z)};
                const Vector3 qs = Vector3Subtract(q.hi, q.lo);
                const bool ledge = q.hi.y > mid && qs.y <= 0.35f * std::min(qs.x, qs.z); // a floor beside it
                if (ledge) held = held || within(clo, chi);
                else lo = Vector3Min(lo, clo), hi = Vector3Max(hi, chi);
            }
            if (!held && !(lo.x <= hi.x && within(lo, hi))) dropped[i] = more = true;
        }
        if (!more) break;
    }
    // Nothing holds it up: it lets go (some crumble as they go, the rest fall whole). One still joined to a part that stays
    // tears off it: it breaks (whole, it would hang caught between what stays).
    // A few let go a step (kFallsPerStep), the rest the steps after: a whole storey dropping doesn't wake all its bodies in one step.
    uint32_t letGo = 0;
    for (uint32_t i = 0; i < n; ++i) {
        if (parts[i].gone || depth[i] != kNoDepth) continue;
        const bool caught = std::ranges::any_of(parts[i].links, [&](uint32_t j) { return !parts[j].gone && depth[j] != kNoDepth; });
        parts[i].gone = true;
        if (const auto* tag = scene_.registry().try_get<Tag>(parts[i].e))
            TraceLog(LOG_INFO, "DESTRUCTION: '%s' lets go: nothing holds it up (what it stood on is gone, or it reaches past Overhang)", tag->name.c_str());
        const float at = clock_ + static_cast<float>(letGo++ / kFallsPerStep) / 60.0f;
        s.queue.push_back({at, i, Act::Fall});
        if (caught) s.queue.push_back({at + 0.05f, i, Act::Crumble});
        else if (chance(s.seed, i) < s.settings.crumble) s.queue.push_back({at + chance(s.seed + 7, i) * 0.5f * s.settings.delay + 0.05f, i, Act::Crumble});
    }
    // The weight: each part's own plus what it holds, handed towards the ground (farthest first), to the parts one step
    // nearer it: three shares to what's below, one to what's beside.
    for (Part& p : parts) p.carried = p.weight;
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        Part& p = parts[*it];
        if (depth[*it] == 0) continue; // the ground takes it
        const float mid = (p.lo.y + p.hi.y) * 0.5f;
        float total = 0.0f;
        for (const uint32_t j : p.links)
            if (!parts[j].gone && depth[j] + 1 == depth[*it]) total += parts[j].hi.y <= mid ? 3.0f : 1.0f;
        if (total <= 0.0f) continue;
        for (const uint32_t j : p.links)
            if (!parts[j].gone && depth[j] + 1 == depth[*it]) parts[j].carried += p.carried * (parts[j].hi.y <= mid ? 3.0f : 1.0f) / total;
    }
    // The worst overloaded part gives way next (one at a time: what it carried goes elsewhere, or comes down).
    if (std::ranges::any_of(s.queue, [](const Event& e) { return e.act == Act::GiveWay; })) return;
    uint32_t worst = n;
    float most = 1.0f;
    for (uint32_t i = 0; i < n; ++i) {
        if (parts[i].gone) continue;
        const float ratio = parts[i].carried / std::max(parts[i].capacity, 1e-3f);
        if (ratio > most) most = ratio, worst = i;
    }
    if (worst < n) {
        if (const auto* tag = scene_.registry().try_get<Tag>(parts[worst].e))
            TraceLog(LOG_INFO, "DESTRUCTION: '%s' gives way: carries %.0f kN, holds %.0f kN (Carries)", tag->name.c_str(), parts[worst].carried / 1000.0f,
                     parts[worst].capacity / 1000.0f);
        s.queue.push_back({clock_ + s.settings.delay, worst, Act::GiveWay});
    }
    std::ranges::stable_sort(s.queue, {}, &Event::at);
}

void Structures::act(Built& s, const Event& ev) {
    auto& reg = scene_.registry();
    Part& p = s.parts[ev.part];
    if (!reg.valid(p.e)) return;
    switch (ev.act) {
    case Act::Fall: { // free: a dynamic body (it breaks where it lands, if it lands hard enough)
        hierarchy::attach(reg, p.e, entt::null); // simulated bodies leave their parent (physics owns where they are)
        if (auto* rb = reg.try_get<RigidBody>(p.e)) rb->type = BodyType::Dynamic;
        if (const auto* body = reg.try_get<PhysicsBody>(p.e)) scene_.physics().setType(body->id, BodyType::Dynamic);
        break;
    }
    case Act::Crumble:
    case Act::GiveWay: { // breaks where it's weakest: low down, under the load
        if (gone(p.e)) break;
        const auto& d = reg.get<Destructible>(p.e);
        const Vector3 at{(p.lo.x + p.hi.x) * 0.5f, ev.act == Act::GiveWay ? p.lo.y + (p.hi.y - p.lo.y) * 0.25f : (p.lo.y + p.hi.y) * 0.5f, (p.lo.z + p.hi.z) * 0.5f};
        (void)owner_.damage(p.e, at, d.strength * (ev.act == Act::GiveWay ? 1.6f : 1.2f + s.settings.crumble));
        break;
    }
    }
}

void Structures::update(float dt) {
    clock_ += dt;
    for (Built& s : built_) {
        for (Part& p : s.parts)
            if (!p.gone && gone(p.e)) p.gone = true, s.dirty = true;
        if (s.dirty) s.dirty = false, solve(s);
        while (!s.queue.empty() && s.queue.front().at <= clock_) {
            const Event ev = s.queue.front();
            s.queue.pop_front();
            act(s, ev);
        }
    }
}

Structures::Load Structures::load(entt::entity e) const {
    const auto it = partOf_.find(e);
    if (it == partOf_.end()) return {};
    const Part& p = built_[it->second.first].parts[it->second.second];
    return {p.carried, p.weight, p.capacity};
}

} // namespace eng
