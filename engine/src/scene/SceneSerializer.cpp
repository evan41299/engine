#include "engine/scene/SceneSerializer.hpp"
#include "engine/core/Platform.hpp"

#include <fstream>
#include <unordered_map>
#include <sstream>

#include <nlohmann/json.hpp>

#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

using json = nlohmann::json;

// raylib math types <-> JSON arrays.
NLOHMANN_JSON_NAMESPACE_BEGIN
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
NLOHMANN_JSON_SERIALIZE_ENUM(ColliderShape, {{ColliderShape::Box, "box"}, {ColliderShape::Sphere, "sphere"}, {ColliderShape::Capsule, "capsule"}})

namespace scene_io {
namespace {

constexpr int kVersion = 1;

template <class... C>
struct ComponentList {};
using SerializedComponents = ComponentList<Tag, TransformComponent, MeshRenderer, RigidBody, Collider, Script, CameraComponent, CameraArm>;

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
        return j;
    }
    void read(const json& j, MeshRenderer& c) const {
        c.model = assets.model(j.value("model", std::string{"builtin:cube"}));
        c.tint = j.value("tint", c.tint);
        c.material = j.value("material", std::string{});
        c.isStatic = j.value("static", false);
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
            std::visit([&](const auto& x) { args[name] = x; }, v); // bool, int, float, string, color [r,g,b,a]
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

    json write(const CameraComponent& c) const { return {{"fov", c.fov}, {"primary", c.primary}}; }
    void read(const json& j, CameraComponent& c) const {
        c.fov = j.value("fov", c.fov);
        c.primary = j.value("primary", c.primary);
    }
};

template <class... C>
json writeEntity(const entt::registry& reg, entt::entity e, const Codec& codec, ComponentList<C...>) {
    json j = json::object();
    ([&] { if (const auto* c = reg.try_get<C>(e)) j[C::kName] = codec.write(*c); }(), ...);
    return j;
}

template <class... C>
void readEntity(entt::registry& reg, entt::entity e, const json& j, const Codec& codec, ComponentList<C...>) {
    ([&] { if (const auto it = j.find(C::kName); it != j.end()) codec.read(*it, reg.get_or_emplace<C>(e)); }(), ...);
}

/// Entities as an array; "Parent" is the index of the parent within the array (parents outside it,
/// e.g. above a prefab's root, aren't written).
json writeEntities(const entt::registry& reg, const Codec& codec, const std::vector<entt::entity>& list) {
    std::unordered_map<entt::entity, size_t> index;
    for (size_t i = 0; i < list.size(); ++i) index.emplace(list[i], i);
    json out = json::array();
    for (const entt::entity e : list) {
        json j = writeEntity(reg, e, codec, SerializedComponents{});
        if (const auto it = index.find(hierarchy::parentOf(reg, e)); it != index.end()) j["Parent"] = it->second;
        out.push_back(std::move(j));
    }
    return out;
}

/// Creates every entity first, then links parents (indices may point forward).
std::vector<entt::entity> readEntities(Scene& scene, const Codec& codec, const json& list) {
    std::vector<entt::entity> made;
    for (const json& je : list) {
        made.push_back(scene.create());
        readEntity(scene.registry(), made.back(), je, codec, SerializedComponents{});
    }
    for (size_t i = 0; i < made.size(); ++i) {
        const json& je = list[i];
        const auto it = je.find("Parent");
        if (it == je.end() || !it->is_number_unsigned()) continue;
        const size_t p = it->get<size_t>();
        // The file stores local transforms already: link without hierarchy::attach's world fix-up.
        if (p < made.size() && p != i && !hierarchy::isAncestor(scene.registry(), made[i], made[p]))
            scene.registry().emplace_or_replace<Parent>(made[i], made[p]);
    }
    return made;
}

json writeSky(const SkySettings& s) {
    return {{"enabled", s.enabled},       {"drivesLight", s.drivesLight}, {"latitude", s.latitude},   {"longitude", s.longitude},
            {"utcOffset", s.utcOffset},   {"date", {s.year, s.month, s.day}},  {"timeOfDay", s.timeOfDay}, {"timeRunning", s.timeRunning},
            {"timeScale", s.timeScale},   {"cloudCover", s.cloudCover}, {"cloudSpeed", s.cloudSpeed}, {"sunSize", s.sunSize},
            {"nightBrightness", s.nightBrightness}, {"moonBrightness", s.moonBrightness}};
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
}

json writeWorld(const WorldSettings& w) {
    const Environment& e = w.environment;
    return {{"sky", writeSky(w.sky)},{"lightDir", e.lightDir},         {"lightColor", e.lightColor}, {"lightIntensity", e.lightIntensity},
            {"ambientSky", e.ambientSky},     {"ambientGround", e.ambientGround}, {"ambientIntensity", e.ambientIntensity},
            {"fogColor", e.fogColor},         {"fogDensity", e.fogDensity}, {"exposure", e.exposure},
            {"background", w.background},     {"gravity", w.gravity}};
}

void readWorld(const json& j, WorldSettings& w) {
    Environment& e = w.environment;
    e.lightDir = j.value("lightDir", e.lightDir);
    e.lightColor = j.value("lightColor", e.lightColor);
    e.lightIntensity = j.value("lightIntensity", e.lightIntensity);
    e.ambientSky = j.value("ambientSky", e.ambientSky);
    e.ambientGround = j.value("ambientGround", e.ambientGround);
    e.ambientIntensity = j.value("ambientIntensity", e.ambientIntensity);
    e.fogColor = j.value("fogColor", e.fogColor);
    e.fogDensity = j.value("fogDensity", e.fogDensity);
    e.exposure = j.value("exposure", e.exposure);
    w.background = j.value("background", w.background);
    w.gravity = j.value("gravity", w.gravity);
    if (const auto it = j.find("sky"); it != j.end() && it->is_object()) readSky(*it, w.sky);
}

json parse(std::string_view text, const char* what) {
    try {
        return json::parse(text);
    } catch (const json::parse_error& err) {
        throw std::runtime_error(std::string(what) + " parse error: " + err.what());
    }
}

} // namespace

std::string toJson(const Scene& scene) {
    const auto& reg = scene.registry();
    const Codec codec{const_cast<AssetManager&>(scene.assets())}; // write path only reads keys

    // Sort by entity id so files are stable across saves (pool order changes on delete).
    auto view = reg.view<const Tag>();
    std::vector<entt::entity> order(view.begin(), view.end());
    std::ranges::sort(order, {}, [](entt::entity e) { return entt::to_integral(e); });

    return json{{"version", kVersion}, {"world", writeWorld(scene.world())}, {"entities", writeEntities(reg, codec, order)}}.dump(2);
}

void fromJson(Scene& scene, std::string_view text) {
    const json doc = parse(text, "scene");
    if (doc.value("version", 0) > kVersion) throw std::runtime_error("scene file is from a newer engine version");

    scene.clear();
    if (const auto it = doc.find("world"); it != doc.end() && it->is_object()) readWorld(*it, scene.world());
    scene.applyWorld();
    readEntities(scene, Codec{scene.assets()}, doc.value("entities", json::array()));
}

std::string entityToJson(const Scene& scene, entt::entity e) {
    const auto& reg = scene.registry();
    const Codec codec{const_cast<AssetManager&>(scene.assets())};
    const auto tree = hierarchy::subtree(reg, e);
    if (tree.size() <= 1) return writeEntity(reg, e, codec, SerializedComponents{}).dump(2); // the simple, original format
    return json{{"entities", writeEntities(reg, codec, tree)}}.dump(2);
}

entt::entity instantiate(Scene& scene, std::string_view text) {
    const json j = parse(text, "prefab");
    if (!j.is_object()) throw std::runtime_error("prefab isn't a JSON object");
    const Codec codec{scene.assets()};
    if (const auto it = j.find("entities"); it != j.end()) {
        const auto made = readEntities(scene, codec, *it);
        if (made.empty()) throw std::runtime_error("prefab has no entities");
        return made.front();
    }
    const entt::entity e = scene.create();
    readEntity(scene.registry(), e, j, codec, SerializedComponents{});
    return e;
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
