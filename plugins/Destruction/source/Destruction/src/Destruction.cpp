#include "destruction/Destruction.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <unordered_map>

#include <nlohmann/json.hpp>
#include <raymath.h>

#include <engine/game/Registry.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/project/Project.hpp>
#include <engine/scene/Cloud.hpp>
#include <engine/scene/Components.hpp>
#include <engine/core/Profiler.hpp>
#include <engine/render/StaticGeometry.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Particles.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>

namespace eng {

namespace {

using json = nlohmann::json;

struct HitsOn {}; // runtime: its body reports hard hits

Vec3f toPhys(Vector3 v) { return {v.x, v.y, v.z}; }
Vector3 fromPhys(Vec3f v) { return {v.x, v.y, v.z}; }

constexpr float kMaxKick = 8.0f; // m/s: the most an impact throws a loose piece

} // namespace

void Destructible::fields(Fields& f) {
    static constexpr const char* anchors[] = {"none", "ground"};
    f("asset", asset, {.tip = "Its fracture asset (.fracture.json): make one in Fracture mode (Shift+6)", .hint = "asset:.fracture.json"});
    f("strength", strength, {.min = 1, .max = 5000, .tip = "Joules of impact it takes to break (a 1 kg ball at 17 m/s is 150)"});
    f("spread", spread, {.min = 0, .max = 1, .tip = "How much comes loose at once, of its size, at just enough impact (more past that)"});
    f("anchor", anchor, {.tip = "Ground: its bottom row holds on to the ground while the rest breaks off (walls; its body must be static). One that isn't on the ground "
                                "(stacked on another breakable) rests on what's under it and comes down with it",
                         .names = anchors});
    f("effect", effect, {.tip = "Played where it breaks (a built-in effect or a prefab); empty: the fracture asset's"});
}

DebrisSettings DebrisSettings::fromJson(const std::string& text) {
    DebrisSettings s;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return s;
    s.keep = j.value("debris", std::string("fade")) == "stay" ? Keep::Stay : Keep::Fade;
    s.lifetime = std::clamp(j.value("lifetime", s.lifetime), 0.0f, 3600.0f);
    s.fadeTime = std::clamp(j.value("fadeTime", s.fadeTime), 0.0f, 30.0f);
    s.maxPieces = std::clamp(j.value("maxPieces", s.maxPieces), 0, 100000);
    s.smallSize = std::clamp(j.value("smallSize", s.smallSize), 0.0f, 10.0f);
    s.tinySize = std::clamp(j.value("tinySize", s.tinySize), 0.0f, 10.0f);
    s.hideUnder = std::clamp(j.value("hideUnder", s.hideUnder), 0.0f, 64.0f);
    s.stillAfter = std::clamp(j.value("stillAfter", s.stillAfter), 0.0f, 600.0f);
    s.drawInAreas = j.value("drawInAreas", s.drawInAreas);
    s.breakBudget = std::clamp(j.value("breakBudget", s.breakBudget), 0.0f, 100.0f);
    s.shadowCascades = std::clamp(j.value("shadowCascades", s.shadowCascades), 0, 8);
    s.kick = std::clamp(j.value("kick", s.kick), 0.0f, 4.0f);
    s.bounce = std::clamp(j.value("bounce", s.bounce), 0.0f, 1.0f);
    s.settle = std::clamp(j.value("settle", s.settle), 0.0f, 10.0f);
    s.dust = j.value("dust", s.dust);
    s.dustAmount = std::clamp(j.value("dustAmount", s.dustAmount), 0.0f, 10.0f);
    s.dustSize = std::clamp(j.value("dustSize", s.dustSize), 0.1f, 10.0f);
    s.crumbleTime = std::clamp(j.value("crumbleTime", s.crumbleTime), 0.0f, 20.0f);
    s.dustTint = j.value("dustTint", s.dustTint);
    s.maxBodies = std::clamp(j.value("maxBodies", s.maxBodies), 0, 100000);
    s.pulverize = std::clamp(j.value("pulverize", s.pulverize), 0.0f, 1.0f);
    s.pulverizeReach = std::clamp(j.value("pulverizeReach", s.pulverizeReach), 0.0f, 1.0f);
    s.physicsBudget = std::clamp(j.value("physicsBudget", s.physicsBudget), 0.0f, 100.0f);
    s.passThrough = std::clamp(j.value("passThrough", s.passThrough), 0.0f, 10.0f);
    s.farDistance = std::clamp(j.value("farDistance", s.farDistance), 0.0f, 10000.0f);
    s.farKeep = std::clamp(j.value("farKeep", s.farKeep), 0.1f, 1.0f);
    const std::string gi = j.value("gi", std::string("standing"));
    s.gi = gi == "off" ? GI::Off : gi == "rubble" ? GI::Rubble : GI::Standing;
    s.giRubbleSize = std::clamp(j.value("giRubbleSize", s.giRubbleSize), 0.0f, 100.0f);

    return s;
}

std::string DebrisSettings::toJson() const {
    return json{{"debris", keep == Keep::Stay ? "stay" : "fade"}, {"lifetime", lifetime}, {"fadeTime", fadeTime}, {"maxPieces", maxPieces},
                {"smallSize", smallSize}, {"tinySize", tinySize}, {"hideUnder", hideUnder}, {"stillAfter", stillAfter}, {"drawInAreas", drawInAreas}, {"breakBudget", breakBudget}, {"shadowCascades", shadowCascades}, {"kick", kick}, {"bounce", bounce}, {"settle", settle},
                {"dust", dust}, {"dustAmount", dustAmount}, {"dustSize", dustSize}, {"crumbleTime", crumbleTime}, {"maxBodies", maxBodies}, {"pulverize", pulverize}, {"dustTint", dustTint},
                {"pulverizeReach", pulverizeReach}, {"physicsBudget", physicsBudget}, {"farDistance", farDistance}, {"farKeep", farKeep}, {"passThrough", passThrough}, {"gi", gi == GI::Off ? "off" : gi == GI::Rubble ? "rubble" : "standing"}, {"giRubbleSize", giRubbleSize}}.dump();
}

namespace destruction {
void registerTypes() {
    static const bool once = [] { return game::registry().addComponent<Destructible>(), game::registry().addComponent<Structure>(), true; }();
    (void)once;
}
} // namespace destruction

DestructionSubsystem::DestructionSubsystem(Scene& scene) : SceneSubsystem(scene), library_(scene.assets()), structures_(*this, scene) {}
DestructionSubsystem::~DestructionSubsystem() = default;

void DestructionSubsystem::configure(const ProjectSettings& settings) {
    const auto it = settings.plugins.find("Destruction");
    debris_ = it == settings.plugins.end() ? DebrisSettings{} : DebrisSettings::fromJson(it->second);
}

void DestructionSubsystem::startedSimulating() { structures_.collect(); } // parts held before their bodies are made

void DestructionSubsystem::stoppedSimulating() {
    restoreAll();
    clock_ = 0.0f;
}

void DestructionSubsystem::restoreAll() {
    auto& reg = scene_.registry();
    std::vector<entt::entity> pieces;
    for (auto [e, c] : reg.view<const DebrisChunk>().each()) pieces.push_back(e);
    for (const entt::entity e : pieces)
        if (reg.valid(e)) scene_.destroy(e);
    std::vector<std::pair<entt::entity, bool>> broken;
    for (auto [e, b] : reg.view<const Broken>().each()) broken.emplace_back(e, b.wasInactive);
    for (const auto& [e, wasInactive] : broken) {
        reg.remove<Broken>(e);
        if (!wasInactive) reg.remove<Inactive>(e); // whole again (its body comes back at the next step if simulating)
    }
    reg.clear<HitsOn>(); // bodies are made again: their hits are switched on again
    reg.clear<LevelOriginal>();
    wrecks_.clear(), waiting_.clear();
    started_ = false;
    structures_.clear();
}

bool DestructionSubsystem::onTheGround(entt::entity e) {
    auto& reg = scene_.registry();
    const auto* d = reg.try_get<Destructible>(e);
    const auto* mr = reg.try_get<MeshRenderer>(e);
    const auto f = d && !d->asset.empty() ? library_.get(d->asset) : nullptr;
    if (!f || !mr) return true; // can't tell: as it was made
    // Down from its bottom face, a little: a middle and four points in from the corners.
    const hierarchy::Pose pose = hierarchy::worldPose(reg, e);
    const Vector3 lo = f->geometry.min, hi = f->geometry.max;
    const auto toWorld = [&](float x, float z) {
        const Vector3 l = Vector3Subtract({x, lo.y, z}, mr->pivot);
        return Vector3Add(Vector3RotateByQuaternion(Vector3Multiply(l, pose.scale), pose.rotation), pose.position);
    };
    const Vector3 down = Vector3RotateByQuaternion({0, -1, 0}, pose.rotation);
    for (const auto& [u, v] : {std::pair{0.5f, 0.5f}, {0.15f, 0.15f}, {0.85f, 0.15f}, {0.15f, 0.85f}, {0.85f, 0.85f}}) {
        const Vector3 at = Vector3Subtract(toWorld(lo.x + (hi.x - lo.x) * u, lo.z + (hi.z - lo.z) * v), Vector3Scale(down, 0.05f));
        const auto hit = scene_.physics().raycast(toPhys(at), toPhys(Vector3Scale(down, 0.2f)), entt::to_integral(e));
        if (!hit) continue;
        const auto under = static_cast<entt::entity>(hit->userData);
        if (!reg.valid(under) || !reg.all_of<Destructible>(under)) return true; // the ground, or anything that isn't going to break
    }
    return false;
}

void DestructionSubsystem::holdOnlyOnTheGround() {
    auto& reg = scene_.registry();
    std::vector<entt::entity> loose;
    for (auto [e, d, rb] : reg.view<const Destructible, const RigidBody>().each())
        if (d.anchor == Destructible::Anchor::Ground && rb.type == BodyType::Static && !structures_.holds(e) && !onTheGround(e)) loose.push_back(e);
    for (const entt::entity e : loose) { // resting on another breakable (a floor duplicated on top of one), or in the air
        reg.get<RigidBody>(e).type = BodyType::Dynamic; // Play only: the level comes back as it was saved at Stop
        scene_.invalidateBody(e);
        const auto* tag = reg.try_get<Tag>(e);
        TraceLog(LOG_INFO, "DESTRUCTION: '%s' is anchored to the ground but isn't on it: it rests on what's under it", tag ? tag->name.c_str() : "?");
    }
}

bool DestructionSubsystem::breakable(entt::entity e) const {
    const auto& reg = scene_.registry();
    if (!reg.valid(e) || reg.all_of<Inactive>(e)) return false;
    if (reg.all_of<Destructible, HitsOn>(e)) return true;
    const auto* c = reg.try_get<DebrisChunk>(e);
    return c && c->pieces.size() > 1;
}

void DestructionSubsystem::explosion(Vector3 at, float radius, float energy) {
    auto& reg = scene_.registry();
    PhysicsWorld& physics = scene_.physics();
    wake(at, radius); // settled rubble in the blast flies again
    // Loose pieces already lying near it: the same share as a break's Pulverize turns to dust (the blast's middle: most).
    {
        const float share = limits().pulverize, reach = radius * std::max(debris_.pulverizeReach, 0.05f);
        std::vector<entt::entity> dust;
        for (auto [e, c, t] : reg.view<const DebrisChunk, const TransformComponent>().each()) {
            if (c.anchored || c.pieces.size() != 1) continue;
            const float d = Vector3Distance(t.position, at);
            if (d > reach) continue;
            const float own = c.fracture->pulverize >= 0.0f ? c.fracture->pulverize : share;
            const float pick = static_cast<float>((entt::to_integral(e) * 2654435761u) % 1000u) / 1000.0f; // stable per piece
            if (pick < own * (1.5f - d / reach)) dust.push_back(e);
        }
        for (const entt::entity e : dust) {
            const DebrisChunk& c = reg.get<DebrisChunk>(e);
            puffDust(*c.fracture, c.effect, reg.get<TransformComponent>(e).position, 0.4f, 0.15f, 0.3f);
            scene_.destroy(e);
        }
        timing_.pulverized += static_cast<uint32_t>(dust.size());
    }
    std::vector<entt::entity> hit;
    for (const uint32_t user : physics.overlapSphere(toPhys(at), radius))
        if (const auto e = static_cast<entt::entity>(user); breakable(e) && std::ranges::find(hit, e) == hit.end()) hit.push_back(e);
    for (const entt::entity e : hit) {
        if (!reg.valid(e)) continue;
        const auto* body = reg.try_get<PhysicsBody>(e);
        const Vector3 c = body ? fromPhys(physics.centerOfMass(body->id)) : hierarchy::worldPose(reg, e).position;
        // How far the blast is from its nearest side (about: its middle less its half size), and so its share.
        std::shared_ptr<const BuiltFracture> f;
        if (const auto* d = reg.try_get<Destructible>(e)) f = library_.get(d->asset);
        else if (const auto* ch = reg.try_get<DebrisChunk>(e)) f = ch->fracture;
        const Vector3 sc = hierarchy::worldPose(reg, e).scale;
        const float half = f ? 0.5f * Vector3Length(Vector3Multiply(Vector3Subtract(f->geometry.max, f->geometry.min), sc)) : 0.0f;
        const float gap = std::max(Vector3Distance(c, at) - half, 0.0f);
        const float share = energy * std::clamp(1.0f - gap / radius, 0.1f, 1.0f);
        (void)requestBreak({e, at, share, {}, entt::null, Vector3Normalize(Vector3Subtract(c, at)), 0.0f});
    }
}

bool DestructionSubsystem::requestBreak(const Waiting& w) {
    const bool spent = timing_.breaks > 0 && timing_.breakMs >= debris_.breakBudget; // this step's breaking (the first always goes)
    if (waiting_.empty() && !spent) return shatter(w.e, w.point, w.energy, w.push, w.hitter, w.into, w.speed);
    // After the ones already waiting: one per thing, the hardest.
    if (const auto it = std::ranges::find(waiting_, w.e, &Waiting::e); it == waiting_.end()) waiting_.push_back(w);
    else if (w.energy > it->energy) *it = w;
    if (!spent) breakWaiting();
    return true;
}

void DestructionSubsystem::breakWaiting() {
    ENG_PROFILE("Destruction: Waiting Breaks");
    auto& reg = scene_.registry();
    size_t done = 0;
    for (; done < waiting_.size(); ++done) {
        if (timing_.breaks > 0 && timing_.breakMs >= debris_.breakBudget) break;
        const Waiting& w = waiting_[done];
        if (reg.valid(w.e) && !reg.all_of<Broken>(w.e)) (void)shatter(w.e, w.point, w.energy, w.push, w.hitter, w.into, w.speed);
    }
    waiting_.erase(waiting_.begin(), waiting_.begin() + static_cast<std::ptrdiff_t>(done));
}

size_t DestructionSubsystem::chunks() const { return scene_.registry().view<const DebrisChunk>().size(); }

size_t DestructionSubsystem::loosePieces() const {
    size_t n = 0;
    for (auto [e, c] : scene_.registry().view<const DebrisChunk>().each()) n += c.anchored ? 0 : c.pieces.size();
    return n;
}

namespace {
/// Adds the time of its scope to a total (ms).
struct Stopwatch {
    double& total;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    ~Stopwatch() { total += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); }
};
} // namespace

void DestructionSubsystem::beforePhysicsStep(float) {
    stepStart_ = std::chrono::steady_clock::now(); // to the end of afterPhysicsStep: the step and its breaking (the wrangler)
    ++steps_;
    if (!viewersNext_.empty()) viewers_.swap(viewersNext_), viewersNext_.clear();
    timing_.breakMs = timing_.structureMs = 0.0, timing_.breaks = timing_.bodies = timing_.bits = 0;
    timing_.pulverized = timing_.demoted = timing_.farDropped = 0;
    if (!waiting_.empty()) breakWaiting(); // what didn't fit in the last steps' budget, first
    // Destructibles report their hard hits (bodies made since the last step), and their pieces are ready.
    auto& reg = scene_.registry();
    if (!started_) { // the first step of Play: what's here now is the level's
        started_ = true;
        for (const entt::entity e : reg.view<const Destructible>()) reg.emplace_or_replace<LevelOriginal>(e);
        structures_.build(); // before: a structure's parts are held by it, not left to rest
        holdOnlyOnTheGround();
    }
    std::vector<entt::entity> fresh;
    for (auto [e, d, body] : reg.view<const Destructible, const PhysicsBody>(entt::exclude<HitsOn, Broken>).each()) fresh.push_back(e);
    for (const entt::entity e : fresh) {
        scene_.physics().setHitEvents(reg.get<PhysicsBody>(e).id, true);
        reg.emplace<HitsOn>(e);
        if (const auto& d = reg.get<Destructible>(e); !d.asset.empty()) (void)library_.get(d.asset);
    }
}

void DestructionSubsystem::afterPhysicsStep(float dt) {
    clock_ += dt;
    auto& reg = scene_.registry();
    PhysicsWorld& physics = scene_.physics();
    struct Pending {
        entt::entity hitter;
        Vector3 point, into;
        float energy, speed;
    };
    std::unordered_map<entt::entity, Pending> pending; // the hardest hit on each, this step
    const auto massOf = [&](entt::entity e) {
        const auto* b = reg.valid(e) ? reg.try_get<PhysicsBody>(e) : nullptr;
        const auto* rb = reg.valid(e) ? reg.try_get<RigidBody>(e) : nullptr;
        if (!b || (rb && rb->type != BodyType::Dynamic) || (reg.all_of<DebrisChunk>(e) && reg.get<DebrisChunk>(e).anchored)) return 0.0f;
        return physics.mass(b->id);
    };
    for (const BodyHit& h : physics.hits()) {
        const auto a = static_cast<entt::entity>(h.a), b = static_cast<entt::entity>(h.b);
        for (const auto& [self, other, sign] : {std::tuple{a, b, -1.0f}, std::tuple{b, a, 1.0f}}) {
            if (!breakable(self)) continue;
            // The energy of the impact: what the two bodies' closing speed carries (their reduced mass; something
            // static or unmoving counts as infinitely heavy).
            const float ms = massOf(self), mo = massOf(other);
            if (ms <= 0.0f && mo <= 0.0f) continue;
            const float mu = ms <= 0.0f ? mo : mo <= 0.0f ? ms : ms * mo / (ms + mo);
            float energy = 0.5f * mu * h.speed * h.speed;
            if (reg.valid(other) && reg.all_of<DebrisChunk>(other)) // its own building's rubble raining on what's left: as much as it says
                if (const Structure* st = structures_.settingsOf(self)) energy *= std::clamp(st->debrisDamage, 0.0f, 1.0f);
            const Vector3 into = Vector3Scale(fromPhys(h.normal), sign); // from the other into this one
            if (auto [it, fresh] = pending.try_emplace(self, Pending{other, fromPhys(h.point), into, energy, h.speed}); !fresh && energy > it->second.energy)
                it->second = {other, fromPhys(h.point), into, energy, h.speed};
        }
    }
    for (const auto& [e, p] : pending)
        if (reg.valid(e)) (void)requestBreak({e, p.point, p.energy, Vector3Scale(p.into, std::min(p.speed * 0.25f, kMaxKick)), p.hitter, p.into, p.speed});
    moveBits(dt);
    {
        ENG_PROFILE("Destruction: Structures");
        const Stopwatch time{timing_.structureMs};
        structures_.update(dt);
    }
    fade(dt);
    settle(dt);
    wrangle(dt);
}

DestructionSubsystem::Limits DestructionSubsystem::limits() const noexcept {
    const float q = quality_, lower = 1.0f - q;
    const auto cap = [q](int n, size_t floor) { // never below a floor (or the setting, if that's lower)
        return n > 0 ? std::max(static_cast<size_t>(static_cast<float>(n) * q), std::min(floor, static_cast<size_t>(n))) : size_t{0};
    };
    return {cap(debris_.maxBodies, 8), cap(debris_.maxPieces, 24), debris_.pulverize + (1.0f - debris_.pulverize) * lower * 0.7f,
            debris_.smallSize * (1.0f + 1.5f * lower)};
}

void DestructionSubsystem::wrangle(float dt) {
    // The physics wrangler: watches what a step costs (Box3D's solve on all its threads plus breaking, settling, fading)
    // and trades destruction quality for time: fast down when over budget, slowly back up with room to spare.
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stepStart_).count();
    timing_.stepMs = timing_.stepMs <= 0.0 ? ms : timing_.stepMs + (ms - timing_.stepMs) * 0.2;
    if (debris_.physicsBudget <= 0.0f) {
        quality_ = 1.0f;
        return;
    }
    const float over = static_cast<float>(timing_.stepMs) / debris_.physicsBudget;
    if (over > 1.0f) quality_ -= dt * 2.0f * std::min(over - 1.0f, 2.0f);
    else if (over < 0.7f) quality_ += dt * 0.1f;
    quality_ = std::clamp(quality_, kMinQuality, 1.0f);
}

void DestructionSubsystem::settle(float dt) {
    if (debris_.stillAfter <= 0.0f) return;
    auto& reg = scene_.registry();
    PhysicsWorld& physics = scene_.physics();
    // Which have rested long enough, all decided before any changes: making a body static wakes the rest of its sleeping
    // island (Box3D), and a pile sleeps as one island, so the whole pile goes still in the same step.
    std::vector<entt::entity> ready;
    for (auto [e, c] : reg.view<DebrisChunk>().each()) {
        if (c.still || c.anchored || c.fading >= 0.0f) continue;
        const auto* body = reg.try_get<PhysicsBody>(e);
        const auto* bit = reg.try_get<DebrisBit>(e);
        const bool resting = body ? !physics.awake(body->id) : bit && bit->resting;
        c.asleep = resting ? c.asleep + dt : 0.0f;
        if (c.asleep >= debris_.stillAfter) ready.push_back(e);
    }
    for (const entt::entity e : ready) {
        auto& c = reg.get<DebrisChunk>(e);
        if (const auto* body = reg.try_get<PhysicsBody>(e)) physics.setType(body->id, BodyType::Static); // no solver, nothing wakes it
        c.still = true;
        if (const auto it = wrecks_.find(c.wreck); it != wrecks_.end()) ++it->second.stillRevision;
    }
}

void DestructionSubsystem::wake(Vector3 at, float radius) {
    auto& reg = scene_.registry();
    PhysicsWorld& physics = scene_.physics();
    for (auto [e, c, t] : reg.view<DebrisChunk, const TransformComponent>().each()) {
        if (!c.still || Vector3Distance(t.position, at) > radius) continue;
        c.still = false, c.asleep = 0.0f;
        if (const auto* body = reg.try_get<PhysicsBody>(e)) physics.setType(body->id, BodyType::Dynamic);
        if (auto* b = reg.try_get<DebrisBit>(e)) { // finds its ground again (what it lay on may be gone)
            const auto hit = physics.raycast(toPhys(Vector3Add(t.position, {0, 0.05f, 0})), {0, -60.0f, 0});
            b->ground = hit ? hit->point.y : t.position.y - 60.0f;
            b->resting = false;
        }
        if (const auto it = wrecks_.find(c.wreck); it != wrecks_.end()) ++it->second.stillRevision;
    }
}

bool DestructionSubsystem::damage(entt::entity e, Vector3 point, float energy, Vector3 push) {
    return scene_.registry().valid(e) && requestBreak({e, point, energy, push, entt::null, {}, 0.0f});
}

bool DestructionSubsystem::shatter(entt::entity e, Vector3 point, float energy, Vector3 push, entt::entity hitter, Vector3 into, float speed) {
    ENG_PROFILE("Destruction: Break");
    const Stopwatch time{timing_.breakMs};
    ++timing_.breaks;
    auto& reg = scene_.registry();
    PhysicsWorld& physics = scene_.physics();

    // What's breaking: a whole (its Destructible) or a chunk of one.
    DebrisChunk src;
    std::vector<uint16_t> all;
    if (const auto* d = reg.try_get<Destructible>(e)) {
        const auto* mr = reg.try_get<MeshRenderer>(e);
        if (!mr || d->asset.empty()) return false;
        src.fracture = library_.get(d->asset);
        if (!src.fracture || src.fracture->count() < 2) return false;
        const auto* rb = reg.try_get<RigidBody>(e);
        const bool fixed = !rb || rb->type != BodyType::Dynamic;
        src.strength = d->strength, src.spread = d->spread, src.anchored = fixed && d->anchor == Destructible::Anchor::Ground;
        src.effect = d->effect.empty() ? src.fracture->effect : d->effect;
        src.look = *mr;
        if (rb) src.density = rb->density, src.friction = rb->friction, src.restitution = rb->restitution;
        all.resize(src.fracture->count());
        for (size_t i = 0; i < all.size(); ++i) all[i] = static_cast<uint16_t>(i);
        if (src.fracture->pieces) { // one draw for everything it breaks into, from now on
            src.wreck = ++nextWreck_;
            MeshRenderer look = src.look;
            look.model = src.fracture->pieces, look.isStatic = false;
            const Matrix rest = MatrixMultiply(MatrixTranslate(-look.pivot.x, -look.pivot.y, -look.pivot.z), hierarchy::worldMatrix(reg, e));
            MeshRenderer still = look;
            still.isStatic = true;
            wrecks_[src.wreck] = {src.fracture, look, still, 0, rest, {}};
        }
    } else if (const auto* c = reg.try_get<DebrisChunk>(e)) {
        src = *c;
        all = c->pieces;
    } else {
        return false;
    }
    const BuiltFracture& f = *src.fracture;
    const hierarchy::Pose pose = hierarchy::worldPose(reg, e);
    const Vector3 scale = reg.all_of<DebrisChunk>(e) ? src.scale : pose.scale;
    if (!crumbling_) // settled pieces on it or around it move again (what held them up may be going)
        wake(pose.position, 0.5f * Vector3Length(Vector3Multiply(Vector3Subtract(f.geometry.max, f.geometry.min), scale)) + 1.0f);
    const Quaternion back = QuaternionInvert(pose.rotation);
    const auto toLocal = [&](Vector3 w) {
        const Vector3 v = Vector3RotateByQuaternion(Vector3Subtract(w, pose.position), back);
        return Vector3Add(Vector3Divide(v, Vector3Max(scale, {1e-4f, 1e-4f, 1e-4f})), src.look.pivot);
    };
    const auto toWorld = [&](Vector3 l) {
        return Vector3Add(Vector3RotateByQuaternion(Vector3Multiply(Vector3Subtract(l, src.look.pivot), scale), pose.rotation), pose.position);
    };
    std::vector<destruction::Group> groups;
    if (crumbling_) // a chunk settling into its pieces: all of them, gently
        for (const uint16_t i : all) groups.push_back({{i}, false, true});
    else
        groups = destruction::breakApart(f, all, toLocal(point), energy, src.strength, src.spread, src.anchored);
    if (groups.empty()) return false;

    // How it was moving: each part carries on from there (plus a kick away from the impact for the loose ones).
    Vector3 v0{}, w0{}, com0 = pose.position;
    if (const auto* body = reg.try_get<PhysicsBody>(e)) {
        v0 = fromPhys(physics.velocity(body->id)), w0 = fromPhys(physics.angularVelocity(body->id)), com0 = fromPhys(physics.centerOfMass(body->id));
    }
    float massTotal = f.volume * scale.x * scale.y * scale.z * std::max(src.density, 1e-3f);
    const float kick = crumbling_ ? 0.6f * debris_.kick
                                  : std::min(std::sqrt(2.0f * std::max(energy - src.strength, 0.0f) / std::max(massTotal, 1e-3f)) * 0.35f, kMaxKick) * debris_.kick;
    const float born = crumbling_ ? clock_ - debris_.lifetime * 0.5f : clock_; // crumbled pieces go sooner
    const std::string_view kind = reg.all_of<DebrisChunk>(e) ? "Chunk" : "Debris";

    // Loose pieces by size (the side of a cube of its volume, at its scale): tiny ones are gone with the dust, small ones fly
    // without collision (no body: they fall to the ground under them and bounce there), the rest get their shape.
    const auto sizeOf = [&](uint16_t i) {
        return std::cbrt(f.geometry.pieces[i].volume * scale.x * scale.y * scale.z);
    };
    const Limits lim = limits();
    // Pulverize: of the loose pieces near the impact (within Reach of the way to the farthest knocked loose), a share
    // turns to dust, smallest first: fewer bodies where they'd be thickest, and the hole reads as smashed, not sliced.
    std::vector<char> dust(groups.size(), 0);
    if (!crumbling_) {
        const float share = std::clamp(f.pulverize >= 0.0f ? f.pulverize + (1.0f - f.pulverize) * (1.0f - quality_) * 0.7f : lim.pulverize, 0.0f, 1.0f);
        std::vector<std::pair<float, size_t>> near; // (distance, group)
        float farthest = 0.0f;
        for (size_t gi = 0; gi < groups.size(); ++gi)
            if (const auto& g = groups[gi]; g.loose && !g.anchored && g.pieces.size() == 1) {
                const float d = Vector3Distance(toWorld(f.geometry.pieces[g.pieces[0]].center), point);
                near.emplace_back(d, gi), farthest = std::max(farthest, d);
            }
        std::erase_if(near, [&](const auto& n) { return n.first > farthest * debris_.pulverizeReach; });
        std::ranges::sort(near, {}, [&](const auto& n) { return sizeOf(groups[n.second].pieces[0]); });
        const auto count = static_cast<size_t>(std::lround(share * static_cast<float>(near.size())));
        for (size_t k = 0; k < count; ++k) dust[near[k].second] = 1;
        timing_.pulverized += static_cast<uint32_t>(count);
    }
    // Far (past Far Distance from every camera): Far Keep of the loose pieces, grown to look as much, all bits.
    const bool far = debris_.farDistance > 0.0f && viewerDistance(point) > debris_.farDistance;
    const float keep = std::clamp(debris_.farKeep * (0.5f + 0.5f * quality_), 0.1f, 1.0f), grow = std::cbrt(1.0f / keep);
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const destruction::Group& g = groups[gi];
        if (dust[gi]) continue;
        const bool single = g.loose && !g.anchored && g.pieces.size() == 1;
        const float size = single ? sizeOf(g.pieces[0]) : INFINITY;
        if (single && far) {
            if (static_cast<float>((g.pieces[0] * 2654435761u) % 1000u) / 1000.0f >= keep) { // stable per piece
                ++timing_.farDropped;
                continue;
            }
            const entt::entity bit = spawnBit(src, g.pieces[0], toWorld(f.geometry.pieces[g.pieces[0]].center), pose.rotation, Vector3Scale(scale, grow), v0, w0, com0,
                                              point, into, kick, push);
            reg.get<DebrisBit>(bit).far = true;
            continue;
        }
        if (size < debris_.tinySize) continue;
        if (size < lim.smallSize) {
            spawnBit(src, g.pieces[0], toWorld(f.geometry.pieces[g.pieces[0]].center), pose.rotation, scale, v0, w0, com0, point, into, kick, push);
            continue;
        }
        const entt::entity chunk = scene_.create(std::string(kind));
        reg.emplace<Transient>(chunk); // never saved; gone at Stop (its pieces with it)
        auto& t = reg.get<TransformComponent>(chunk);
        t.position = pose.position, t.rotation = pose.rotation, t.scale = scale;
        BodyDesc desc{.type = g.anchored ? BodyType::Static : BodyType::Dynamic,
                      .position = toPhys(pose.position),
                      .rotation = {pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w},
                      .shape = ColliderShape::Hull,
                      .density = src.density,
                      .friction = src.friction,
                      .restitution = std::min(src.restitution, debris_.bounce),
                      .hitEvents = g.pieces.size() > 1,
                      .debris = single && size < debris_.passThrough / std::max(quality_, 0.5f), // small: blind to other debris (the wrangler widens it)
                      .sleepSpeed = g.anchored ? 0.0f : 0.15f, // debris settles (and so goes still) sooner than Box3D's 5 cm/s
                      .linearDamping = g.anchored ? 0.0f : debris_.settle * 0.5f,
                      .angularDamping = g.anchored ? 0.0f : debris_.settle,
                      .userData = entt::to_integral(chunk)};
        Vector3 center{};
        float volume = 0.0f;
        for (const uint16_t i : g.pieces) {
            const fracture::Piece& pc = f.geometry.pieces[i];
            if (const ConvexHull* hull = i < f.hulls.size() ? f.hulls[i].get() : nullptr) // built with the asset: placed, not built again
                desc.placedHulls.push_back({hull, toPhys(Vector3Negate(Vector3Multiply(src.look.pivot, scale))), toPhys(scale)});
            center = Vector3Add(center, Vector3Scale(pc.center, pc.volume)), volume += pc.volume;
            if (src.wreck) continue; // drawn with the rest of the wreck
            const entt::entity piece = scene_.create("Piece");
            MeshRenderer mr = src.look;
            mr.model = f.models[i], mr.isStatic = false;
            reg.emplace<MeshRenderer>(piece, mr);
            hierarchy::attach(reg, piece, chunk);
            reg.get<TransformComponent>(piece) = {}; // exactly on the chunk: the pieces are in the whole's space
        }
        const BodyId id = physics.createBody(desc);
        ++timing_.bodies;
        reg.emplace<PhysicsBody>(chunk, id);
        reg.emplace<PreviousPose>(chunk, t.position, t.rotation);
        reg.emplace<DebrisChunk>(chunk, DebrisChunk{src.fracture, g.pieces, src.strength, src.spread, g.anchored, born, -1.0f, scale, src.effect,
                                                    src.look, src.density, src.friction, src.restitution, pose.position.y})
            .wreck = src.wreck;
        if (g.anchored) continue;
        const Vector3 at = toWorld(volume > 0.0f ? Vector3Scale(center, 1.0f / volume) : center);
        Vector3 v = Vector3Add(v0, Vector3CrossProduct(w0, Vector3Subtract(at, com0)));
        if (g.loose) {
            const Vector3 away = Vector3Subtract(at, point);
            const float len = Vector3Length(away);
            v = Vector3Add(Vector3Add(v, Vector3Scale(len > 1e-4f ? Vector3Scale(away, 1.0f / len) : into, kick)), Vector3Scale(push, debris_.kick));
        }
        physics.setVelocity(id, toPhys(v));
        physics.setAngularVelocity(id, toPhys(w0));
    }
    // What hit it goes on through (some of the speed the contact took off it), the harder the more.
    if (hitter != entt::null && reg.valid(hitter) && speed > 0.0f)
        if (const auto* hb = reg.try_get<PhysicsBody>(hitter); hb && physics.mass(hb->id) > 0.0f) {
            const Vector3 dir = into; // from the hitter toward what broke
            const Vector3 hv = fromPhys(physics.velocity(hb->id));
            const float want = speed * std::clamp(1.0f - src.strength / std::max(energy, 1e-3f), 0.0f, 0.8f), along = Vector3DotProduct(hv, dir);
            if (along < want) physics.setVelocity(hb->id, toPhys(Vector3Add(hv, Vector3Scale(dir, want - along))));
        }
    if (!reg.all_of<LevelOriginal>(e)) { // a chunk, or spawned during Play: nothing to come back to
        scene_.destroy(e);
    } else { // the level's own: switched off, not removed (back as it was at Stop)
        reg.emplace_or_replace<Broken>(e, Broken{reg.all_of<Inactive>(e)});
        reg.emplace_or_replace<Inactive>(e);
        reg.remove<PhysicsBody, HitsOn>(e);
    }
    if (src.effect == "Dust" || src.effect.ends_with(CloudEffect::kExtension)) { // billowing dust: a burst, then crumbling a while
        size_t loose = 0;
        for (const auto& g : groups) loose += g.loose ? g.pieces.size() : 0;
        const float across = std::clamp(f.size * std::max({scale.x, scale.y, scale.z}) * 0.15f, 0.25f, 1.5f);
        const float n = static_cast<float>(std::min<size_t>(loose, 40));
        if (crumbling_) puffDust(f, src.effect, point, across, 0.25f + 0.04f * n, 0.3f);
        else {
            puffDust(f, src.effect, point, across, 0.5f + 0.08f * n, 0.3f);
            if (debris_.crumbleTime > 0.0f) puffDust(f, src.effect, point, across * 1.5f, 0.08f + 0.02f * n, debris_.crumbleTime);
        }
    } else if (!src.effect.empty() && !crumbling_) {
        spawnEffect(src.effect, point);
    }
    ++breaks_;
    return true;
}

entt::entity DestructionSubsystem::spawnBit(const DebrisChunk& src, uint16_t piece, Vector3 at, Quaternion rot, Vector3 scale, Vector3 v0, Vector3 w0,
                                            Vector3 com0, Vector3 from, Vector3 into, float kick, Vector3 push) {
    auto& reg = scene_.registry();
    const fracture::Piece& pc = src.fracture->geometry.pieces[piece];
    // The bit turns about its own middle: the entity sits there, its mesh offset back by it.
    const entt::entity bit = scene_.create("Bit");
    ++timing_.bits;
    reg.emplace<Transient>(bit);
    auto& t = reg.get<TransformComponent>(bit);
    t.position = at, t.rotation = rot;
    const Vector3 offset = Vector3Negate(Vector3Multiply(Vector3Subtract(pc.center, src.look.pivot), scale));
    if (!src.wreck) {
        const entt::entity child = scene_.create("Piece");
        MeshRenderer mr = src.look;
        mr.model = src.fracture->models[piece], mr.isStatic = false, mr.castShadow = false;
        reg.emplace<MeshRenderer>(child, mr);
        hierarchy::attach(reg, child, bit);
        auto& ct = reg.get<TransformComponent>(child);
        ct = {};
        ct.position = offset, ct.scale = scale;
    }
    const Vector3 away = Vector3Subtract(at, from);
    const float len = Vector3Length(away);
    DebrisBit b;
    b.velocity = Vector3Add(Vector3Add(Vector3Add(v0, Vector3CrossProduct(w0, Vector3Subtract(at, com0))), Vector3Scale(len > 1e-4f ? Vector3Scale(away, 1.0f / len) : into, kick)), push);
    b.spin = Vector3Add(w0, {static_cast<float>(GetRandomValue(-60, 60)) / 10.0f, static_cast<float>(GetRandomValue(-60, 60)) / 10.0f,
                             static_cast<float>(GetRandomValue(-60, 60)) / 10.0f});
    const Vector3 half = Vector3Scale(Vector3Multiply(Vector3Subtract(pc.max, pc.min), scale), 0.5f);
    b.radius = std::min({half.x, half.y, half.z}) + 0.25f * std::max({half.x, half.y, half.z});
    // The ground under it, once (bits go through everything else).
    const auto hit = scene_.physics().raycast(toPhys(at), {0, -60.0f, 0});
    b.ground = hit ? hit->point.y : at.y - 60.0f;
    reg.emplace<DebrisBit>(bit, b);
    auto& c = reg.emplace<DebrisChunk>(bit, DebrisChunk{src.fracture, {piece}, src.strength, src.spread, false, crumbling_ ? clock_ - debris_.lifetime * 0.5f : clock_, -1.0f, {1, 1, 1},
                                                         src.effect, src.look, src.density, src.friction, src.restitution, at.y});
    c.wreck = src.wreck;
    c.offset = MatrixMultiply(MatrixScale(scale.x, scale.y, scale.z), MatrixTranslate(offset.x, offset.y, offset.z));
    return bit;
}

void DestructionSubsystem::demote(entt::entity e) {
    auto& reg = scene_.registry();
    PhysicsWorld& physics = scene_.physics();
    const DebrisChunk c = reg.get<DebrisChunk>(e);
    const hierarchy::Pose pose = hierarchy::worldPose(reg, e);
    Vector3 v{}, w{}, com = pose.position;
    if (const auto* body = reg.try_get<PhysicsBody>(e))
        v = fromPhys(physics.velocity(body->id)), w = fromPhys(physics.angularVelocity(body->id)), com = fromPhys(physics.centerOfMass(body->id));
    reg.remove<PhysicsBody>(e); // first: the bits find the ground under them, not this body
    for (const uint16_t i : c.pieces) {
        const Vector3 at = Vector3Add(Vector3RotateByQuaternion(Vector3Multiply(Vector3Subtract(c.fracture->geometry.pieces[i].center, c.look.pivot), c.scale), pose.rotation),
                                      pose.position);
        const entt::entity bit = spawnBit(c, i, at, pose.rotation, c.scale, v, w, com, at, {0, 1, 0}, 0.0f, {});
        auto& b = reg.get<DebrisChunk>(bit);
        b.born = c.born, b.fading = c.fading;
    }
    ++timing_.demoted;
    scene_.destroy(e);
}

void DestructionSubsystem::moveBits(float step) {
    auto& reg = scene_.registry();
    for (auto [e, b, t] : reg.view<DebrisBit, TransformComponent>().each()) {
        // What it landed on (or was falling towards) can go: rubble fading, a chunk breaking. Look again now and then
        // (staggered), and fall on to whatever's under it now.
        if ((b.recheck -= step) <= 0.0f) {
            b.recheck = 0.4f + 0.2f * static_cast<float>(entt::to_integral(e) % 8) / 8.0f;
            const auto hit = scene_.physics().raycast(toPhys(Vector3Add(t.position, {0, b.radius, 0})), {0, -60.0f, 0});
            const float ground = hit ? hit->point.y : t.position.y - 60.0f;
            if (ground < b.ground - 0.02f) b.resting = false;
            b.ground = ground;
        }
        if (b.resting) continue;
        float dt = step;
        if (b.far) { // far: every other step, the two steps' time in one
            b.owed += step;
            if ((steps_ + entt::to_integral(e)) & 1u) continue;
            dt = b.owed, b.owed = 0.0f;
        }
        b.velocity.y -= 9.81f * dt;
        t.position = Vector3Add(t.position, Vector3Scale(b.velocity, dt));
        if (const float w = Vector3Length(b.spin); w > 1e-3f)
            t.rotation = QuaternionNormalize(QuaternionMultiply(QuaternionFromAxisAngle(Vector3Scale(b.spin, 1.0f / w), w * dt), t.rotation));
        if (t.position.y - b.radius < b.ground) { // a bounce: most of it gone
            t.position.y = b.ground + b.radius;
            if (b.velocity.y < 0.0f) b.velocity.y *= -std::min(debris_.bounce * 2.0f + 0.05f, 0.9f);
            b.velocity.x *= 0.55f, b.velocity.z *= 0.55f, b.spin = Vector3Scale(b.spin, 0.5f);
            if (Vector3Length(b.velocity) < 0.4f) b.resting = true, b.velocity = {}, b.spin = {};
        }
    }
}

void DestructionSubsystem::puffDust(const BuiltFracture& f, const std::string& effect, Vector3 at, float across, float share, float duration, Vector3 velocity) {
    // The asset's own cloud effect, else the project's dust (Project Settings), else the engine's.
    const bool own = effect.ends_with(CloudEffect::kExtension);
    std::optional<CloudEffect> e = dustOverride_ ? dustOverride_ : own ? clouds::get(scene_.assets(), effect) : std::nullopt;
    if (!e && !debris_.dust.empty()) e = clouds::get(scene_.assets(), debris_.dust);
    CloudEffect c = e.value_or(clouds::dust(scene_.assets()));
    if (debris_.dustTint && f.dustTint && !own) c.color = dustColor(f);
    const float big = std::clamp(across / 0.5f, 0.7f, 2.0f) * debris_.dustSize; // bigger things, bigger puffs
    c.rate *= share * debris_.dustAmount, c.radius = std::max(c.radius, across), c.size *= big, c.growTo *= big;
    if (duration > 0.0f) c.duration = duration;
    scene_.puff(c, at, velocity);
}

Color DestructionSubsystem::dustColor(const BuiltFracture& f) {
    // The cut faces' colour, greyed and darkened (dust is mostly the inside of things, and powdery).
    const auto mix = [](unsigned char a, float b) { return static_cast<unsigned char>(std::clamp((static_cast<float>(a) * 0.55f + b * 0.45f) * 0.7f, 0.0f, 255.0f)); };
    return {mix(f.inside.r, 120), mix(f.inside.g, 112), mix(f.inside.b, 104), 215};
}

void DestructionSubsystem::spawnEffect(const std::string& name, Vector3 at) {
    auto& reg = scene_.registry();
    entt::entity fx = entt::null;
    if (const auto preset = particles::preset(name)) {
        fx = scene_.create(name);
        reg.emplace<ParticleEmitter>(fx, particles::oneShot(*preset));
    } else {
        std::ifstream in(scene_.assets().path(name));
        if (!in) return;
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        fx = scene_io::instantiate(scene_, text);
        if (fx == entt::null) return;
        for (const entt::entity x : hierarchy::subtree(reg, fx))
            if (auto* p = reg.try_get<ParticleEmitter>(x)) *p = particles::oneShot(*p);
    }
    reg.emplace_or_replace<Transient>(fx);
    reg.get<TransformComponent>(fx).position = at;
}

void DestructionSubsystem::fade(float dt) {
    auto& reg = scene_.registry();
    const bool fades = debris_.keep == DebrisSettings::Keep::Fade;
    const Limits lim = limits();
    // Stage 1, over the body budget: the oldest loose moving bodies become bits (no collision, no shadow), still falling.
    if (lim.bodies > 0) {
        std::vector<std::pair<float, entt::entity>> byAge;
        for (auto [e, c, body] : reg.view<const DebrisChunk, const PhysicsBody>(entt::exclude<DebrisBit>).each())
            if (!c.anchored && !c.still) // far from every camera: first to go (as if oldest)
                byAge.emplace_back(debris_.farDistance > 0.0f && viewerDistance(reg.get<TransformComponent>(e).position) > debris_.farDistance ? c.born - 1e6f : c.born, e);
        if (byAge.size() > lim.bodies) {
            std::ranges::sort(byAge);
            const size_t extra = byAge.size() - lim.bodies;
            for (size_t k = 0; k < extra; ++k) demote(byAge[k].second);
        }
    }
    // Stage 2, over the piece budget: the oldest loose chunks start fading now, whatever the setting.
    if (lim.pieces > 0) {
        size_t loose = 0;
        std::vector<std::pair<float, entt::entity>> byAge;
        for (auto [e, c] : reg.view<const DebrisChunk>().each())
            if (!c.anchored) loose += c.fading < 0.0f ? c.pieces.size() : 0, byAge.emplace_back(c.born, e);
        if (loose > lim.pieces) {
            std::ranges::sort(byAge);
            for (const auto& [born, e] : byAge) {
                if (loose <= lim.pieces) break;
                auto& c = reg.get<DebrisChunk>(e);
                if (c.fading >= 0.0f) continue;
                c.fading = 0.0f, loose -= c.pieces.size();
            }
        }
    }
    std::vector<entt::entity> gone, crumble, falling;
    for (auto [e, c, t] : reg.view<DebrisChunk, TransformComponent>().each()) {
        if (c.anchored) continue;
        if (t.position.y < c.fellFrom - 200.0f) { // off the edge of the world: gone, whatever the setting
            gone.push_back(e);
            continue;
        }
        if (c.fading < 0.0f && fades && clock_ - c.born >= debris_.lifetime) c.fading = 0.0f;
        if (c.fading < 0.0f) continue;
        if (c.pieces.size() > 1) { // a chunk doesn't shrink: it crumbles into its pieces (which then go their way)
            crumble.push_back(e);
            continue;
        }
        const bool bit = reg.all_of<DebrisBit>(e);
        if (!bit && c.fading == 0.0f) { // a big piece sinks into the ground in a little dust (no body: it goes through)
            const auto* body = reg.try_get<PhysicsBody>(e);
            // Still moving, or up on something (a pile, a ledge): a bit, falling on to the ground as it shrinks; sinking is
            // only for what lies on the ground.
            const auto down = body ? scene_.physics().raycast(scene_.physics().centerOfMass(body->id), {0, -60.0f, 0}, entt::to_integral(e)) : std::nullopt;
            const fracture::Piece& pp = c.fracture->geometry.pieces[c.pieces[0]];
            const float reach = 0.6f * Vector3Length(Vector3Multiply(Vector3Subtract(pp.max, pp.min), c.scale));
            const auto under = down ? static_cast<entt::entity>(down->userData) : entt::null;
            const bool onRubble = reg.valid(under) && reg.all_of<DebrisChunk>(under); // that may fade from under it too
            const bool up = body && (!down || scene_.physics().centerOfMass(body->id).y - down->point.y > reach || onRubble);
            if (body && (Vector3Length(fromPhys(scene_.physics().velocity(body->id))) > 0.5f || up)) {
                falling.push_back(e);
                continue;
            }
            const Vector3 mid = body ? fromPhys(scene_.physics().centerOfMass(body->id)) : t.position;
            reg.remove<PhysicsBody>(e);
            const fracture::Piece& pc = c.fracture->geometry.pieces[c.pieces[0]];
            const Vector3 d = Vector3Multiply(Vector3Subtract(pc.max, pc.min), c.scale);
            c.sink = std::max({d.x, d.y, d.z});
            puffDust(*c.fracture, c.effect, mid, c.sink * 0.5f, 0.35f, 0.5f);
        }
        const float time = bit ? debris_.fadeTime : std::max(debris_.fadeTime, 1.5f);
        c.fading += dt;
        const float k = time > 0.0f ? 1.0f - c.fading / time : 0.0f;
        if (k <= 0.0f) gone.push_back(e);
        else if (bit) t.scale = Vector3Scale(c.scale, k * k); // a bit shrinks away
        else t.position.y -= c.sink * dt / time;
    }
    crumbling_ = true;
    for (const entt::entity e : crumble)
        if (reg.valid(e)) {
            const auto* body = reg.try_get<PhysicsBody>(e);
            (void)shatter(e, body ? fromPhys(scene_.physics().centerOfMass(body->id)) : hierarchy::worldPose(reg, e).position, 0.0f, {}, entt::null, {0, 1, 0}, 0.0f);
        }
    crumbling_ = false;
    for (const entt::entity e : falling)
        if (reg.valid(e)) demote(e);
    for (const entt::entity e : gone) scene_.destroy(e);
    dropUnusedWrecks();
}

void DestructionSubsystem::dropUnusedWrecks() {
    if (wrecks_.empty()) return;
    std::unordered_map<uint32_t, bool> used;
    for (auto [e, c] : scene_.registry().view<const DebrisChunk>().each()) used[c.wreck] = true;
    std::erase_if(wrecks_, [&](const auto& w) { return !used.contains(w.first); });
}

void DestructionSubsystem::materialsUsed(std::vector<MaterialUse>& out) const {
    for (auto [e, d, mr] : scene_.registry().view<const Destructible, const MeshRenderer>().each()) out.push_back({mr.material, MaterialVariant::Pieces});
}

void DestructionSubsystem::visitStaticParts(MaterialLibrary& materials, const StaticPartVisitor& visit) const {
    if (debris_.gi == DebrisSettings::GI::Off) return;
    const auto& reg = scene_.registry();
    for (auto [e, c] : reg.view<const DebrisChunk>(entt::exclude<Inactive, Hidden>).each()) {
        if (!c.look.isStatic || c.fading >= 0.0f) continue; // the whole wasn't in GI either, or it's going
        if (!c.anchored && !(debris_.gi == DebrisSettings::GI::Rubble && c.still)) continue;
        const Matrix at = MatrixMultiply(MatrixTranslate(-c.look.pivot.x, -c.look.pivot.y, -c.look.pivot.z), MatrixMultiply(c.offset, hierarchy::worldMatrix(reg, e)));
        const material::GISurface surface = giSurfaceOf(materials, c.look);
        // Same place and look: to the millimetre (each break makes what still stands again).
        uint64_t key = 1469598103934665603ull;
        const auto mix = [&key](uint64_t v) { key = (key ^ v) * 1099511628211ull, key ^= key >> 29; };
        for (const float v : MatrixToFloatV(at).v) mix(static_cast<uint64_t>(std::llround(v * 1000.0f)));
        for (const float v : surface.albedo) mix(static_cast<uint64_t>(std::llround(v * 65535.0f)));
        for (const float v : surface.emissive) mix(static_cast<uint64_t>(std::llround(v * 65535.0f)));
        mix(static_cast<uint64_t>(std::llround(surface.emissiveStrength * 1000.0f)));
        mix(reinterpret_cast<uintptr_t>(c.fracture.get()));
        for (const uint16_t i : c.pieces) {
            const fracture::Piece& pc = c.fracture->geometry.pieces[i];
            const Vector3 across = Vector3Multiply(Vector3Subtract(pc.max, pc.min), c.scale);
            if (!c.anchored && c.pieces.size() == 1 && std::max({std::fabs(across.x), std::fabs(across.y), std::fabs(across.z)}) < debris_.giRubbleSize) continue;
            const uint64_t id = (c.wreck ? uint64_t{c.wreck} << 16 : uint64_t{1} << 63 | uint64_t{entt::to_integral(e)} << 16) | i;
            visit(id, key, [&, entity = e] {
                StaticMesh m;
                m.entity = entity, m.surface = surface, m.indices = pc.mesh.indices;
                m.vertices.reserve(pc.mesh.vertices.size());
                for (const auto& v : pc.mesh.vertices) m.vertices.push_back(Vector3Transform(v.p, at));
                if (MatrixDeterminant(at) < 0.0f)
                    for (size_t t = 0; t + 2 < m.indices.size(); t += 3) std::swap(m.indices[t + 1], m.indices[t + 2]); // mirrored: still facing out
                return m;
            });
        }
    }
}

float DestructionSubsystem::viewerDistance(Vector3 at) const {
    float d = viewers_.empty() ? 0.0f : INFINITY; // no camera yet (tests, the first frame): near
    for (const Vector3& v : viewers_) d = std::min(d, Vector3Distance(v, at));
    return d;
}

void DestructionSubsystem::collectDraws(const DrawRequest& view, std::vector<SubsystemDraw>& out) {
    if (view.pixelAngle > 0.0f && viewersNext_.size() < 8) viewersNext_.push_back(view.viewer); // camera views (not shadow or probe passes)
    if (wrecks_.empty() || !view.movableMeshes) return;
    ENG_PROFILE("Destruction: Draws");
    timing_.drawsMs = 0.0;
    const Stopwatch time{timing_.drawsMs};
    const auto& reg = scene_.registry();
    struct Box {
        Vector3 lo{INFINITY, INFINITY, INFINITY}, hi{-INFINITY, -INFINITY, -INFINITY};
        void add(Vector3 mid, float r) { lo = Vector3Min(lo, Vector3SubtractValue(mid, r)), hi = Vector3Max(hi, Vector3AddValue(mid, r)); }
    };
    struct Shown {
        uint32_t wreck;
        uint16_t index;
        bool still;
        Vector3 mid;
        float r;
        Matrix m; // from the wreck's rest
    };
    std::vector<Shown> shown;
    std::unordered_map<uint32_t, Box> whole; // per wreck: everything of it shown (big ones draw in areas)
    const float tooSmall = debris_.hideUnder * view.pixelAngle; // radians across
    std::unordered_map<uint32_t, Matrix> fromRest; // per wreck: world back to where it broke
    for (auto& [id, w] : wrecks_) fromRest[id] = MatrixInvert(w.rest);
    for (auto [e, c] : reg.view<const DebrisChunk>(entt::exclude<Inactive, Hidden>).each()) {
        const auto it = wrecks_.find(c.wreck);
        if (it == wrecks_.end()) continue;
        const Wreck& w = it->second;
        // Where the pieces' model goes: as a MeshRenderer of the whole would draw it on this chunk (or bit).
        const Matrix at = MatrixMultiply(MatrixTranslate(-w.look.pivot.x, -w.look.pivot.y, -w.look.pivot.z),
                                         MatrixMultiply(c.offset, hierarchy::worldMatrix(reg, e, view.alpha)));
        const Matrix m = MatrixMultiply(at, fromRest[c.wreck]); // the draw puts it back at `at` (rest, then this)
        const float s = std::max({Vector3Length({at.m0, at.m1, at.m2}), Vector3Length({at.m4, at.m5, at.m6}), Vector3Length({at.m8, at.m9, at.m10})});
        for (const uint16_t i : c.pieces) {
            const fracture::Piece& pc = w.fracture->geometry.pieces[i];
            const Vector3 mid = Vector3Transform(pc.center, at);
            const Vector3 half = Vector3Scale(Vector3Subtract(pc.max, pc.min), 0.5f * s);
            const float r = std::max({half.x, half.y, half.z}) * 1.8f; // any turn of it
            // Too small to see from here (under hideUnder pixels across): left out, no shadow either. Still pieces are always
            // drawn: their shadows stay cached however the camera moves.
            if (!c.still && tooSmall > 0.0f && 2.0f * r < tooSmall * Vector3Distance(mid, view.viewer)) continue;
            shown.push_back({c.wreck, i, c.still, mid, r, m});
            whole[c.wreck].add(mid, r);
        }
    }
    // Draws: per wreck, still and moving apart, and a big wreck in kArea cells (each culled on its own, frustum and occlusion).
    struct Group {
        uint32_t wreck;
        bool still;
        size_t slot; // its matrices: the wreck's areas[slot]
        Box box;
    };
    std::vector<Group> groups;
    std::unordered_map<uint64_t, size_t> groupOf;
    std::unordered_map<uint32_t, size_t> used; // areas taken this frame, per wreck
    for (const Shown& p : shown) {
        Wreck& w = wrecks_.at(p.wreck);
        const Box& b = whole[p.wreck];
        const bool big = debris_.drawInAreas && std::max({b.hi.x - b.lo.x, b.hi.y - b.lo.y, b.hi.z - b.lo.z}) > kArea;
        uint64_t cell = 0;
        if (big) {
            const auto q = [](float v) { return static_cast<uint64_t>(static_cast<int64_t>(std::floor(v / kArea)) & 0xFFFFF); };
            cell = (q(p.mid.x) << 40) | (q(p.mid.y) << 20) | q(p.mid.z);
        }
        const uint64_t key = (cell * 0x9E3779B97F4A7C15ull) ^ (static_cast<uint64_t>(p.wreck) << 1) ^ (p.still ? 1u : 0u);
        auto [it, fresh] = groupOf.try_emplace(key, groups.size());
        if (fresh) {
            const size_t slot = used[p.wreck]++;
            if (w.areas.size() <= slot) w.areas.emplace_back();
            w.areas[slot].assign(w.fracture->count(), Matrix{});
            groups.push_back({p.wreck, p.still, slot, {}});
        }
        Group& g = groups[it->second];
        w.areas[g.slot][p.index] = p.m;
        g.box.add(p.mid, p.r);
    }
    // A wreck drawn in areas casts its shadow in one draw (the shadow maps see all of it anyway): the areas don't.
    std::unordered_map<uint64_t, size_t> parts; // per (wreck, still): how many areas
    for (const Group& g : groups) ++parts[(static_cast<uint64_t>(g.wreck) << 1) | (g.still ? 1u : 0u)];
    std::unordered_map<uint64_t, size_t> shadowOf; // per (wreck, still) drawn in areas: its whole shadow draw's group
    const size_t areaGroups = groups.size();
    for (size_t k = 0; k < areaGroups; ++k) {
        const Group g = groups[k];
        const uint64_t id = (static_cast<uint64_t>(g.wreck) << 1) | (g.still ? 1u : 0u);
        if (parts[id] < 2) continue;
        Wreck& w = wrecks_.at(g.wreck);
        auto [it, fresh] = shadowOf.try_emplace(id, groups.size());
        if (fresh) {
            const size_t slot = used[g.wreck]++;
            if (w.areas.size() <= slot) w.areas.emplace_back();
            w.areas[slot].assign(w.fracture->count(), Matrix{});
            groups.push_back({g.wreck, g.still, slot, {}});
        }
        Group& shadow = groups[it->second];
        const std::vector<Matrix>& area = w.areas[g.slot];
        std::vector<Matrix>& all = w.areas[shadow.slot];
        for (size_t i = 0; i < area.size(); ++i)
            if (area[i].m15 != 0.0f) all[i] = area[i];
        shadow.box.lo = Vector3Min(shadow.box.lo, g.box.lo), shadow.box.hi = Vector3Max(shadow.box.hi, g.box.hi);
    }
    for (size_t k = 0; k < groups.size(); ++k) {
        const Group& g = groups[k];
        const Wreck& w = wrecks_.at(g.wreck);
        const Model* model = scene_.assets().get(w.look.model);
        if (!model) continue;
        SubsystemDraw& d = out.emplace_back(SubsystemDraw{g.still ? &w.stillLook : &w.look, model, w.rest, Vector3Scale(Vector3Add(g.box.lo, g.box.hi), 0.5f),
                                                          Vector3Scale(Vector3Subtract(g.box.hi, g.box.lo), 0.5f), g.still ? w.stillRevision : 0, nullptr, w.areas[g.slot]});
        const bool inParts = parts[(static_cast<uint64_t>(g.wreck) << 1) | (g.still ? 1u : 0u)] >= 2;
        d.shadowOnly = inParts && k >= areaGroups, d.noShadow = inParts && k < areaGroups;
        if (!g.still) d.shadowCascades = static_cast<uint8_t>(debris_.shadowCascades), d.noShadow = d.noShadow || debris_.shadowCascades == 0;
    }
}

} // namespace eng
