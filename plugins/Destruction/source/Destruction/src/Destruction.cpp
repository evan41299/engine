#include "destruction/Destruction.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <unordered_map>

#include <nlohmann/json.hpp>
#include <raymath.h>

#include <engine/game/Registry.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/project/Project.hpp>
#include <engine/scene/Components.hpp>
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
    f("asset", asset, {.tip = "Its fracture asset (.fracture.json): make one in Fracture mode (Shift+6)"});
    f("strength", strength, {.min = 1, .max = 5000, .tip = "Joules of impact it takes to break (a 1 kg ball at 17 m/s is 150)"});
    f("spread", spread, {.min = 0, .max = 1, .tip = "How much comes loose at once, of its size, at just enough impact (more past that)"});
    f("anchor", anchor, {.tip = "Ground: its bottom row holds on to the ground while the rest breaks off (walls; its body must be static)",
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
    s.dropSmallest = std::clamp(j.value("dropSmallest", s.dropSmallest), 0.0f, 0.95f);

    return s;
}

std::string DebrisSettings::toJson() const {
    return json{{"debris", keep == Keep::Stay ? "stay" : "fade"}, {"lifetime", lifetime}, {"fadeTime", fadeTime}, {"maxPieces", maxPieces},
                {"dropSmallest", dropSmallest}}.dump();
}

namespace destruction {
void registerTypes() {
    static const bool once = [] { return game::registry().addComponent<Destructible>(), true; }();
    (void)once;
}
} // namespace destruction

DestructionSubsystem::DestructionSubsystem(Scene& scene) : SceneSubsystem(scene), library_(scene.assets()) {}
DestructionSubsystem::~DestructionSubsystem() = default;

void DestructionSubsystem::configure(const ProjectSettings& settings) {
    const auto it = settings.plugins.find("Destruction");
    debris_ = it == settings.plugins.end() ? DebrisSettings{} : DebrisSettings::fromJson(it->second);
}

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
    started_ = false;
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
    std::vector<entt::entity> hit;
    for (const uint32_t user : physics.overlapSphere(toPhys(at), radius))
        if (const auto e = static_cast<entt::entity>(user); breakable(e) && std::ranges::find(hit, e) == hit.end()) hit.push_back(e);
    for (const entt::entity e : hit) {
        if (!reg.valid(e)) continue;
        const auto* body = reg.try_get<PhysicsBody>(e);
        const Vector3 c = body ? fromPhys(physics.centerOfMass(body->id)) : hierarchy::worldPose(reg, e).position;
        const float share = energy * std::clamp(1.0f - Vector3Distance(c, at) / radius, 0.1f, 1.0f); // its nearest side takes the blast
        (void)shatter(e, at, share, {}, entt::null, Vector3Normalize(Vector3Subtract(c, at)), 0.0f);
    }
}

size_t DestructionSubsystem::chunks() const { return scene_.registry().view<const DebrisChunk>().size(); }

size_t DestructionSubsystem::loosePieces() const {
    size_t n = 0;
    for (auto [e, c] : scene_.registry().view<const DebrisChunk>().each()) n += c.anchored ? 0 : c.pieces.size();
    return n;
}

void DestructionSubsystem::beforePhysicsStep(float) {
    // Destructibles report their hard hits (bodies made since the last step), and their pieces are ready.
    auto& reg = scene_.registry();
    if (!started_) { // the first step of Play: what's here now is the level's
        started_ = true;
        for (const entt::entity e : reg.view<const Destructible>()) reg.emplace_or_replace<LevelOriginal>(e);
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
            const float energy = 0.5f * mu * h.speed * h.speed;
            const Vector3 into = Vector3Scale(fromPhys(h.normal), sign); // from the other into this one
            if (auto [it, fresh] = pending.try_emplace(self, Pending{other, fromPhys(h.point), into, energy, h.speed}); !fresh && energy > it->second.energy)
                it->second = {other, fromPhys(h.point), into, energy, h.speed};
        }
    }
    for (const auto& [e, p] : pending)
        if (reg.valid(e)) (void)shatter(e, p.point, p.energy, Vector3Scale(p.into, std::min(p.speed * 0.25f, kMaxKick)), p.hitter, p.into, p.speed);
    fade(dt);
}

bool DestructionSubsystem::damage(entt::entity e, Vector3 point, float energy, Vector3 push) {
    return scene_.registry().valid(e) && shatter(e, point, energy, push, entt::null, {}, 0.0f);
}

bool DestructionSubsystem::shatter(entt::entity e, Vector3 point, float energy, Vector3 push, entt::entity hitter, Vector3 into, float speed) {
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
    } else if (const auto* c = reg.try_get<DebrisChunk>(e)) {
        src = *c;
        all = c->pieces;
    } else {
        return false;
    }
    const BuiltFracture& f = *src.fracture;
    const hierarchy::Pose pose = hierarchy::worldPose(reg, e);
    const Vector3 scale = reg.all_of<DebrisChunk>(e) ? src.scale : pose.scale;
    const Quaternion back = QuaternionInvert(pose.rotation);
    const auto toLocal = [&](Vector3 w) {
        const Vector3 v = Vector3RotateByQuaternion(Vector3Subtract(w, pose.position), back);
        return Vector3Add(Vector3Divide(v, Vector3Max(scale, {1e-4f, 1e-4f, 1e-4f})), src.look.pivot);
    };
    const auto toWorld = [&](Vector3 l) {
        return Vector3Add(Vector3RotateByQuaternion(Vector3Multiply(Vector3Subtract(l, src.look.pivot), scale), pose.rotation), pose.position);
    };
    const std::vector<destruction::Group> groups =
        destruction::breakApart(f, all, toLocal(point), energy, src.strength, src.spread, src.anchored);
    if (groups.empty()) return false;

    // How it was moving: each part carries on from there (plus a kick away from the impact for the loose ones).
    Vector3 v0{}, w0{}, com0 = pose.position;
    if (const auto* body = reg.try_get<PhysicsBody>(e)) {
        v0 = fromPhys(physics.velocity(body->id)), w0 = fromPhys(physics.angularVelocity(body->id)), com0 = fromPhys(physics.centerOfMass(body->id));
    }
    float massTotal = f.volume * scale.x * scale.y * scale.z * std::max(src.density, 1e-3f);
    const float kick = std::min(std::sqrt(2.0f * std::max(energy - src.strength, 0.0f) / std::max(massTotal, 1e-3f)) * 0.35f, kMaxKick);
    const std::string_view kind = reg.all_of<DebrisChunk>(e) ? "Chunk" : "Debris";

    // The smallest loose pieces of a big break never get a body (the dust covers them).
    std::vector<bool> dropped(groups.size(), false);
    if (debris_.dropSmallest > 0.0f) {
        std::vector<std::pair<float, size_t>> loose;
        for (size_t i = 0; i < groups.size(); ++i)
            if (groups[i].loose && groups[i].pieces.size() == 1) loose.emplace_back(f.geometry.pieces[groups[i].pieces[0]].volume, i);
        std::ranges::sort(loose);
        const auto n = static_cast<size_t>(static_cast<float>(loose.size()) * debris_.dropSmallest);
        for (size_t k = 0; k < n; ++k) dropped[loose[k].second] = true;
    }
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const destruction::Group& g = groups[gi];
        if (dropped[gi]) continue;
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
                      .restitution = src.restitution,
                      .hitEvents = g.pieces.size() > 1,
                      .userData = entt::to_integral(chunk)};
        Vector3 center{};
        float volume = 0.0f;
        for (const uint16_t i : g.pieces) {
            const fracture::Piece& pc = f.geometry.pieces[i];
            auto& hull = desc.hulls.emplace_back();
            hull.reserve(pc.hull.size());
            for (const Vector3 p : pc.hull) hull.push_back(toPhys(Vector3Multiply(Vector3Subtract(p, src.look.pivot), scale)));
            center = Vector3Add(center, Vector3Scale(pc.center, pc.volume)), volume += pc.volume;
            const entt::entity piece = scene_.create("Piece");
            MeshRenderer mr = src.look;
            mr.model = f.models[i], mr.isStatic = false;
            reg.emplace<MeshRenderer>(piece, mr);
            hierarchy::attach(reg, piece, chunk);
            reg.get<TransformComponent>(piece) = {}; // exactly on the chunk: the pieces are in the whole's space
        }
        const BodyId id = physics.createBody(desc);
        reg.emplace<PhysicsBody>(chunk, id);
        reg.emplace<PreviousPose>(chunk, t.position, t.rotation);
        reg.emplace<DebrisChunk>(chunk, DebrisChunk{src.fracture, g.pieces, src.strength, src.spread, g.anchored, clock_, -1.0f, scale, src.effect,
                                                    src.look, src.density, src.friction, src.restitution, pose.position.y});
        if (g.anchored) continue;
        const Vector3 at = toWorld(volume > 0.0f ? Vector3Scale(center, 1.0f / volume) : center);
        Vector3 v = Vector3Add(v0, Vector3CrossProduct(w0, Vector3Subtract(at, com0)));
        if (g.loose) {
            const Vector3 away = Vector3Subtract(at, point);
            const float len = Vector3Length(away);
            v = Vector3Add(Vector3Add(v, Vector3Scale(len > 1e-4f ? Vector3Scale(away, 1.0f / len) : into, kick)), push);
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
    if (!src.effect.empty()) spawnEffect(src.effect, point);
    ++breaks_;
    return true;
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
    // Over the piece budget: the oldest loose chunks start fading now, whatever the setting.
    if (debris_.maxPieces > 0) {
        size_t loose = 0;
        std::vector<std::pair<float, entt::entity>> byAge;
        for (auto [e, c] : reg.view<const DebrisChunk>().each())
            if (!c.anchored) loose += c.fading < 0.0f ? c.pieces.size() : 0, byAge.emplace_back(c.born, e);
        if (loose > static_cast<size_t>(debris_.maxPieces)) {
            std::ranges::sort(byAge);
            for (const auto& [born, e] : byAge) {
                if (loose <= static_cast<size_t>(debris_.maxPieces)) break;
                auto& c = reg.get<DebrisChunk>(e);
                if (c.fading >= 0.0f) continue;
                c.fading = 0.0f, loose -= c.pieces.size();
            }
        }
    }
    std::vector<entt::entity> gone;
    for (auto [e, c, t] : reg.view<DebrisChunk, TransformComponent>().each()) {
        if (c.anchored) continue;
        if (t.position.y < c.fellFrom - 200.0f) { // off the edge of the world: gone, whatever the setting
            gone.push_back(e);
            continue;
        }
        if (c.fading < 0.0f && fades && clock_ - c.born >= debris_.lifetime) c.fading = 0.0f;
        if (c.fading < 0.0f) continue;
        c.fading += dt;
        const float k = debris_.fadeTime > 0.0f ? 1.0f - c.fading / debris_.fadeTime : 0.0f;
        if (k <= 0.0f) gone.push_back(e);
        else t.scale = Vector3Scale(c.scale, k * k); // shrinks away (the body stays as it was: it's going)
    }
    for (const entt::entity e : gone) scene_.destroy(e);
}

} // namespace eng
