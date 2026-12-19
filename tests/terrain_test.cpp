// Headless: terrain generation (determinism, seams, presets), its collision against Box3D, world
// settings round trips and the world partition.
#include <cmath>
#include <cstdio>
#include <random>
#include <set>

#include <engine/assets/AssetManager.hpp>
#include <engine/core/Jobs.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/scene/Terrain.hpp>
#include <engine/scene/WorldPartition.hpp>

using namespace eng;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) ++failures;
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
}

TerrainSettings small(std::string_view preset = "Mountains") {
    TerrainSettings s;
    s.enabled = true;
    s.tilesX = s.tilesZ = 3;
    s.resolution = 64;
    applyTerrainPreset(s, preset);
    return s;
}

void generation() {
    Terrain a, b;
    a.configure(small(), 128.0f);
    b.configure(small(), 128.0f);
    check(a.enabled() && a.tilesX() == 3 && a.resolution() == 64, "terrain follows its settings");
    bool same = true;
    for (int z = 0; z < 3; ++z)
        for (int x = 0; x < 3; ++x) same = same && a.heights({x, z}) == b.heights({x, z});
    check(same, "same settings, same heights");

    // On the workers: the same numbers as on one thread.
    Jobs jobs;
    jobs.start(2);
    Terrain::setDefaultJobs(&jobs);
    Terrain c;
    c.configure(small(), 128.0f);
    std::vector<Terrain::TileKey> all;
    for (int z = 0; z < 3; ++z)
        for (int x = 0; x < 3; ++x) all.push_back({x, z});
    c.generate(all);
    check(c.tilesInMemory() == 9, "generate() makes every tile asked for");
    same = true;
    for (const auto k : all) same = same && c.heights(k) == a.heights(k);
    check(same, "tiles made on the workers match");
    Terrain::setDefaultJobs(nullptr);
    jobs.stop();

    // Seams: a tile's last column is its neighbour's first.
    const int n = a.resolution() + 1;
    bool seams = true;
    for (int j = 0; j < n; ++j) {
        seams = seams && a.heights({0, 1})[static_cast<size_t>(j * n + n - 1)] == a.heights({1, 1})[static_cast<size_t>(j * n)];
        seams = seams && a.heights({1, 0})[static_cast<size_t>((n - 1) * n + j)] == a.heights({1, 1})[static_cast<size_t>(j)];
    }
    check(seams, "neighbouring tiles share their edge samples");

    // Queries: on samples they give the sample; everywhere they're inside the quantization range.
    const Vector2 o = a.origin({1, 1});
    const float sp = a.spacing();
    check(std::abs(a.height(o.x + 5 * sp, o.y + 7 * sp) - a.heights({1, 1})[static_cast<size_t>(7 * n + 5)]) < 1e-3f, "height() on a sample is the sample");
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> u(-190.0f, 190.0f);
    bool inside = true;
    for (int i = 0; i < 500; ++i) {
        const float h = a.height(u(rng), u(rng));
        inside = inside && std::isfinite(h) && h > a.minHeight() && h < a.maxHeight();
    }
    check(inside, "heights stay inside the collision range");

    // No cliffs out of nowhere: neighbouring samples never jump more than the steepest slope allows.
    bool smooth = true;
    for (const TerrainPreset& p : terrainPresets()) {
        if (p.generator.terraces > 0.0f) continue; // terraces are steps on purpose
        float worst = 0.0f;
        for (int i = 0; i < 4000; ++i) {
            const float x = u(rng) * 10.0f, z = u(rng) * 10.0f;
            worst = std::max(worst, std::abs(terrainHeight(p.generator, x + 0.25f, z, 2000.0f, 2000.0f) - terrainHeight(p.generator, x, z, 2000.0f, 2000.0f)));
        }
        if (worst > 2.0f) std::printf("    %s: %.2f m between samples 25 cm apart\n", p.name.data(), static_cast<double>(worst));
        smooth = smooth && worst <= 2.0f;
    }
    check(smooth, "the generator is continuous (no seams of its own)");
    check(a.height(10000.0f, 0.0f) == 0.0f && !a.covers(10000.0f, 0.0f), "off the terrain: nothing");
    const auto down = a.raycast({30.0f, a.maxHeight() + 5.0f, -40.0f}, {0, -1, 0});
    const auto slant = a.raycast({-120.0f, a.height(-120.0f, -120.0f) + 60.0f, -120.0f}, {1.0f, -0.5f, 1.0f});
    check(down && std::abs(down->y - a.height(30.0f, -40.0f)) < 0.01f && slant && std::abs(slant->y - a.height(slant->x, slant->z)) < 0.05f,
          "raycast() lands on the ground");
    check(!a.raycast({0.0f, a.maxHeight() + 5.0f, 0.0f}, {0, 1, 0}), "raycast() up misses");

    // Changing the shape moves the version on and drops the old tiles; the same settings don't.
    const uint64_t v = a.version();
    a.configure(small(), 128.0f);
    check(a.version() == v, "configure() with the same settings keeps everything");
    TerrainSettings other = small();
    other.generator.seed = 99;
    a.configure(other, 128.0f);
    check(a.version() != v && a.tilesInMemory() == 0, "a new seed is a new terrain");
    a.evict(0.0f);

    std::vector<Vector3> verts;
    std::vector<uint32_t> idx;
    a.appendTriangles(verts, idx, 2000);
    check(!idx.empty() && idx.size() / 3 <= 2000 && idx.size() % 3 == 0, "GI triangles stay within their budget");
}

void presets() {
    std::set<std::string> names;
    std::vector<float> spreads;
    bool ok = true;
    for (const TerrainPreset& p : terrainPresets()) {
        names.emplace(p.name);
        Terrain t;
        TerrainSettings s = small(p.name);
        s.generator.seed = 3;
        t.configure(s, 256.0f);
        float lo = 1e30f, hi = -1e30f;
        for (const float h : t.heights({1, 1})) {
            ok = ok && std::isfinite(h) && h >= t.minHeight() && h <= t.maxHeight();
            lo = std::min(lo, h), hi = std::max(hi, h);
        }
        spreads.push_back(hi - lo);
    }
    check(names.size() >= 8 && names.contains("Mountains") && names.contains("Canyons"), "the presets are there");
    check(ok, "every preset's heights are finite and inside its range");
    check(*std::ranges::max_element(spreads) > 4.0f * *std::ranges::min_element(spreads), "presets differ (flat plains .. tall mountains)");
    TerrainGenerator g;
    g.seed = 1234;
    check(applyTerrainPreset(g, "Canyons") && g.seed == 1234 && g.preset == "Canyons" && g.valleys > 0.0f, "a preset keeps the seed");
    check(!applyTerrainPreset(g, "Nope"), "unknown presets are refused");
}

/// What you see is what you stand on: Box3D's heightfield answers like height().
void collision() {
    Terrain t;
    t.configure(small(), 128.0f);
    PhysicsWorld world;
    const Terrain::TileKey k{1, 1};
    const Vector2 o = t.origin(k);
    const BodyId body = world.createHeightField({o.x, 0.0f, o.y}, t.resolution() + 1, t.spacing(), t.heights(k).data(), t.minHeight(),
                                                t.maxHeight(), 0xFFFFFFFFu);
    check(body != 0 && world.bodyCount() == 1, "a heightfield body");
    std::mt19937 rng(3);
    std::uniform_real_distribution<float> u(0.5f, 127.5f);
    const float tolerance = (t.maxHeight() - t.minHeight()) / 65535.0f * 2.0f + 1e-3f;
    float worst = 0.0f;
    int hits = 0;
    for (int i = 0; i < 400; ++i) {
        const float x = o.x + u(rng), z = o.y + u(rng);
        if (const auto hit = world.raycast({x, t.maxHeight() + 10.0f, z}, {0.0f, t.minHeight() - t.maxHeight() - 20.0f, 0.0f})) {
            ++hits;
            worst = std::max(worst, std::abs(hit->point.y - t.height(x, z)));
        }
    }
    std::printf("    worst difference %.4f m (tolerance %.4f)\n", static_cast<double>(worst), static_cast<double>(tolerance));
    check(hits == 400 && worst <= tolerance, "rays hit the ground where height() says it is");
    world.destroyBody(body);
    check(world.bodyCount() == 0, "heightfield bodies go");
}

void sceneUse() {
    AssetManager assets{{}};
    Scene scene(assets);
    scene.world().terrain = small("Hills");
    scene.world().partition.cellSize = 128.0f;
    scene.world().terrain.generator.seed = 42;

    const std::string text = scene_io::toJson(scene);
    Scene back(assets);
    scene_io::fromJson(back, text);
    const TerrainSettings& t = back.world().terrain;
    check(t.enabled && t.tilesX == 3 && t.resolution == 64 && t.generator.seed == 42 && t.generator.preset == "Hills" &&
              back.world().partition.cellSize == 128.0f,
          "terrain and partition settings round trip");
    check(scene_io::toJson(back) == text, "...exactly");

    // A ball dropped on it comes to rest on the ground; collision only exists while simulating.
    const entt::entity ball = scene.create("Ball");
    scene.registry().get<TransformComponent>(ball).position = {10.0f, scene.terrain().height(10.0f, 20.0f) + 5.0f, 20.0f};
    scene.registry().emplace<RigidBody>(ball, RigidBody{BodyType::Dynamic});
    auto& col = scene.registry().emplace<Collider>(ball);
    col.shape = ColliderShape::Sphere;
    col.radius = 0.5f;
    scene.setSimulating(true);
    for (int i = 0; i < 240; ++i) scene.fixedUpdate(1.0f / 60.0f);
    const Vector3 p = scene.registry().get<TransformComponent>(ball).position;
    const float ground = scene.terrain().height(p.x, p.z);
    std::printf("    ball at %.2f, ground %.2f\n", static_cast<double>(p.y), static_cast<double>(ground));
    check(scene.terrainColliders() >= 1 && p.y > ground && p.y < ground + 1.5f, "a ball lands on the terrain");
    scene.setSimulating(false);
    check(scene.terrainColliders() == 0 && scene.physics().bodyCount() == 0, "stopping removes terrain collision");
}

void partition() {
    AssetManager assets{{}};
    Scene scene(assets);
    PartitionSettings& p = scene.world().partition;
    p.enabled = true, p.cellSize = 100.0f, p.loadRange = 150.0f, p.unloadMargin = 50.0f;
    auto& reg = scene.registry();
    const auto make = [&](const char* name, Vector3 at, bool mesh) {
        const entt::entity e = scene.create(name);
        reg.get<TransformComponent>(e).position = at;
        if (mesh) reg.emplace<RigidBody>(e, RigidBody{BodyType::Static}); // streams like a mesh (meshes need a window to load)
        return e;
    };
    const entt::entity rock = make("Rock", {550, 0, 20}, true);
    const entt::entity moss = make("Moss", {0, 1, 0}, true);
    reg.emplace<Parent>(moss, rock);
    const EntityId rockId = scene.idOf(rock), mossId = scene.idOf(moss);
    const entt::entity manager = make("Manager", {560, 0, 0}, false);
    reg.emplace<Script>(manager);
    const entt::entity boss = make("Boss", {570, 0, 0}, true);
    reg.emplace<Streaming>(boss);
    const entt::entity near = make("Near", {20, 0, 20}, true);
    check(WorldPartition::streams(reg, rock) && !WorldPartition::streams(reg, moss) && !WorldPartition::streams(reg, manager) &&
              !WorldPartition::streams(reg, boss),
          "partition: what streams (top-level meshes; not children, logic, always loaded)");

    WorldPartition wp(scene);
    wp.start();
    const Vector3 home[] = {{0, 0, 0}};
    wp.update(home, 0.0f, true);
    check(!reg.valid(rock) && !reg.valid(moss) && reg.valid(manager) && reg.valid(boss) && reg.valid(near), "partition: far cells are put away");
    check(wp.storedEntities() == 2 && wp.unloadedCells().size() == 1 && wp.unloadedCells()[0] == WorldPartition::Cell{5, 0}, "...into their cell");
    check(scene.find(rockId) == entt::null, "...and can't be found meanwhile");

    const Vector3 edge[] = {{480, 0, 0}}; // 20 m from the rock's cell; 380 m from Near's
    wp.update(edge, 0.0f, true);
    const entt::entity back = scene.find(rockId);
    check(back != entt::null && scene.find(mossId) != entt::null && wp.storedEntities() == 1, "partition: back when someone nears, with the same ids");
    check(back != entt::null && reg.get<TransformComponent>(back).position.x == 550.0f &&
              hierarchy::parentOf(reg, scene.find(mossId)) == back,
          "...where they were, children attached");
    check(!reg.valid(near), "...while the cell left behind goes");

    // Hysteresis: between the load and keep ranges nothing changes.
    const Vector3 between[] = {{330, 0, 0}}; // 170 m from the rock's cell: past load (150), inside keep (200)
    wp.update(between, 0.0f, true);
    check(scene.find(rockId) != entt::null, "partition: inside the margin it stays");
    wp.update(home, 0.0f, true);
    check(scene.find(rockId) == entt::null, "partition: ...past it, it goes");
    wp.stop();
    check(scene.find(rockId) != entt::null && scene.find(mossId) != entt::null && !wp.active(), "partition: stop brings everything back");

    p.enabled = false;
    wp.start();
    wp.update(home, 0.0f, true);
    check(scene.find(rockId) != entt::null, "partition: off, nothing streams");
}

} // namespace

int main() {
    generation();
    presets();
    collision();
    sceneUse();
    partition();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
