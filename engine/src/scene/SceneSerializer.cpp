#include "engine/scene/SceneSerializer.hpp"

#include "engine/anim/Animator.hpp"
#include "engine/game/Interaction.hpp"
#include "engine/scene/ComponentJson.hpp"
#include "engine/core/Platform.hpp"

#include <array>
#include <optional>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include <nlohmann/json.hpp>

#include "engine/core/Migration.hpp"
#include "engine/game/Registry.hpp"
#include "engine/project/PostJson.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

using json = nlohmann::json;

// raylib math types <-> JSON arrays.
NLOHMANN_JSON_NAMESPACE_BEGIN
template <>
struct adl_serializer<Vector2> {
    static void to_json(json& j, const Vector2& v) { j = {v.x, v.y}; }
    static void from_json(const json& j, Vector2& v) { v = {j.at(0).get<float>(), j.at(1).get<float>()}; }
};
template <>
struct adl_serializer<Vector3> {
    static void to_json(json& j, const Vector3& v) { j = {v.x, v.y, v.z}; }
    static void from_json(const json& j, Vector3& v) { v = {j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>()}; }
};
template <>
struct adl_serializer<Vector4> { // also Quaternion
    static void to_json(json& j, const Vector4& v) { j = {v.x, v.y, v.z, v.w}; }
    static void from_json(const json& j, Vector4& v) {
        v = {j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>(), j.at(3).get<float>()};
    }
};
template <>
struct adl_serializer<Color> {
    static void to_json(json& j, const Color& c) { j = {c.r, c.g, c.b, c.a}; }
    static void from_json(const json& j, Color& c) {
        c = {j.at(0).get<unsigned char>(), j.at(1).get<unsigned char>(), j.at(2).get<unsigned char>(),
             j.at(3).get<unsigned char>()};
    }
};
NLOHMANN_JSON_NAMESPACE_END

namespace eng {

NLOHMANN_JSON_SERIALIZE_ENUM(BodyType, {{BodyType::Static, "static"},
                                        {BodyType::Kinematic, "kinematic"},
                                        {BodyType::Dynamic, "dynamic"}})
NLOHMANN_JSON_SERIALIZE_ENUM(ColliderShape, {{ColliderShape::Box, "box"}, {ColliderShape::Sphere, "sphere"}, {ColliderShape::Capsule, "capsule"}, {ColliderShape::Hull, "hull"}})

namespace scene_io {
namespace {

constexpr int kVersion = 2;
constexpr std::array<const char*, 7> kLightFunctions{"none", "pulse", "strobe", "siren", "blinds", "leaves", "caustics"};

// ---- Format history: each step upgrades a document one version; readers only see kVersion ----

/// 1 -> 2: entities get EntityIds; "Parent" names the parent's id instead of its array index.
/// Version-1 prefab and clipboard text could be one bare entity object: it becomes a one-entity list.
void entityIds(json& doc) {
    if (!doc.contains("entities") && !doc.contains("world")) doc = json{{"entities", json::array({doc})}};
    json& list = doc["entities"];
    if (!list.is_array()) list = json::array();
    std::vector<std::string> ids;
    for (json& e : list) e["Id"] = ids.emplace_back(EntityId::generate().str());
    for (json& e : list) {
        const auto it = e.find("Parent");
        if (it == e.end()) continue;
        if (it->is_number_unsigned() && it->get<size_t>() < ids.size()) *it = ids[it->get<size_t>()];
        else e.erase(it);
    }
}

constexpr Migration kSteps[] = {{1, &entityIds}};

template <class... C>
struct ComponentList {};
using SerializedComponents = ComponentList<Tag, TransformComponent, MeshRenderer, RigidBody, Collider, Script, CameraComponent, CameraArm, Owner, PlayerStart, PlanarReflection, Streaming, ParticleEmitter, Light, PostProcess, SequencePlayer, BonePose>;

json writeEmitter(const ParticleEmitter& c) {
    using P = ParticleEmitter;
    return {{"playing", c.playing}, {"mode", c.mode == P::Mode::Burst ? "burst" : "continuous"}, {"rate", c.rate},
            {"burstCount", c.burstCount}, {"burstInterval", c.burstInterval}, {"maxParticles", c.maxParticles},
            {"shape", c.shape == P::Shape::Sphere ? "sphere" : c.shape == P::Shape::Box ? "box" : "point"}, {"radius", c.radius},
            {"spread", c.spread}, {"speed", c.speed}, {"speedRandom", c.speedRandom}, {"lifetime", c.lifetime},
            {"lifetimeRandom", c.lifetimeRandom}, {"gravity", c.gravity}, {"drag", c.drag}, {"sizeStart", c.sizeStart},
            {"sizeEnd", c.sizeEnd}, {"sizeRandom", c.sizeRandom}, {"colorStart", c.colorStart}, {"colorEnd", c.colorEnd},
            {"fadeIn", c.fadeIn}, {"fadeOut", c.fadeOut}, {"spin", c.spin}, {"worldSpace", c.worldSpace}, {"material", c.material},
            {"duration", c.duration}, {"destroyWhenDone", c.destroyWhenDone}};
}
void readEmitter(const json& j, ParticleEmitter& c) {
    using P = ParticleEmitter;
    const auto num = [&](const char* k, auto& v, auto lo, auto hi) { v = std::clamp(j.value(k, v), decltype(v)(lo), decltype(v)(hi)); };
    c.playing = j.value("playing", c.playing);
    c.mode = j.value("mode", std::string{}) == "burst" ? P::Mode::Burst : P::Mode::Continuous;
    const std::string shape = j.value("shape", std::string{});
    c.shape = shape == "sphere" ? P::Shape::Sphere : shape == "box" ? P::Shape::Box : P::Shape::Point;
    num("rate", c.rate, 0.0f, 100000.0f);
    num("burstCount", c.burstCount, 0, 100000);
    num("burstInterval", c.burstInterval, 0.0f, 3600.0f);
    num("maxParticles", c.maxParticles, 1, 100000);
    num("radius", c.radius, 0.0f, 1000.0f);
    num("spread", c.spread, 0.0f, 180.0f);
    num("speed", c.speed, 0.0f, 1000.0f);
    num("speedRandom", c.speedRandom, 0.0f, 1.0f);
    num("lifetime", c.lifetime, 0.01f, 600.0f);
    num("lifetimeRandom", c.lifetimeRandom, 0.0f, 1.0f);
    num("gravity", c.gravity, -10.0f, 10.0f);
    num("drag", c.drag, 0.0f, 50.0f);
    num("sizeStart", c.sizeStart, 0.0f, 10000.0f);
    num("sizeEnd", c.sizeEnd, 0.0f, 10000.0f);
    num("sizeRandom", c.sizeRandom, 0.0f, 1.0f);
    num("fadeIn", c.fadeIn, 0.0f, 600.0f);
    num("fadeOut", c.fadeOut, 0.0f, 600.0f);
    num("spin", c.spin, -50.0f, 50.0f);
    c.colorStart = j.value("colorStart", c.colorStart);
    c.colorEnd = j.value("colorEnd", c.colorEnd);
    c.worldSpace = j.value("worldSpace", c.worldSpace);
    c.material = j.value("material", c.material);
    num("duration", c.duration, 0.0f, 3600.0f);
    c.destroyWhenDone = j.value("destroyWhenDone", c.destroyWhenDone);
}

/// Per-component encode/decode. Reads use value() defaults so older files stay loadable.
struct Codec {
    AssetManager& assets;

    json write(const Tag& c) const { return c.name; }
    void read(const json& j, Tag& c) const { c.name = j.get<std::string>(); }

    json write(const TransformComponent& c) const {
        return {{"position", c.position}, {"rotation", c.rotation}, {"scale", c.scale}};
    }
    void read(const json& j, TransformComponent& c) const {
        c.position = j.value("position", c.position);
        c.rotation = j.value("rotation", c.rotation);
        c.scale = j.value("scale", c.scale);
    }

    json write(const MeshRenderer& c) const {
        json j{{"model", assets.key(c.model)}, {"tint", c.tint}};
        if (!c.material.empty()) j["material"] = c.material;
        if (c.isStatic) j["static"] = true;
        if (!c.castShadow) j["castShadow"] = false;
        if (c.pivot.x != 0.0f || c.pivot.y != 0.0f || c.pivot.z != 0.0f) j["pivot"] = c.pivot;
        if (c.visibleTo != Visibility::Everyone)
            j["visibleTo"] = c.visibleTo == Visibility::Owner ? "owner" : c.visibleTo == Visibility::Others ? "others" : "debug";
        return j;
    }
    void read(const json& j, MeshRenderer& c) const {
        c.model = assets.model(j.value("model", std::string{"builtin:cube"}));
        c.tint = j.value("tint", c.tint);
        c.material = j.value("material", std::string{});
        c.isStatic = j.value("static", false);
        c.castShadow = j.value("castShadow", true);
        c.pivot = j.value("pivot", Vector3{});
        const std::string vis = j.value("visibleTo", std::string{});
        c.visibleTo = vis == "owner" ? Visibility::Owner : vis == "others" ? Visibility::Others : vis == "debug" ? Visibility::Debug : Visibility::Everyone;
    }

    json write(const RigidBody& c) const {
        return {{"type", c.type}, {"density", c.density}, {"friction", c.friction}, {"restitution", c.restitution}, {"lockRotation", c.lockRotation}};
    }
    void read(const json& j, RigidBody& c) const {
        c.type = j.value("type", c.type);
        c.density = j.value("density", c.density);
        c.lockRotation = j.value("lockRotation", c.lockRotation);
        c.friction = j.value("friction", c.friction);
        c.restitution = j.value("restitution", c.restitution);
    }

    json write(const Collider& c) const {
        return {{"shape", c.shape}, {"halfExtents", c.halfExtents}, {"radius", c.radius}, {"trigger", c.trigger}};
    }
    void read(const json& j, Collider& c) const {
        c.shape = j.value("shape", c.shape);
        c.halfExtents = j.value("halfExtents", c.halfExtents);
        c.radius = j.value("radius", c.radius);
        c.trigger = j.value("trigger", c.trigger);
    }

    json write(const Script& c) const {
        json j{{"path", c.path}};
        if (c.args.empty()) return j;
        json& args = j["args"] = json::object();
        for (const auto& [name, v] : c.args)
            std::visit([&]<class T>(const T& x) {
                if constexpr (std::is_same_v<T, EntityRef>) args[name] = json{{"entity", x ? json(x.id.str()) : json(nullptr)}}; // {"entity": "00f3..."}
                else args[name] = x; // bool, int, float, string, color [r,g,b,a]
            }, v);
        return j;
    }
    void read(const json& j, Script& c) const {
        c.path = j.value("path", c.path);
        c.args.clear();
        if (const auto it = j.find("args"); it != j.end() && it->is_object())
            for (const auto& [name, v] : it->items()) {
                if (v.is_boolean()) c.args[name] = v.get<bool>();
                else if (v.is_number_integer()) c.args[name] = v.get<int64_t>();
                else if (v.is_number()) c.args[name] = v.get<double>();
                else if (v.is_string()) c.args[name] = v.get<std::string>();
                else if (v.is_array() && v.size() == 4) c.args[name] = v.get<Color>();
                else if (v.is_object() && v.contains("entity")) {
                    const json& id = v["entity"];
                    c.args[name] = EntityRef{id.is_string() ? EntityId::parse(id.get<std::string>()).value_or(EntityId{}) : EntityId{}};
                }
            }
    }

    json write(const CameraArm& c) const {
        return {{"offset", c.offset}, {"length", c.length}, {"yaw", c.yaw}, {"pitch", c.pitch}, {"followParentYaw", c.followParentYaw},
                {"lag", c.lag}, {"probeRadius", c.probeRadius}, {"collide", c.collide}};
    }
    void read(const json& j, CameraArm& c) const {
        c.offset = j.value("offset", c.offset);
        c.length = j.value("length", c.length);
        c.yaw = j.value("yaw", c.yaw);
        c.pitch = j.value("pitch", c.pitch);
        c.followParentYaw = j.value("followParentYaw", c.followParentYaw);
        c.lag = j.value("lag", c.lag);
        c.probeRadius = j.value("probeRadius", c.probeRadius);
        c.collide = j.value("collide", c.collide);
    }

    json write(const CameraComponent& c) const {
        json j{{"fov", c.fov}, {"primary", c.primary}};
        if (c.physical) j["physical"] = true, j["sensor"] = {c.sensorWidth, c.sensorHeight}, j["focalLength"] = c.focalLength;
        if (c.depthOfField)
            j["depthOfField"] = {{"aperture", c.aperture}, {"focusDistance", c.focusDistance}, {"autoFocus", c.autoFocus}, {"maxBlur", c.maxBlur}};
        return j;
    }

    json write(const Owner& c) const { return {{"player", c.player + 1}}; } // people count players from 1
    void read(const json& j, Owner& c) const { c.player = static_cast<PlayerId>(std::clamp(j.value("player", 1), 1, kMaxPlayers) - 1); }

    json write(const PlanarReflection& c) const { return {{"strength", c.strength}, {"distortion", c.distortion}}; }
    void read(const json& j, PlanarReflection& c) const {
        c.strength = std::clamp(j.value("strength", c.strength), 0.0f, 1.0f);
        c.distortion = std::clamp(j.value("distortion", c.distortion), 0.0f, 0.5f);
    }

    json write(const BonePose& c) const {
        json bones = json::object();
        for (const auto& [name, b] : c.bones) {
            json j{{"rotation", {b.rotation.x, b.rotation.y, b.rotation.z, b.rotation.w}}};
            if (b.moved) j["translation"] = {b.translation.x, b.translation.y, b.translation.z};
            bones[name] = std::move(j);
        }
        return {{"weight", c.weight}, {"bones", std::move(bones)}};
    }
    void read(const json& j, BonePose& c) const {
        c.weight = std::clamp(j.value("weight", c.weight), 0.0f, 1.0f);
        if (const auto bones = j.find("bones"); bones != j.end() && bones->is_object()) {
            c.bones.clear();
            for (auto it = bones->begin(); it != bones->end(); ++it) {
                BonePose::Bone b;
                if (const auto r = it->find("rotation"); r != it->end() && r->is_array() && r->size() == 4)
                    b.rotation = {(*r)[0].get<float>(), (*r)[1].get<float>(), (*r)[2].get<float>(), (*r)[3].get<float>()};
                if (const auto t = it->find("translation"); t != it->end() && t->is_array() && t->size() == 3)
                    b.moved = true, b.translation = {(*t)[0].get<float>(), (*t)[1].get<float>(), (*t)[2].get<float>()};
                c.bones[it.key()] = b;
            }
        }
    }

    json write(const SequencePlayer& c) const {
        return {{"sequence", c.sequence}, {"playOnStart", c.playOnStart}, {"loop", c.loop}, {"speed", c.speed}, {"cameraCuts", c.cameraCuts}};
    }
    void read(const json& j, SequencePlayer& c) const {
        c.sequence = j.value("sequence", c.sequence);
        c.playOnStart = j.value("playOnStart", c.playOnStart);
        c.loop = j.value("loop", c.loop);
        c.speed = std::clamp(j.value("speed", c.speed), -100.0f, 100.0f);
        c.cameraCuts = j.value("cameraCuts", c.cameraCuts);
    }

    json write(const PostProcess& c) const {
        const PostProcess::Overrides& o = c.overrides;
        return {{"priority", c.priority},
                {"unbound", c.unbound},
                {"overrides",
                 {{"tonemap", o.tonemap}, {"bloom", o.bloom}, {"reflections", o.reflections}, {"lightShafts", o.lightShafts}, {"effects", o.effects}, {"exposure", o.exposure}}},
                {"exposure", c.exposure},
                {"settings", postToJson(c.settings)}};
    }
    void read(const json& j, PostProcess& c) const {
        c.priority = j.value("priority", 0);
        c.unbound = j.value("unbound", true);
        if (const auto o = j.find("overrides"); o != j.end() && o->is_object())
            for (const auto& [key, flag] : {std::pair{"tonemap", &c.overrides.tonemap}, std::pair{"bloom", &c.overrides.bloom},
                                            std::pair{"reflections", &c.overrides.reflections}, std::pair{"lightShafts", &c.overrides.lightShafts},
                                            std::pair{"effects", &c.overrides.effects}, std::pair{"exposure", &c.overrides.exposure}})
                *flag = o->value(key, false);
        c.exposure = std::clamp(j.value("exposure", c.exposure), 0.01f, 100.0f);
        if (const auto s = j.find("settings"); s != j.end() && s->is_object()) postFromJson(*s, c.settings);
    }

    json write(const Light& c) const {
        json j{{"color", c.color}, {"intensity", c.intensity}, {"range", c.range}, {"radius", c.radius}, {"flicker", c.flicker}};
        if (c.type == Light::Type::Spot) j["type"] = "spot", j["innerAngle"] = c.innerAngle, j["outerAngle"] = c.outerAngle;
        if (c.function != Light::Function::None)
            j["function"] = kLightFunctions[static_cast<size_t>(c.function)], j["functionScale"] = c.functionScale, j["functionSpeed"] = c.functionSpeed, j["functionIntensity"] = c.functionIntensity;
        return j;
    }
    void read(const json& j, Light& c) const {
        c.color = j.value("color", c.color);
        c.intensity = std::clamp(j.value("intensity", c.intensity), 0.0f, 100000.0f);
        c.range = std::clamp(j.value("range", c.range), 0.1f, 1000.0f);
        c.radius = std::clamp(j.value("radius", c.radius), 0.01f, 100.0f);
        c.flicker = std::clamp(j.value("flicker", c.flicker), 0.0f, 1.0f);
        c.type = j.value("type", "point") == "spot" ? Light::Type::Spot : Light::Type::Point;
        c.outerAngle = std::clamp(j.value("outerAngle", c.outerAngle), 1.0f, 89.0f);
        c.innerAngle = std::clamp(j.value("innerAngle", c.innerAngle), 0.0f, c.outerAngle);
        const std::string fn = j.value("function", "none");
        for (size_t i = 0; i < kLightFunctions.size(); ++i)
            if (fn == kLightFunctions[i]) c.function = static_cast<Light::Function>(i);
        c.functionScale = std::clamp(j.value("functionScale", c.functionScale), 0.01f, 1000.0f);
        c.functionSpeed = std::clamp(j.value("functionSpeed", c.functionSpeed), -100.0f, 100.0f);
        c.functionIntensity = std::clamp(j.value("functionIntensity", c.functionIntensity), 0.0f, 1.0f);
    }

    json write(const ParticleEmitter& c) const { return writeEmitter(c); }
    void read(const json& j, ParticleEmitter& c) const { readEmitter(j, c); }

    json write(const Streaming& c) const { return {{"alwaysLoaded", c.alwaysLoaded}}; }
    void read(const json& j, Streaming& c) const { c.alwaysLoaded = j.value("alwaysLoaded", c.alwaysLoaded); }

    json write(const PlayerStart& c) const { return {{"player", c.player == kAnyPlayer ? 0 : c.player + 1}}; } // 0 = anyone
    void read(const json& j, PlayerStart& c) const {
        const int p = std::clamp(j.value("player", 0), 0, kMaxPlayers);
        c.player = p == 0 ? kAnyPlayer : static_cast<PlayerId>(p - 1);
    }
    void read(const json& j, CameraComponent& c) const {
        c.fov = j.value("fov", c.fov);
        c.physical = j.value("physical", false);
        if (const auto s = j.find("sensor"); s != j.end() && s->is_array() && s->size() == 2)
            c.sensorWidth = std::clamp(s->at(0).get<float>(), 1.0f, 200.0f), c.sensorHeight = std::clamp(s->at(1).get<float>(), 1.0f, 200.0f);
        c.focalLength = std::clamp(j.value("focalLength", c.focalLength), 1.0f, 5000.0f);
        const auto d = j.find("depthOfField");
        c.depthOfField = d != j.end() && d->is_object();
        if (c.depthOfField) {
            c.aperture = std::clamp(d->value("aperture", c.aperture), 0.5f, 64.0f);
            c.focusDistance = std::clamp(d->value("focusDistance", c.focusDistance), 0.01f, 100000.0f);
            c.autoFocus = d->value("autoFocus", false);
            c.maxBlur = std::clamp(d->value("maxBlur", c.maxBlur), 0.1f, 10.0f);
        }
        c.primary = j.value("primary", c.primary);
    }
};

// ---- Game components (game/Registry.hpp): saved from their fields() list ----

json writeColor(Color c) { return {c.r, c.g, c.b, c.a}; }

/// Fields -> a JSON object. Enums with names are saved by name (survive reordering), refs as id text.
struct FieldWriter final : Fields {
    json out = json::object();
    void field(const char* n, bool& v, const FieldInfo&) override { out[n] = v; }
    void field(const char* n, int32_t& v, const FieldInfo& i) override {
        if (v >= 0 && static_cast<size_t>(v) < i.names.size()) out[n] = i.names[static_cast<size_t>(v)];
        else out[n] = v;
    }
    void field(const char* n, float& v, const FieldInfo&) override { out[n] = v; }
    void field(const char* n, std::string& v, const FieldInfo&) override { out[n] = v; }
    void field(const char* n, Vector2& v, const FieldInfo&) override { out[n] = {v.x, v.y}; }
    void field(const char* n, Vector3& v, const FieldInfo&) override { out[n] = {v.x, v.y, v.z}; }
    void field(const char* n, Color& v, const FieldInfo&) override { out[n] = writeColor(v); }
    void field(const char* n, EntityRef& v, const FieldInfo&) override { out[n] = v ? json(v.id.str()) : json(nullptr); }
    void list(const char* n, void* v, const ListAccess& a, const FieldInfo&) override {
        json arr = json::array();
        for (size_t i = 0, count = a.size(v); i < count; ++i) {
            FieldWriter w;
            a.fields(a.at(v, i), w);
            arr.push_back(std::move(w.out));
        }
        out[n] = std::move(arr);
    }
};

/// A JSON object -> fields. Anything missing or of the wrong shape keeps the component's default,
/// so adding, removing or retyping a field never breaks old levels.
struct FieldReader final : Fields {
    const json& in;
    explicit FieldReader(const json& j) : in(j) {}
    const json* at(const char* n) const {
        const auto it = in.find(n);
        return it == in.end() ? nullptr : &*it;
    }
    bool floats(const json* j, size_t count) const {
        return j && j->is_array() && j->size() == count && std::ranges::all_of(*j, [](const json& x) { return x.is_number(); });
    }
    void field(const char* n, bool& v, const FieldInfo&) override {
        if (const json* j = at(n); j && j->is_boolean()) v = j->get<bool>();
    }
    void field(const char* n, int32_t& v, const FieldInfo& i) override {
        const json* j = at(n);
        if (j && j->is_number_integer()) v = j->get<int32_t>();
        else if (j && j->is_string())
            for (size_t k = 0; k < i.names.size(); ++k)
                if (j->get<std::string>() == i.names[k]) v = static_cast<int32_t>(k);
    }
    void field(const char* n, float& v, const FieldInfo&) override {
        if (const json* j = at(n); j && j->is_number()) v = j->get<float>();
    }
    void field(const char* n, std::string& v, const FieldInfo&) override {
        if (const json* j = at(n); j && j->is_string()) v = j->get<std::string>();
    }
    void field(const char* n, Vector2& v, const FieldInfo&) override {
        if (const json* j = at(n); floats(j, 2)) v = {(*j)[0].get<float>(), (*j)[1].get<float>()};
    }
    void field(const char* n, Vector3& v, const FieldInfo&) override {
        if (const json* j = at(n); floats(j, 3)) v = {(*j)[0].get<float>(), (*j)[1].get<float>(), (*j)[2].get<float>()};
    }
    void field(const char* n, Color& v, const FieldInfo&) override {
        if (const json* j = at(n); floats(j, 4)) v = j->get<Color>();
    }
    void field(const char* n, EntityRef& v, const FieldInfo&) override {
        if (const json* j = at(n); j && j->is_string()) v.id = EntityId::parse(j->get<std::string>()).value_or(EntityId{});
        else if (j && j->is_null()) v = {};
    }
    void list(const char* n, void* v, const ListAccess& a, const FieldInfo&) override {
        const json* j = at(n);
        if (!j || !j->is_array()) return;
        a.resize(v, 0); // fresh elements: each one's missing keys keep the element type's defaults
        a.resize(v, j->size());
        for (size_t i = 0; i < j->size(); ++i)
            if ((*j)[i].is_object()) {
                FieldReader r((*j)[i]);
                a.fields(a.at(v, i), r);
            }
    }
};

/// Re-points references at entities that were copied along (a prefab instance, a paste).
struct RefRemapper final : Fields {
    const std::unordered_map<uint64_t, EntityId>& to;
    explicit RefRemapper(const std::unordered_map<uint64_t, EntityId>& m) : to(m) {}
    using Fields::field; // only refs change; the other types keep the no-op defaults
    void field(const char*, EntityRef& v, const FieldInfo&) override {
        if (const auto it = to.find(v.id.value); it != to.end()) v.id = it->second;
    }
};

template <class... C>
constexpr bool builtinName(std::string_view key, ComponentList<C...>) {
    return ((key == C::kName) || ...) || key == EntityId::kName || key == "Parent";
}

template <class... C>
json writeEntity(const entt::registry& reg, entt::entity e, const Codec& codec, ComponentList<C...>) {
    json j = json::object();
    ([&] { if (const auto* c = reg.try_get<C>(e)) j[C::kName] = codec.write(*c); }(), ...);
    auto& mut = const_cast<entt::registry&>(reg); // the visitor interface takes references; FieldWriter only reads
    for (const game::ComponentType& type : game::registry().components())
        if (void* c = type.get(mut, e)) {
            FieldWriter w;
            type.fields(c, w);
            j[type.name] = std::move(w.out);
        }
    if (const auto* unknown = reg.try_get<UnknownComponents>(e))
        for (const auto& [name, text] : unknown->json) j[name] = json::parse(text, nullptr, false);
    return j;
}

template <class... C>
void readEntity(entt::registry& reg, entt::entity e, const json& j, const Codec& codec, ComponentList<C...> list) {
    ([&] { if (const auto it = j.find(C::kName); it != j.end()) codec.read(*it, reg.get_or_emplace<C>(e)); }(), ...);
    for (const auto& [key, value] : j.items()) {
        if (builtinName(key, list)) continue;
        if (const game::ComponentType* type = game::registry().component(key)) {
            type->emplace(reg, e);
            FieldReader r(value);
            type->fields(type->get(reg, e), r);
        } else {
            reg.get_or_emplace<UnknownComponents>(e).json[key] = value.dump();
        }
    }
}

json parse(std::string_view text, const char* what) {
    try {
        return json::parse(text);
    } catch (const json::parse_error& err) {
        throw std::runtime_error(std::string(what) + " parse error: " + err.what());
    }
}

/// Entities as an array, each with its "Id"; "Parent" is the parent's id when the parent is in the
/// list too (parents outside it, e.g. above a prefab's root, aren't written).
json writeEntities(const entt::registry& reg, const Codec& codec, const std::vector<entt::entity>& list) {
    const std::unordered_set<entt::entity> inList(list.begin(), list.end());
    const auto transient = [&](entt::entity e) { // made by the game while it ran (or under something that was)
        for (entt::entity x = e; x != entt::null; x = hierarchy::parentOf(reg, x))
            if (reg.all_of<Transient>(x)) return true;
        return false;
    };
    json out = json::array();
    for (const entt::entity e : list) {
        if (transient(e)) continue;
        json j = writeEntity(reg, e, codec, SerializedComponents{});
        if (const auto* id = reg.try_get<EntityId>(e)) j[EntityId::kName] = id->str();
        if (const entt::entity p = hierarchy::parentOf(reg, e); inList.contains(p))
            if (const auto* pid = reg.try_get<EntityId>(p)) j["Parent"] = pid->str();
        out.push_back(std::move(j));
    }
    return out;
}

/// Creates every entity first, then links parents (they may come later in the list). Keeps the
/// file's ids, or gives every entity a fresh one (`freshIds`: prefab instances, pastes, duplicates);
/// parents are found by the file's ids either way.
std::vector<entt::entity> readEntities(Scene& scene, const Codec& codec, const json& list, bool freshIds) {
    Interactions::registerTypes(); // the engine's own game components (Interactor, Pickup, Hands...): known before anything reads them
    std::vector<entt::entity> made;
    std::unordered_map<std::string, entt::entity> byFileId;
    for (const json& je : list) {
        const std::string fileId = je.value(EntityId::kName, std::string{});
        const EntityId id = freshIds ? EntityId{} : EntityId::parse(fileId).value_or(EntityId{});
        const entt::entity e = made.emplace_back(scene.create("Entity", id)); // a taken id gets a fresh one
        readEntity(scene.registry(), e, je, codec, SerializedComponents{});
        if (!fileId.empty() && !byFileId.try_emplace(fileId, e).second)
            TraceLog(LOG_WARNING, "SCENE: two entities share the id %s; the second got a new one", fileId.c_str());
    }
    if (freshIds) { // references between the copied entities follow them to their new ids
        std::unordered_map<uint64_t, EntityId> remap;
        for (const auto& [fileId, e] : byFileId)
            if (const auto old = EntityId::parse(fileId)) remap.emplace(old->value, scene.idOf(e));
        RefRemapper r(remap);
        for (const entt::entity e : made) {
            for (const game::ComponentType& type : game::registry().components())
                if (void* c = type.get(scene.registry(), e)) type.fields(c, r);
            if (auto* script = scene.registry().try_get<Script>(e)) // entity args too: a door's lever points at its own door
                for (auto& [name, value] : script->args)
                    if (auto* ref = std::get_if<EntityRef>(&value)) r.field(name.c_str(), *ref, FieldInfo{});
        }
    }
    for (size_t i = 0; i < made.size(); ++i) {
        const auto it = list[i].find("Parent");
        if (it == list[i].end() || !it->is_string()) continue;
        const auto parent = byFileId.find(it->get<std::string>());
        // The file stores local transforms already: link without hierarchy::attach's world fix-up.
        if (parent != byFileId.end() && parent->second != made[i] && !hierarchy::isAncestor(scene.registry(), made[i], parent->second))
            scene.registry().emplace_or_replace<Parent>(made[i], parent->second);
    }
    return made;
}

/// Parses and upgrades a scene or prefab document to kVersion.
json parseCurrent(std::string_view text, const char* what) {
    json doc = parse(text, what);
    if (!doc.is_object()) throw std::runtime_error(std::string(what) + " isn't a JSON object");
    upgrade(doc, kSteps, kVersion, what);
    return doc;
}

json writeSky(const SkySettings& s) {
    return {{"enabled", s.enabled},       {"drivesLight", s.drivesLight}, {"latitude", s.latitude},   {"longitude", s.longitude},
            {"utcOffset", s.utcOffset},   {"date", {s.year, s.month, s.day}},  {"timeOfDay", s.timeOfDay}, {"timeRunning", s.timeRunning},
            {"timeScale", s.timeScale},   {"cloudCover", s.cloudCover}, {"cloudSpeed", s.cloudSpeed}, {"sunSize", s.sunSize},
            {"nightBrightness", s.nightBrightness}, {"moonBrightness", s.moonBrightness}, {"physical", s.physical},
            {"sunAzimuth", s.sunAzimuth}, {"sunHeight", s.sunHeight}};
}

void readSky(const json& j, SkySettings& s) {
    s.enabled = j.value("enabled", s.enabled);
    s.drivesLight = j.value("drivesLight", s.drivesLight);
    s.latitude = j.value("latitude", s.latitude);
    s.longitude = j.value("longitude", s.longitude);
    s.utcOffset = j.value("utcOffset", s.utcOffset);
    if (const auto it = j.find("date"); it != j.end() && it->is_array() && it->size() == 3)
        s.year = (*it)[0].get<int>(), s.month = (*it)[1].get<int>(), s.day = (*it)[2].get<int>();
    s.timeOfDay = j.value("timeOfDay", s.timeOfDay);
    s.timeRunning = j.value("timeRunning", s.timeRunning);
    s.timeScale = j.value("timeScale", s.timeScale);
    s.cloudCover = j.value("cloudCover", s.cloudCover);
    s.cloudSpeed = j.value("cloudSpeed", s.cloudSpeed);
    s.sunSize = j.value("sunSize", s.sunSize);
    s.nightBrightness = j.value("nightBrightness", s.nightBrightness);
    s.moonBrightness = j.value("moonBrightness", s.moonBrightness);
    s.physical = j.value("physical", s.physical);
    s.sunAzimuth = j.value("sunAzimuth", s.sunAzimuth);
    s.sunHeight = j.value("sunHeight", s.sunHeight);
}

template <class T> json writeFields(const T& v) {
    json j = json::object();
    visitFields(v, [&](const char* name, const auto& field) { j[name] = field; });
    return j;
}
template <class T> void readFields(const json& j, T& v) {
    if (!j.is_object()) return;
    visitFields(v, [&](const char* name, auto& field) { field = j.value(name, field); });
}

/// Keys of "world" the engine itself writes; any other belongs to a plugin (Scene::pluginSettings).
constexpr std::string_view kWorldKeys[] = {"sky",       "lightDir", "lightColor", "lightIntensity", "ambientSky", "ambientGround", "ambientIntensity",
                                           "fogColor",  "fogDensity", "fogHeight", "exposure", "background", "gravity",  "playerPrefab", "players", "partition", "clouds", "weather"};

json writeWorld(const Scene& scene, bool all = false) {
    const WorldSettings& w = scene.world();
    const Environment& e = w.environment;
    json j = {{"sky", writeSky(w.sky)},{"lightDir", e.lightDir},         {"lightColor", e.lightColor}, {"lightIntensity", e.lightIntensity},
            {"ambientSky", e.ambientSky},     {"ambientGround", e.ambientGround}, {"ambientIntensity", e.ambientIntensity},
            {"fogColor", e.fogColor},         {"fogDensity", e.fogDensity}, {"fogHeight", e.fogHeight}, {"exposure", e.exposure},
            {"background", w.background},     {"gravity", w.gravity}, {"playerPrefab", w.playerPrefab},
            {"partition", writeFields(w.partition)}};
    if (all || w.players.override) j["players"] = writeFields(w.players);
    if (all || w.clouds.enabled || w.clouds.layers[0].coverage != CloudSettings{}.layers[0].coverage) j["clouds"] = writeFields(w.clouds); // older files stay as they were
    if (all || w.weather.enabled) j["weather"] = writeFields(w.weather);
    for (const auto& [key, text] : scene.pluginSettings())
        if (std::ranges::find(kWorldKeys, key) == std::end(kWorldKeys)) j[key] = json::parse(text);
    return j;
}

void readWorld(const json& j, Scene& scene) {
    WorldSettings& w = scene.world();
    Environment& e = w.environment;
    e.lightDir = j.value("lightDir", e.lightDir);
    e.lightColor = j.value("lightColor", e.lightColor);
    e.lightIntensity = j.value("lightIntensity", e.lightIntensity);
    e.ambientSky = j.value("ambientSky", e.ambientSky);
    e.ambientGround = j.value("ambientGround", e.ambientGround);
    e.ambientIntensity = j.value("ambientIntensity", e.ambientIntensity);
    e.fogColor = j.value("fogColor", e.fogColor);
    e.fogDensity = j.value("fogDensity", e.fogDensity);
    e.fogHeight = j.value("fogHeight", e.fogHeight);
    e.exposure = j.value("exposure", e.exposure);
    w.background = j.value("background", w.background);
    w.gravity = j.value("gravity", w.gravity);
    w.playerPrefab = j.value("playerPrefab", w.playerPrefab);
    if (const auto it = j.find("sky"); it != j.end() && it->is_object()) readSky(*it, w.sky);
    if (const auto it = j.find("partition"); it != j.end()) readFields(*it, w.partition);
    w.clouds = {};
    if (const auto it = j.find("clouds"); it != j.end()) readFields(*it, w.clouds);
    w.weather = {};
    if (const auto it = j.find("weather"); it != j.end()) readFields(*it, w.weather);
    w.players = {};
    if (const auto it = j.find("players"); it != j.end()) {
        readFields(*it, w.players);
        w.players.localPlayers = std::clamp(w.players.localPlayers, 1, kMaxPlayers);
        w.players.maxPlayers = std::clamp(w.players.maxPlayers, w.players.localPlayers, kMaxPlayers);
    }
    for (const auto& [key, value] : j.items()) // the rest is plugins' (kept as is while a plugin is off)
        if (std::ranges::find(kWorldKeys, key) == std::end(kWorldKeys)) scene.setPluginSettings(key, value.dump());
}


} // namespace

std::string worldToJson(const Scene& scene) { return writeWorld(scene, true).dump(); }

void worldFromJson(Scene& scene, std::string_view text) {
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) throw std::runtime_error("world settings: not a JSON object");
    readWorld(j, scene);
}

std::string toJson(const Scene& scene) {
    const auto& reg = scene.registry();
    const Codec codec{const_cast<AssetManager&>(scene.assets())}; // write path only reads keys

    // Sort by entity id so files are stable across saves (pool order changes on delete).
    auto view = reg.view<const Tag>();
    std::vector<entt::entity> order(view.begin(), view.end());
    std::ranges::sort(order, {}, [](entt::entity e) { return entt::to_integral(e); });

    return json{{"version", kVersion}, {"world", writeWorld(scene)}, {"entities", writeEntities(reg, codec, order)}}.dump(2);
}

void fromJson(Scene& scene, std::string_view text) {
    const json doc = parseCurrent(text, "scene");

    scene.clear();
    if (const auto it = doc.find("world"); it != doc.end() && it->is_object()) readWorld(*it, scene);
    scene.applyWorld();
    readEntities(scene, Codec{scene.assets()}, doc.value("entities", json::array()), false);
}

std::string entityToJson(const Scene& scene, entt::entity e) {
    const auto& reg = scene.registry();
    const Codec codec{const_cast<AssetManager&>(scene.assets())};
    return json{{"version", kVersion}, {"entities", writeEntities(reg, codec, hierarchy::subtree(reg, e))}}.dump(2);
}

entt::entity instantiate(Scene& scene, std::string_view text) {
    const json doc = parseCurrent(text, "prefab");
    const auto made = readEntities(scene, Codec{scene.assets()}, doc.value("entities", json::array()), true);
    if (made.empty()) throw std::runtime_error("prefab has no entities");
    return made.front(); // the root: subtree() lists it first
}

std::string entitiesToJson(const Scene& scene, std::span<const entt::entity> entities, int indent) {
    const auto& reg = scene.registry();
    std::vector<entt::entity> list;
    std::unordered_set<entt::entity> taken;
    for (const entt::entity root : entities) {
        if (!reg.valid(root)) continue;
        // Under another listed entity: it's copied with that one (its own subtree once).
        if (std::ranges::any_of(entities, [&](entt::entity o) { return o != root && reg.valid(o) && hierarchy::isAncestor(reg, o, root); })) continue;
        for (const entt::entity e : hierarchy::subtree(reg, root))
            if (taken.insert(e).second) list.push_back(e);
    }
    const Codec codec{const_cast<AssetManager&>(scene.assets())};
    return json{{"version", kVersion}, {"entities", writeEntities(reg, codec, list)}}.dump(indent);
}

namespace {
std::vector<entt::entity> instantiateTrees(Scene& scene, std::string_view text, bool freshIds) {
    const json doc = parseCurrent(text, "prefab");
    const json list = doc.value("entities", json::array());
    const auto made = readEntities(scene, Codec{scene.assets()}, list, freshIds);
    std::vector<entt::entity> roots;
    for (size_t i = 0; i < made.size(); ++i)
        if (!list[i].contains("Parent") || !scene.registry().all_of<Parent>(made[i])) roots.push_back(made[i]);
    return roots;
}
} // namespace

std::vector<entt::entity> instantiateAll(Scene& scene, std::string_view text) { return instantiateTrees(scene, text, true); }
std::vector<entt::entity> restore(Scene& scene, std::string_view text) { return instantiateTrees(scene, text, false); }

namespace {

/// Calls `fn(component, isBuiltin)`-style handlers for the component called `name` on `e`:
/// the built-in ones through the Codec, C++ game components through their fields().
template <class... C>
std::optional<json> writeOne(const entt::registry& reg, entt::entity e, std::string_view name, const Codec& codec, ComponentList<C...>) {
    std::optional<json> out;
    ([&] { if (!out && name == C::kName) if (const auto* c = reg.try_get<C>(e)) out = codec.write(*c); }(), ...);
    if (out) return out;
    if (const game::ComponentType* type = game::registry().component(std::string(name)))
        if (void* c = type->get(const_cast<entt::registry&>(reg), e)) {
            FieldWriter w;
            type->fields(c, w);
            return std::move(w.out);
        }
    return std::nullopt;
}

template <class... C>
bool readOne(entt::registry& reg, entt::entity e, std::string_view name, const json& j, const Codec& codec, ComponentList<C...>) {
    bool done = false;
    ([&] { if (!done && name == C::kName) if (auto* c = reg.try_get<C>(e)) codec.read(j, *c), done = true; }(), ...);
    if (done) return true;
    if (const game::ComponentType* type = game::registry().component(std::string(name)))
        if (void* c = type->get(reg, e)) {
            FieldReader r(j);
            type->fields(c, r);
            return true;
        }
    return false;
}

template <class... C>
std::optional<json> writeDefault(std::string_view name, const Codec& codec, ComponentList<C...>) {
    std::optional<json> out;
    ([&] { if (!out && name == C::kName) out = codec.write(C{}); }(), ...);
    return out;
}

} // namespace

std::string componentToJson(const Scene& scene, entt::entity e, std::string_view name) {
    if (!scene.registry().valid(e)) return {};
    const auto j = writeOne(scene.registry(), e, name, Codec{const_cast<AssetManager&>(scene.assets())}, SerializedComponents{});
    return j ? j->dump() : std::string{};
}

bool componentFromJson(Scene& scene, entt::entity e, std::string_view name, std::string_view text) {
    const json j = json::parse(text, nullptr, false); // most are objects; Tag is just its name
    if (j.is_discarded() || !scene.registry().valid(e)) return false;
    try {
        return readOne(scene.registry(), e, name, j, Codec{scene.assets()}, SerializedComponents{});
    } catch (const json::exception&) { // the wrong shape for this component
        return false;
    }
}

std::optional<json> componentJson(const Scene& scene, entt::entity e, std::string_view name) {
    if (!scene.registry().valid(e)) return std::nullopt;
    return writeOne(scene.registry(), e, name, Codec{const_cast<AssetManager&>(scene.assets())}, SerializedComponents{});
}

json componentsJson(const Scene& scene, entt::entity e) {
    if (!scene.registry().valid(e)) return json::object();
    return writeEntity(scene.registry(), e, Codec{const_cast<AssetManager&>(scene.assets())}, SerializedComponents{});
}

bool setComponentJson(Scene& scene, entt::entity e, std::string_view name, const json& j) {
    if (!scene.registry().valid(e)) return false;
    try {
        return readOne(scene.registry(), e, name, j, Codec{scene.assets()}, SerializedComponents{});
    } catch (const json::exception&) {
        return false;
    }
}

std::string defaultComponentJson(const Scene& scene, std::string_view name) {
    const Codec codec{const_cast<AssetManager&>(scene.assets())};
    if (auto j = writeDefault(name, codec, SerializedComponents{})) return j->dump();
    if (const game::ComponentType* type = game::registry().component(std::string(name))) { // a scratch registry holds a default one
        entt::registry scratch;
        const entt::entity e = scratch.create();
        type->emplace(scratch, e);
        FieldWriter w;
        type->fields(type->get(scratch, e), w);
        return w.out.dump();
    }
    return {};
}

entt::entity spawn(Scene& scene, std::string_view prefab) {
    struct Cached {
        std::filesystem::file_time_type stamp;
        std::string text;
    };
    static std::unordered_map<std::string, Cached> cache; // by file: edits are picked up, not re-read every spawn
    const std::filesystem::path file = scene.assets().path("prefabs/" + std::string(prefab) + ".prefab.json");
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(file, ec);
    if (ec) {
        TraceLog(LOG_WARNING, "SCENE: no prefab called '%.*s' (prefabs/%.*s.prefab.json)", int(prefab.size()), prefab.data(), int(prefab.size()), prefab.data());
        return entt::null;
    }
    Cached& c = cache[eng::utf8(file)];
    if (c.text.empty() || c.stamp != stamp) {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        c = {stamp, ss.str()};
    }
    try {
        return instantiate(scene, c.text);
    } catch (const std::exception& err) {
        TraceLog(LOG_ERROR, "SCENE: prefab '%.*s': %s", int(prefab.size()), prefab.data(), err.what());
        return entt::null;
    }
}

bool savePrefab(const Scene& scene, entt::entity e, const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << entityToJson(scene, e);
    return static_cast<bool>(out);
}

bool save(const Scene& scene, const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << toJson(scene);
    return static_cast<bool>(out);
}

std::string fieldsToJson(const std::function<void(Fields&)>& fields) {
    FieldWriter w;
    fields(w);
    return w.out.dump(2);
}

std::string emitterToJson(const ParticleEmitter& emitter) { return writeEmitter(emitter).dump(2); }

bool emitterFromJson(std::string_view text, ParticleEmitter& emitter) {
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return false;
    readEmitter(j, emitter);
    return true;
}

bool fieldsFromJson(std::string_view text, const std::function<void(Fields&)>& fields) {
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return false;
    FieldReader r(j);
    fields(r);
    return true;
}

bool load(Scene& scene, const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    try {
        fromJson(scene, ss.str());
        return true;
    } catch (const std::exception& err) {
        TraceLog(LOG_ERROR, "SCENE: %s (%s)", err.what(), eng::utf8(file).c_str());
        return false;
    }
}

} // namespace scene_io
} // namespace eng
