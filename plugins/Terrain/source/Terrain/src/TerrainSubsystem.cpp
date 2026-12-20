#include "terrain/TerrainSubsystem.hpp"

#include <algorithm>

#include <nlohmann/json.hpp>

#include <engine/render/MaterialLibrary.hpp>
#include <engine/render/StaticGeometry.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>

namespace eng {

NLOHMANN_JSON_SERIALIZE_ENUM(TerrainLayers::Ground, {{TerrainLayers::Ground::Grass, "grass"}, {TerrainLayers::Ground::Sand, "sand"}})

namespace {

using json = nlohmann::json;

template <class T> json writeFields(const T& v) {
    json j = json::object();
    visitFields(v, [&](const char* name, const auto& field) { j[name] = field; });
    return j;
}
template <class T> void readFields(const json& j, T& v) {
    if (!j.is_object()) return;
    visitFields(v, [&](const char* name, auto& field) { field = j.value(name, field); });
}

uint64_t tileKey(Terrain::TileKey t) { return static_cast<uint64_t>(static_cast<uint32_t>(t.x)) << 32 | static_cast<uint32_t>(t.z); }

} // namespace

TerrainSubsystem::~TerrainSubsystem() { stoppedSimulating(); }

Terrain& TerrainSubsystem::terrain() const {
    terrain_.configure(settings_, scene_.world().partition.cellSize);
    return terrain_;
}

void TerrainSubsystem::readSettings(const json& j) {
    settings_ = {};
    readFields(j, settings_);
    if (const auto it = j.find("generator"); it != j.end()) readFields(*it, settings_.generator);
    if (const auto it = j.find("layers"); it != j.end()) readFields(*it, settings_.layers);
}

void TerrainSubsystem::writeSettings(json& j) const {
    j = writeFields(settings_);
    j["generator"] = writeFields(settings_.generator);
    j["layers"] = writeFields(settings_.layers);
}

// ---- collision ---------------------------------------------------------------------------------

void TerrainSubsystem::stoppedSimulating() {
    for (auto& [key, b] : bodies_) scene_.physics().destroyBody(b.body);
    bodies_.clear();
}

void TerrainSubsystem::beforePhysicsStep(float) {
    Terrain& land = terrain();
    if (!land.enabled()) return stoppedSimulating();
    if (land.version() != bodiesVersion_) stoppedSimulating(), bodiesVersion_ = land.version();
    // Tiles under anything that moves (with a margin), kept a while after it leaves (no churn at the edge).
    const float margin = std::max(land.cellSize() * 0.15f, 16.0f);
    const uint64_t step = scene_.physicsSteps();
    auto& reg = scene_.registry();
    std::vector<Terrain::TileKey> want;
    for (auto [e, body, rb] : reg.view<const PhysicsBody, const RigidBody>().each()) {
        if (rb.type == BodyType::Static) continue;
        const Vector3 p = hierarchy::worldPose(reg, e).position;
        const Terrain::TileKey lo = land.tileAt(p.x - margin, p.z - margin), hi = land.tileAt(p.x + margin, p.z + margin);
        for (int z = lo.z; z <= hi.z; ++z)
            for (int x = lo.x; x <= hi.x; ++x)
                if (const Terrain::TileKey t{x, z}; land.contains(t)) {
                    if (auto it = bodies_.find(tileKey(t)); it != bodies_.end()) it->second.lastNeeded = step;
                    else if (std::ranges::find(want, t) == want.end()) want.push_back(t);
                }
    }
    land.generate(want); // the new tiles' samples, together on the workers
    for (const Terrain::TileKey t : want) {
        const Vector2 o = land.origin(t);
        const BodyId id = scene_.physics().createHeightField({o.x, 0.0f, o.y}, land.resolution() + 1, land.spacing(), land.heights(t).data(),
                                                             land.minHeight(), land.maxHeight(), 0xFFFFFFFFu);
        bodies_.emplace(tileKey(t), Body{id, step});
    }
    std::erase_if(bodies_, [&](auto& kv) {
        if (step - kv.second.lastNeeded < 240) return false; // ~4 s unused
        scene_.physics().destroyBody(kv.second.body);
        return true;
    });
}

// ---- rendering and GI ----------------------------------------------------------------------------

void TerrainSubsystem::collectDraws(Vector3 viewer, bool staticMeshes, std::vector<SubsystemDraw>& out) {
    Terrain& land = terrain();
    if (!staticMeshes || !land.enabled()) return;
    land.prepareView(viewer);
    chunks_.clear();
    land.draws(chunks_);
    for (const Terrain::ChunkDraw& c : chunks_) out.push_back({&land.renderer(), c.model, c.transform, c.center, c.extent, c.revision});
}

namespace {
/// What light bouncing off the terrain looks like: its material's GI colours if an instance sets
/// them, else an earthy average of its layers.
material::GISurface surfaceOf(const Terrain& land, MaterialLibrary& materials) {
    material::GISurface s = materials.giSurface(land.renderer().material);
    if (s == material::GISurface{}) s.albedo = {0.16f, 0.17f, 0.10f};
    s.tinted = false;
    return s;
}
} // namespace

void TerrainSubsystem::appendStaticGeometry(MaterialLibrary& materials, std::vector<StaticMesh>& out) const {
    const Terrain& land = terrain();
    if (!land.enabled()) return;
    StaticMesh m;
    m.surface = surfaceOf(land, materials);
    land.appendTriangles(m.vertices, m.indices);
    if (!m.indices.empty()) out.push_back(std::move(m));
}

uint64_t TerrainSubsystem::staticGeometryHash(MaterialLibrary& materials) const {
    const Terrain& land = terrain();
    if (!land.enabled()) return 0;
    const material::GISurface s = surfaceOf(land, materials);
    uint64_t h = land.version() * 0x100000001B3ull;
    for (const float c : s.albedo) h = (h ^ static_cast<uint64_t>(c * 65535.0f)) * 0x100000001B3ull;
    return h;
}

// ---- queries --------------------------------------------------------------------------------------

std::optional<float> TerrainSubsystem::groundHeight(float x, float z) const {
    const Terrain& land = terrain();
    return land.covers(x, z) ? std::optional<float>(land.height(x, z)) : std::nullopt;
}

std::optional<Vector3> TerrainSubsystem::raycastGround(Vector3 from, Vector3 direction, float maxDistance) const {
    return terrain().raycast(from, direction, maxDistance);
}

} // namespace eng
