#include "engine/scene/Effect.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>

#include <nlohmann/json.hpp>
#include <raymath.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"
#include "engine/scene/SceneSerializer.hpp"

namespace eng {

using json = nlohmann::json;

float EffectEmitter::end() const {
    if (kind == Kind::Cloud) return delay + cloud.duration + cloud.life * (1.0f + cloud.lifeSpread);
    const ParticleEmitter& p = particles;
    const bool once = p.mode == ParticleEmitter::Mode::Burst && p.burstInterval <= 0.0f;
    if (p.playing && !once && p.duration <= 0.0f) return INFINITY; // emits until stopped
    const float emitting = !p.playing ? 0.0f : once ? 0.0f : p.duration;
    return delay + emitting + p.lifetime * (1.0f + p.lifetimeRandom);
}

EffectEmitter EffectEmitter::sprites(std::string name, const ParticleEmitter& settings) {
    EffectEmitter e;
    e.name = std::move(name), e.kind = Kind::Particles, e.particles = settings;
    return e;
}

EffectEmitter EffectEmitter::puffs(std::string name, const CloudEffect& settings) {
    EffectEmitter e;
    e.name = std::move(name), e.kind = Kind::Cloud, e.cloud = settings;
    return e;
}

float Effect::length() const {
    float t = 0.0f;
    for (const EffectEmitter& e : emitters)
        if (e.enabled) t = std::max(t, e.end());
    return t;
}

Effect Effect::fromCloud(const CloudEffect& cloud, std::string name) {
    Effect fx;
    fx.emitters.push_back(EffectEmitter::puffs(std::move(name), cloud));
    return fx;
}

std::optional<Effect> Effect::fromJson(std::string_view text) {
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object() || !j.contains("emitters") || !j["emitters"].is_array()) return std::nullopt;
    Effect fx;
    for (const json& o : j["emitters"]) {
        if (!o.is_object()) continue;
        EffectEmitter& e = fx.emitters.emplace_back();
        e.name = o.value("name", e.name);
        e.kind = o.value("kind", std::string("particles")) == "cloud" ? EffectEmitter::Kind::Cloud : EffectEmitter::Kind::Particles;
        e.enabled = o.value("enabled", true);
        if (const auto it = o.find("offset"); it != o.end() && it->is_array() && it->size() == 3)
            e.offset = {(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>()};
        e.delay = std::clamp(o.value("delay", 0.0f), 0.0f, 600.0f);
        const std::string settings = o.contains("settings") ? o["settings"].dump() : "{}";
        if (e.kind == EffectEmitter::Kind::Cloud) (void)scene_io::fieldsFromJson(settings, [&](Fields& f) { e.cloud.fields(f); });
        else (void)scene_io::emitterFromJson(settings, e.particles);
    }
    return fx;
}

std::string Effect::toJson() const {
    json list = json::array();
    for (const EffectEmitter& e : emitters) {
        EffectEmitter copy = e; // fields() takes a non-const object
        const bool cloud = e.kind == EffectEmitter::Kind::Cloud;
        list.push_back({{"name", e.name},
                        {"kind", cloud ? "cloud" : "particles"},
                        {"enabled", e.enabled},
                        {"offset", {e.offset.x, e.offset.y, e.offset.z}},
                        {"delay", e.delay},
                        {"settings", json::parse(cloud ? scene_io::fieldsToJson([&](Fields& f) { copy.cloud.fields(f); }) : scene_io::emitterToJson(e.particles))}});
    }
    return json{{"emitters", list}}.dump(2);
}

std::optional<Effect> Effect::load(const std::filesystem::path& file) {
    if (file.string().ends_with(CloudEffect::kExtension)) {
        const auto cloud = CloudEffect::load(file);
        if (!cloud) return std::nullopt;
        std::string name = file.filename().string();
        name.resize(name.size() - std::char_traits<char>::length(CloudEffect::kExtension));
        return fromCloud(*cloud, name);
    }
    std::ifstream in(file);
    if (!in) return std::nullopt;
    std::stringstream text;
    text << in.rdbuf();
    return fromJson(text.str());
}

bool Effect::save(const std::filesystem::path& file) const {
    std::ofstream out(file);
    return static_cast<bool>(out << toJson() << '\n');
}

namespace effects {

std::shared_ptr<const Effect> get(const AssetManager& assets, std::string_view key) {
    struct Entry {
        std::filesystem::file_time_type stamp;
        std::shared_ptr<const Effect> effect;
    };
    static std::mutex lock;
    static std::unordered_map<std::string, Entry> cache;
    const std::filesystem::path file = assets.path(key);
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(file, ec);
    if (ec) return nullptr;
    const std::scoped_lock hold(lock);
    Entry& e = cache[file.string()];
    if (!e.effect || e.stamp != stamp) {
        auto fx = Effect::load(file);
        e = {stamp, fx ? std::make_shared<const Effect>(std::move(*fx)) : nullptr};
    }
    return e.effect;
}

namespace {

/// Starts the emitters whose delay has passed.
void startDue(Scene& scene, entt::entity root, EffectPlayer& p) {
    auto& reg = scene.registry();
    const auto& emitters = p.effect->emitters;
    p.emitters.resize(emitters.size());
    for (size_t i = 0; i < emitters.size(); ++i) {
        const EffectEmitter& em = emitters[i];
        if (!em.enabled || p.emitters[i].started || p.age < em.delay) continue;
        p.emitters[i].started = true;
        if (em.kind == EffectEmitter::Kind::Cloud) {
            const hierarchy::Pose pose = hierarchy::worldPose(reg, root);
            scene.puff(em.cloud, Vector3Add(pose.position, Vector3RotateByQuaternion(Vector3Multiply(em.offset, pose.scale), pose.rotation)));
            continue;
        }
        const entt::entity e = scene.create(em.name);
        reg.emplace<Transient>(e);
        hierarchy::attach(reg, e, root);
        reg.get<TransformComponent>(e).position = em.offset;
        ParticleEmitter settings = em.particles;
        settings.destroyWhenDone = true; // in Play, it goes when it's done (the system goes at its end anyway)
        reg.emplace<ParticleEmitter>(e, settings);
        p.emitters[i].entity = e;
    }
}

void clear(Scene& scene, EffectPlayer& p) {
    for (EffectPlayer::Emitting& e : p.emitters)
        if (e.entity != entt::null && scene.registry().valid(e.entity)) scene.destroy(e.entity);
    p.emitters.clear();
}

} // namespace

entt::entity play(Scene& scene, std::shared_ptr<const Effect> effect, Vector3 at, bool loop) {
    if (!effect) return entt::null;
    const entt::entity root = scene.create("Effect");
    auto& reg = scene.registry();
    reg.emplace<Transient>(root);
    reg.get<TransformComponent>(root).position = at;
    auto& p = reg.emplace<EffectPlayer>(root, EffectPlayer{std::move(effect), 0.0f, 1.0f, loop, {}});
    startDue(scene, root, p);
    return root;
}

void restart(Scene& scene, entt::entity player) {
    auto* p = scene.registry().try_get<EffectPlayer>(player);
    if (!p) return;
    clear(scene, *p);
    p->age = 0.0f;
    startDue(scene, player, *p);
}

void update(Scene& scene, float dt) {
    auto& reg = scene.registry();
    std::vector<entt::entity> players, done;
    for (auto [e, p] : reg.view<EffectPlayer>().each()) players.push_back(e);
    for (const entt::entity e : players) {
        if (!reg.valid(e)) continue;
        auto& p = reg.get<EffectPlayer>(e);
        p.age += dt * p.speed;
        if (p.age >= p.effect->length()) {
            if (p.loop) restart(scene, e);
            else done.push_back(e);
            continue;
        }
        startDue(scene, e, reg.get<EffectPlayer>(e)); // (re-fetched: creating entities can move components)
    }
    for (const entt::entity e : done)
        if (reg.valid(e)) scene.destroy(e);
}

} // namespace effects
} // namespace eng
