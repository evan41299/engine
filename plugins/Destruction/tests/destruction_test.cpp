// Headless: fracturing (closed pieces that add up to the whole, bonds, the patterns), breaking (strength, how far
// it spreads, chunks, anchors) and Destructibles in a simulated Scene (hits break them, debris stays or fades).
#include <algorithm>
#include <vector>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <ranges>
#include <set>

#include <engine/assets/AssetManager.hpp>
#include <engine/audio/AudioEngine.hpp>
#include <engine/game/GameSession.hpp>
#include <engine/core/Input.hpp>
#include <engine/script/ScriptSystem.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/project/Project.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/scene/Cloud.hpp>
#include <engine/scene/Effect.hpp>
#include <fstream>
#include <engine/scene/Hierarchy.hpp>

#include <destruction/Destruction.hpp>

#include <raymath.h>

using namespace eng;

namespace {

int failures = 0;

/// The settings the older tests count pieces with: nothing pulverized, no body limit, no wrangler (timing-dependent).
DebrisSettings exact() {
    DebrisSettings s;
    s.pulverize = 0.0f, s.maxBodies = 0, s.physicsBudget = 0.0f;
    return s;
}
DebrisSettings debris(DebrisSettings::Keep keep, float lifetime, float fadeTime, int maxPieces) {
    DebrisSettings s = exact();
    s.keep = keep, s.lifetime = lifetime, s.fadeTime = fadeTime, s.maxPieces = maxPieces;
    return s;
}
void check(bool ok, const char* what) {
    if (!ok) ++failures;
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
}

/// A box as modelling tools export it: 24 vertices (split normals), 12 triangles.
fracture::MeshData box(Vector3 half, Vector3 at = {}) {
    fracture::MeshData m;
    const Vector3 n[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const Vector3 f : n) {
        const Vector3 u = std::fabs(f.y) > 0.5f ? Vector3{1, 0, 0} : Vector3{0, 1, 0};
        const Vector3 v = Vector3CrossProduct(f, u);
        const auto base = static_cast<uint32_t>(m.vertices.size());
        for (const auto& [a, b] : {std::pair{-1.f, -1.f}, {1.f, -1.f}, {1.f, 1.f}, {-1.f, 1.f}}) {
            const Vector3 p = Vector3Add(f, Vector3Add(Vector3Scale(u, a), Vector3Scale(v, b)));
            m.vertices.push_back({Vector3Add(at, Vector3Multiply(p, half)), f, {(a + 1) / 2, (b + 1) / 2}, false});
        }
        // u x v = f: counter-clockwise seen from outside when going a, b around (-1,-1) (1,-1) (1,1) (-1,1)
        m.indices.insert(m.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    return m;
}

float volumeOf(const fracture::MeshData& m) {
    float v = 0.0f;
    for (size_t t = 0; t + 2 < m.indices.size(); t += 3)
        v += Vector3DotProduct(m.vertices[m.indices[t]].p, Vector3CrossProduct(m.vertices[m.indices[t + 1]].p, m.vertices[m.indices[t + 2]].p)) / 6.0f;
    return v;
}

/// Every edge (by position) used exactly twice, in opposite directions: closed and consistently wound.
bool watertight(const fracture::MeshData& m) {
    const auto key = [](Vector3 p) { return std::tuple{std::lround(p.x * 1e4), std::lround(p.y * 1e4), std::lround(p.z * 1e4)}; };
    std::map<std::pair<decltype(key({})), decltype(key({}))>, int> edges;
    for (size_t t = 0; t + 2 < m.indices.size(); t += 3)
        for (int k = 0; k < 3; ++k) {
            const auto a = key(m.vertices[m.indices[t + k]].p), b = key(m.vertices[m.indices[t + (k + 1) % 3]].p);
            if (a == b) continue; // a sliver's collapsed edge
            edges[{a, b}] += 1;
        }
    for (const auto& [e, n] : edges) {
        const auto it = edges.find({e.second, e.first});
        if (it == edges.end() || it->second != n) return false;
    }
    return true;
}

bool connected(const fracture::Result& r) {
    if (r.pieces.empty()) return false;
    std::vector<std::vector<int>> adj(r.pieces.size());
    for (const auto& b : r.bonds) adj[b.a].push_back(b.b), adj[b.b].push_back(b.a);
    std::vector<bool> seen(r.pieces.size());
    std::vector<int> stack{0};
    seen[0] = true;
    size_t n = 1;
    while (!stack.empty()) {
        const int p = stack.back();
        stack.pop_back();
        for (const int q : adj[static_cast<size_t>(p)])
            if (!seen[static_cast<size_t>(q)]) seen[static_cast<size_t>(q)] = true, ++n, stack.push_back(q);
    }
    return n == r.pieces.size();
}

void fracturing() {
    const fracture::MeshData crate = box({0.5f, 0.5f, 0.5f});
    fracture::Settings s;
    s.pieces = 20, s.seed = 7;
    const auto t0 = std::chrono::steady_clock::now();
    const fracture::Result r = fracture::fracture(crate, s);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    float sum = 0.0f;
    bool closed = true, positive = true;
    for (const auto& p : r.pieces) sum += volumeOf(p.mesh), closed &= watertight(p.mesh), positive &= volumeOf(p.mesh) > 0.0f;
    std::printf("     a 1 m crate in %zu pieces, %zu bonds (%.1f ms): volume %.4f\n", r.pieces.size(), r.bonds.size(), ms, sum);
    check(r.pieces.size() >= 16 && r.pieces.size() <= 20, "about as many pieces as asked for");
    check(closed && positive, "every piece is closed (its cut faces capped) and faces outward");
    check(std::fabs(sum - 1.0f) < 0.002f, "the pieces add up to the whole");
    check(connected(r) && r.bonds.size() >= r.pieces.size() - 1, "neighbours are bonded: the pieces hold together as one");
    const fracture::Result again = fracture::fracture(crate, s);
    bool same = again.pieces.size() == r.pieces.size();
    for (size_t i = 0; same && i < r.pieces.size(); ++i) same = Vector3Equals(again.pieces[i].center, r.pieces[i].center);
    check(same, "the same settings give the same pieces");
    s.seed = 8;
    check(!Vector3Equals(fracture::fracture(crate, s).pieces[0].center, r.pieces[0].center), "another seed, other pieces");
    bool inside = false;
    for (const auto& p : r.pieces)
        for (const auto& v : p.mesh.vertices) inside |= v.inside;
    check(inside, "cut faces are marked (the inside colour)");

    // Concave: an L of two boxes sharing a face (cuts through the corner make two outlines on one plane).
    fracture::MeshData ell = box({1.0f, 0.25f, 0.25f}, {0.0f, 0.0f, 0.0f});
    const fracture::MeshData leg = box({0.25f, 0.5f, 0.25f}, {-0.75f, 0.75f, 0.0f});
    const auto base = static_cast<uint32_t>(ell.vertices.size());
    ell.vertices.insert(ell.vertices.end(), leg.vertices.begin(), leg.vertices.end());
    for (const uint32_t i : leg.indices) ell.indices.push_back(base + i);
    const float whole = volumeOf(ell);
    s.pieces = 12, s.seed = 3;
    float lsum = 0.0f;
    for (const auto& p : fracture::fracture(ell, s).pieces) lsum += volumeOf(p.mesh);
    std::printf("     an L-shape: %.4f of %.4f\n", lsum, whole);
    check(std::fabs(lsum - whole) < whole * 0.01f, "a concave mesh's pieces add up to it too");

    // Splinters: long along the grain. Bricks: rows of boxes. Radial: small near the impact.
    const fracture::MeshData plank = box({1.0f, 0.1f, 0.25f});
    s.pattern = fracture::Pattern::Splinters, s.pieces = 12, s.grain = 5.0f;
    float ratio = 0.0f;
    const auto sp = fracture::fracture(plank, s);
    for (const auto& p : sp.pieces) ratio += (p.max.x - p.min.x) / std::max(p.max.z - p.min.z, 1e-3f);
    ratio /= static_cast<float>(sp.pieces.size());
    s.pattern = fracture::Pattern::Uniform;
    float plain = 0.0f;
    const auto un = fracture::fracture(plank, s);
    for (const auto& p : un.pieces) plain += (p.max.x - p.min.x) / std::max(p.max.z - p.min.z, 1e-3f);
    plain /= static_cast<float>(un.pieces.size());
    std::printf("     splinters %.2f long:wide, uniform %.2f\n", ratio, plain);
    check(ratio > plain * 1.4f, "Splinters run along the grain (the longest axis)");

    const fracture::MeshData wall = box({2.0f, 1.0f, 0.1f}, {0, 1, 0});
    s.pattern = fracture::Pattern::Bricks, s.pieces = 24, s.grain = 2.0f;
    const auto br = fracture::fracture(wall, s);
    float bsum = 0.0f;
    bool boxy = true;
    for (const auto& p : br.pieces) bsum += volumeOf(p.mesh), boxy &= std::fabs(volumeOf(p.mesh) - (p.max.x - p.min.x) * (p.max.y - p.min.y) * (p.max.z - p.min.z)) < 1e-4f;
    int bottom = 0;
    for (const auto& p : br.pieces) bottom += p.base;
    std::printf("     bricks: %zu, %d on the bottom row\n", br.pieces.size(), bottom);
    check(br.pieces.size() >= 18 && boxy && std::fabs(bsum - 1.6f) < 0.002f && connected(br), "Bricks are boxes in rows, bonded, the whole wall");
    check(bottom >= 3 && bottom < static_cast<int>(br.pieces.size()) / 2, "the bottom row is marked as the base (anchors)");

    const fracture::MeshData pane = box({1.0f, 1.0f, 0.02f});
    s.pattern = fracture::Pattern::Radial, s.pieces = 30, s.origin = {0.3f, 0.2f, 0.0f};
    const auto gl = fracture::fracture(pane, s);
    float nearV = 0, farV = 0;
    int nearN = 0, farN = 0;
    for (const auto& p : gl.pieces) {
        const bool close = Vector3Distance(p.center, s.origin) < 0.5f;
        (close ? nearV : farV) += p.volume, ++(close ? nearN : farN);
    }
    std::printf("     glass: %zu shards, %.4f near vs %.4f far on average\n", gl.pieces.size(), nearV / std::max(nearN, 1), farV / std::max(farN, 1));
    check(nearN > 0 && farN > 0 && nearV / static_cast<float>(nearN) < farV / static_cast<float>(farN), "Radial shards are smaller near the impact");
}

void breaking(FractureLibrary& lib) {
    FractureAsset asset;
    asset.settings.pieces = 24, asset.settings.seed = 5;
    const auto f = lib.buildFrom("test-crate", asset, box({0.5f, 0.5f, 0.5f}));
    check(f && f->count() > 16 && f->models.size() == f->count(), "the library makes the pieces and a model each");
    std::vector<uint16_t> all(f->count());
    for (size_t i = 0; i < all.size(); ++i) all[i] = static_cast<uint16_t>(i);
    check(destruction::breakApart(*f, all, {0.5f, 0, 0}, 100.0f, 150.0f, 0.3f, false).empty(), "softer than its strength: nothing");
    const auto light = destruction::breakApart(*f, all, {0.5f, 0, 0}, 160.0f, 150.0f, 0.3f, false);
    const auto hard = destruction::breakApart(*f, all, {0.5f, 0, 0}, 5000.0f, 150.0f, 0.3f, false);
    const auto looseOf = [](const auto& groups) {
        size_t n = 0, pieces = 0;
        for (const auto& g : groups) n += g.loose, pieces += g.pieces.size();
        return std::pair{n, pieces};
    };
    const auto [l1, p1] = looseOf(light);
    const auto [l2, p2] = looseOf(hard);
    std::printf("     just past strength: %zu loose of %zu groups; much harder: %zu loose of %zu\n", l1, light.size(), l2, hard.size());
    check(l1 >= 1 && l1 < f->count() / 2 && p1 == f->count(), "just past its strength, a few pieces near the hit come off; the rest holds");
    check(l2 > l1 && p2 == f->count(), "harder, more of it comes apart");
    bool local = true;
    for (const auto& g : light)
        if (g.loose) local &= f->geometry.pieces[g.pieces[0]].center.x > -0.1f;
    check(local, "it breaks where it was hit (the far side stays)");
    bool glued = true;
    for (const auto& g : light)
        if (!g.loose && g.pieces.size() > 1) {
            std::set<uint16_t> in(g.pieces.begin(), g.pieces.end());
            for (const uint16_t p : g.pieces) {
                bool touches = false;
                for (const uint16_t n : f->touching[p]) touches |= in.contains(n);
                glued &= touches;
            }
        }
    check(glued, "what stays together is glued (each chunk's pieces are bonded)");

    FractureAsset brick;
    brick.applyPreset("Brick");
    const auto w = lib.buildFrom("test-wall", brick, box({2.0f, 1.0f, 0.1f}, {0, 1, 0}));
    std::vector<uint16_t> wall(w->count());
    for (size_t i = 0; i < wall.size(); ++i) wall[i] = static_cast<uint16_t>(i);
    const auto hit = destruction::breakApart(*w, wall, {0.0f, 1.2f, 0.1f}, 2000.0f, 300.0f, 0.2f, true);
    size_t anchored = 0;
    for (const auto& g : hit) anchored += g.anchored;
    check(anchored >= 1, "a wall hit in the middle keeps what still stands on the ground anchored");
}

struct World {
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "eng_destruction";
    AssetManager assets{(std::filesystem::remove_all(dir), std::filesystem::create_directories(dir / "assets"), dir / "assets")};
    Scene scene{assets};
    DestructionSubsystem* sub = nullptr;
    World() {
        auto& reg = scene.registry();
        const entt::entity floor = scene.create("Floor");
        reg.get<TransformComponent>(floor).position = {0, -0.5f, 0};
        reg.emplace<Collider>(floor).halfExtents = {30, 0.5f, 30};
        reg.emplace<RigidBody>(floor).type = BodyType::Static;
        scene.setSimulating(true);
        sub = scene.subsystem<DestructionSubsystem>();
        sub->setDebris(exact());
    }
    entt::entity body(const char* name, Vector3 at, ColliderShape shape, Vector3 half, BodyType type, float density) {
        auto& reg = scene.registry();
        const entt::entity e = scene.create(name);
        reg.get<TransformComponent>(e).position = at;
        auto& c = reg.emplace<Collider>(e);
        c.shape = shape, c.halfExtents = half, c.radius = half.x;
        auto& rb = reg.emplace<RigidBody>(e);
        rb.type = type, rb.density = density;
        return e;
    }
    void steps(int n) {
        for (int i = 0; i < n; ++i) scene.fixedUpdate(1.0f / 60.0f);
    }
};

void inScene() {
    {
        World w;
        check(w.sub != nullptr, "every Scene gets the destruction subsystem");
        FractureAsset asset;
        asset.settings.pieces = 16;
        (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
        auto& reg = w.scene.registry();
        const entt::entity crate = w.body("Crate", {0, 0.5f, 0}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 100.0f);
        reg.emplace<MeshRenderer>(crate);
        reg.emplace<Destructible>(crate, Destructible{.asset = "crate", .strength = 200.0f, .spread = 0.35f, .anchor = Destructible::Anchor::None, .effect = ""});
        w.steps(30);
        check(reg.valid(crate) && w.sub->breaks() == 0, "resting on the floor, a Destructible is just itself");
        const entt::entity soft = w.body("Pebble", {-2, 0.5f, 0}, ColliderShape::Sphere, {0.1f, 0.1f, 0.1f}, BodyType::Dynamic, 500.0f);
        w.steps(1);
        w.scene.physics().setVelocity(reg.get<PhysicsBody>(soft).id, {3, 0, 0});
        w.steps(60);
        check(reg.valid(crate) && w.sub->breaks() == 0, "a pebble bumping it doesn't break it");
        const entt::entity ball = w.body("Ball", {-3, 0.5f, 0}, ColliderShape::Sphere, {0.15f, 0.15f, 0.15f}, BodyType::Dynamic, 2000.0f);
        w.steps(1);
        w.scene.physics().setVelocity(reg.get<PhysicsBody>(ball).id, {20, 0, 0});
        w.steps(20);
        size_t pieces = 0, moving = 0;
        for (auto [e, c, b] : reg.view<const DebrisChunk, const PhysicsBody>().each()) {
            pieces += c.pieces.size();
            moving += Vector3Length(Vector3{w.scene.physics().velocity(b.id).x, w.scene.physics().velocity(b.id).y, w.scene.physics().velocity(b.id).z}) > 0.5f;
        }
        std::printf("     a 28 kg ball at 20 m/s: %zu chunks of %zu pieces, %zu moving\n", w.sub->chunks(), pieces, moving);
        check(reg.all_of<Broken, Inactive>(crate) && !reg.all_of<PhysicsBody>(crate) && w.sub->breaks() >= 1 && pieces == 16 && moving > 0, "a hard hit swaps it for its pieces, which fly");
        std::printf("     the ball goes on at %.1f m/s\n", w.scene.physics().velocity(reg.get<PhysicsBody>(ball).id).x);
        check(reg.valid(ball) && w.scene.physics().velocity(reg.get<PhysicsBody>(ball).id).x > 2.0f, "the ball carries on through");
        std::vector<SubsystemDraw> draws;
        w.sub->collectDraws({}, draws);
        const auto shown = draws.size() == 1 ? std::ranges::count_if(draws[0].pieces, [](const Matrix& m) { return m.m15 != 0.0f; }) : 0;
        check(w.sub->wrecks() == 1 && draws.size() == 1 && draws[0].pieces.size() == 16 && shown == 16 &&
                  w.assets.key(draws[0].renderer->model) == "builtin:fracture/crate/all" && draws[0].renderer->material == reg.get<MeshRenderer>(crate).material,
              "its pieces are one draw (a matrix each), with the whole's look");
        const std::string saved = scene_io::toJson(w.scene);
        check(saved.find("builtin:fracture") == std::string::npos && saved.find("\"Debris\"") == std::string::npos && saved.find("\"Crate\"") != std::string::npos,
              "saving mid-game writes the crate whole, none of its pieces");
        w.sub->setDebris(debris(DebrisSettings::Keep::Fade, 0.5f, 0.25f, 400));
        w.steps(40);
        size_t chunked = 0, sinking = 0;
        for (auto [e, c] : reg.view<const DebrisChunk>().each()) chunked += !c.anchored && c.pieces.size() > 1, sinking += c.sink > 0.0f;
        std::printf("     0.65 s on (lifetime 0.5 s): %zu chunks left whole, %zu pieces sinking, %zu dust clouds\n", chunked, sinking, w.scene.clouds().size());
        check(chunked == 0 && !w.scene.clouds().empty(), "Fade: past its lifetime a chunk crumbles into its pieces, in dust (not shrinking)");
        w.steps(150);
        check(w.sub->chunks() == 0, "...then big pieces sink into the ground and small ones shrink away");
        w.steps(1);
        w.scene.physics().setVelocity(reg.get<PhysicsBody>(ball).id, {0, 0, 0});
        w.scene.setSimulating(false);
        check(!reg.all_of<Inactive>(crate) && !reg.all_of<Broken>(crate) && reg.view<Transient>().empty(), "Stop: the crate is whole again");
        w.scene.setSimulating(true);
        w.steps(2);
        check(reg.all_of<PhysicsBody>(crate), "...with its body back next time");
    }
    {
        World w;
        FractureAsset asset;
        asset.settings.pieces = 12;
        (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
        auto& reg = w.scene.registry();
        const entt::entity crate = w.body("Crate", {2, 0.5f, 0}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 100.0f);
        reg.emplace<MeshRenderer>(crate);
        reg.emplace<Destructible>(crate, Destructible{.asset = "crate", .strength = 300.0f, .spread = 0.35f, .anchor = Destructible::Anchor::None, .effect = ""});
        const entt::entity box2 = w.body("Box", {-2, 0.5f, 0}, ColliderShape::Box, {0.3f, 0.3f, 0.3f}, BodyType::Dynamic, 100.0f);
        const entt::entity far = w.body("FarBox", {-12, 0.5f, 0}, ColliderShape::Box, {0.3f, 0.3f, 0.3f}, BodyType::Dynamic, 100.0f);
        w.steps(10);
        const int pushed = w.scene.explode({0, 0.4f, 0}, 4.0f, 6000.0f);
        w.steps(10);
        const Vec3f v = w.scene.physics().velocity(reg.get<PhysicsBody>(box2).id), vf = w.scene.physics().velocity(reg.get<PhysicsBody>(far).id);
        std::printf("     a blast: %d pushed, the box flies at %.1f m/s (%.1f up)\n", pushed, -v.x, v.y);
        check(reg.all_of<Broken>(crate) && w.sub->chunks() > 1, "a blast breaks what's breakable near it");
        check(pushed > 2 && v.x < -1.0f && v.y > 0.0f && std::fabs(vf.x) < 0.01f, "...and throws what's near away from it (not what's out of reach)");
    }
    {
        World w;
        w.sub->setDebris(debris(DebrisSettings::Keep::Stay, 0.1f, 0.1f, 0));
        FractureAsset brick;
        brick.applyPreset("Brick");
        (void)w.sub->library().buildFrom("wall", brick, box({2.0f, 1.0f, 0.1f}, {0, 1, 0}));
        auto& reg = w.scene.registry();
        // The mesh's centre is 1 m up: the entity sits there, its pivot too, its collider around it.
        const entt::entity wall = w.body("Wall", {0, 1.0f, 0}, ColliderShape::Box, {2.0f, 1.0f, 0.1f}, BodyType::Static, 1000.0f);
        reg.emplace<MeshRenderer>(wall).pivot = {0, 1.0f, 0};
        reg.emplace<Destructible>(wall, Destructible{.asset = "wall", .strength = 300.0f, .spread = 0.15f, .anchor = Destructible::Anchor::Ground, .effect = ""});
        const entt::entity rock = w.body("Rock", {0, 1.2f, -3}, ColliderShape::Sphere, {0.2f, 0.2f, 0.2f}, BodyType::Dynamic, 600.0f);
        w.steps(1);
        w.scene.physics().setVelocity(reg.get<PhysicsBody>(rock).id, {0, 0, 15});
        w.steps(30);
        size_t anchored = 0, loose = 0;
        for (auto [e, c] : reg.view<const DebrisChunk>().each()) (c.anchored ? anchored : loose) += c.pieces.size();
        std::printf("     a rock through a brick wall: %zu pieces still standing, %zu knocked down\n", anchored, loose);
        check(reg.all_of<Broken>(wall) && anchored > 0 && loose > 0, "a wall breaks where it's hit; what stands on the ground stays");
        w.steps(60);
        check(w.sub->loosePieces() == loose, "Stay: the debris stays");
        // Hit what's left again: it breaks further.
        entt::entity standing = entt::null;
        for (auto [e, c] : reg.view<const DebrisChunk>().each())
            if (c.anchored && c.pieces.size() > 2) standing = e;
        if (standing != entt::null) {
            const auto before = w.sub->breaks();
            check(w.sub->damage(standing, {1.5f, 1.5f, 0}, 5000.0f) && w.sub->breaks() == before + 1, "what's left breaks again (damage(): explosions, scripts)");
        }
    }
}

/// Destructibles spawned during Play aren't kept when they break (only the level's own come back at Stop).
void giSettings() {
    DebrisSettings s;
    check(DebrisSettings::fromJson("{}").gi == DebrisSettings::GI::Standing, "GI keeps what stands of broken things by default");
    s.gi = DebrisSettings::GI::Rubble, s.giRubbleSize = 2.5f;
    const DebrisSettings back = DebrisSettings::fromJson(s.toJson());
    check(back.gi == s.gi && back.giRubbleSize == s.giRubbleSize, "the GI settings are saved");
}

void spawned() {
    World w;
    FractureAsset asset;
    asset.settings.pieces = 8;
    (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
    auto& reg = w.scene.registry();
    const auto crate = [&](Vector3 at) {
        const entt::entity e = w.body("Crate", at, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 100.0f);
        reg.emplace<MeshRenderer>(e);
        reg.emplace<Destructible>(e, Destructible{.asset = "crate", .strength = 100.0f, .spread = 0.35f, .anchor = Destructible::Anchor::None, .effect = ""});
        return e;
    };
    const entt::entity level = crate({-3, 0.5f, 0});
    w.steps(2);
    std::vector<entt::entity> spawnedCrates;
    for (int i = 0; i < 50; ++i) { // a spawner's worth
        const entt::entity e = crate({3, 0.5f, 0});
        w.steps(1);
        (void)w.sub->damage(e, {3, 0.5f, 0}, 5000.0f);
        spawnedCrates.push_back(e);
    }
    (void)w.sub->damage(level, {-3, 0.5f, 0}, 5000.0f);
    w.steps(30); // breaks over the frame budget wait for the next steps (slow CI machines)
    const auto kept = std::ranges::count_if(spawnedCrates, [&](entt::entity e) { return reg.valid(e); });
    check(kept == 0 && reg.all_of<Broken>(level), "spawned Destructibles are removed when they break; the level's own are kept for Stop");
    w.scene.setSimulating(false);
    check(reg.valid(level) && !reg.all_of<Inactive>(level), "...and Stop brings the level's crate back");
}

/// A turned, stretched Destructible breaks into pieces right where it was (not turned again, not stretched another way).
void turned() {
    World w;
    FractureAsset asset;
    asset.settings.pieces = 10;
    asset.scale = {2.0f, 1.0f, 0.5f};
    (void)w.sub->library().buildFrom("plank", asset, box({0.5f, 0.5f, 0.5f}));
    auto& reg = w.scene.registry();
    const entt::entity e = w.body("Plank", {0, 2.0f, 0}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Static, 500.0f);
    auto& t = reg.get<TransformComponent>(e);
    t.scale = {2.0f, 1.0f, 0.5f};
    t.rotation = QuaternionFromAxisAngle({0, 1, 0}, 90.0f * DEG2RAD); // its 2 m side along z
    reg.emplace<MeshRenderer>(e);
    reg.emplace<Destructible>(e, Destructible{.asset = "plank", .strength = 100.0f, .spread = 0.01f, .anchor = Destructible::Anchor::None, .effect = ""});
    w.steps(2);
    (void)w.sub->damage(e, {0, 2.0f, 0.9f}, 101.0f); // just enough: one piece off, the rest one chunk
    // Where the pieces' corners are now, in the world (before anything moves).
    Vector3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    for (auto [c, chunk] : reg.view<const DebrisChunk>().each()) {
        const Matrix m = hierarchy::worldMatrix(reg, c);
        for (const uint16_t i : chunk.pieces)
            for (const Vector3 p : chunk.fracture->geometry.pieces[i].hull) {
                const Vector3 wp = reg.all_of<DebrisBit>(c) ? Vector3Transform(Vector3Subtract(p, chunk.fracture->geometry.pieces[i].center), m) : Vector3Transform(p, m);
                lo = Vector3Min(lo, wp), hi = Vector3Max(hi, wp);
            }
    }
    std::printf("     turned plank's pieces span x %.2f..%.2f  y %.2f..%.2f  z %.2f..%.2f (was x -0.25..0.25, y 1.5..2.5, z -1..1)\n", lo.x, hi.x, lo.y, hi.y, lo.z, hi.z);
    check(std::fabs(lo.x + 0.25f) < 0.05f && std::fabs(hi.x - 0.25f) < 0.05f && std::fabs(lo.z + 1.0f) < 0.05f && std::fabs(hi.z - 1.0f) < 0.05f,
          "a turned, stretched Destructible's pieces sit exactly where it was");
}

/// Cloud effects: saved and read back, played from a script (world.effect), and Kick / Bounce / Settle tune the throw.
void cloudsAndThrowing() {
    const auto dir = std::filesystem::temp_directory_path() / "eng_clouds";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "effects"), std::filesystem::create_directories(dir / "scripts");
    CloudEffect smoke;
    smoke.rate = 33.0f, smoke.rise = 0.9f, smoke.color = {50, 50, 55, 180};
    check(smoke.save(dir / "effects" / "Test.cloud.json"), "a cloud effect saves");
    AssetManager assets(dir);
    const auto back = clouds::get(assets, "effects/Test.cloud.json");
    check(back && back->rate == 33.0f && back->rise == 0.9f && back->color.r == 50, "...and reads back as it was");
    std::ofstream(dir / "scripts" / "puff.swag") << "on begin\n    world.effect(\"effects/Test.cloud.json\", 0, 1, 0)\n";
    {
        Scene scene(assets);
        const entt::entity e = scene.create("Puffer");
        scene.registry().emplace<Script>(e, Script{"puff.swag", {}});
        AudioEngine audio(AudioEngine::Output::Offline);
        Input players;
        ScriptSystem scripts(dir, players, audio);
        GameSession session(scene, scripts, players);
        scene.setSimulating(true);
        session.start(ProjectSettings{});
        for (int i = 0; i < 3; ++i) session.fixedUpdate(1.0f / 60.0f);
        check(scripts.errorCount() == 0 && scene.clouds().size() == 1 && scene.clouds()[0].effect.rate == 33.0f,
              "world.effect(\"...cloud.json\", x, y, z) puffs it from a script");
        session.stop();
    }
    const auto fastest = [](float kick, float settle) {
        World w;
        DebrisSettings d;
        d.kick = kick, d.settle = settle, d.smallSize = d.tinySize = 0.0f;
        w.sub->setDebris(d);
        FractureAsset asset;
        asset.settings.pieces = 12;
        (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
        auto& reg = w.scene.registry();
        const entt::entity c = w.body("Crate", {0, 0.5f, 0}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Static, 100.0f);
        reg.emplace<MeshRenderer>(c);
        reg.emplace<Destructible>(c, Destructible{.asset = "crate", .strength = 100.0f, .spread = 1.0f, .anchor = Destructible::Anchor::None, .effect = ""});
        w.steps(2);
        (void)w.sub->damage(c, {0.5f, 0.5f, 0}, 20000.0f);
        float top = 0.0f, later = 0.0f;
        for (auto [e, ch, b] : reg.view<const DebrisChunk, const PhysicsBody>().each()) {
            const Vec3f v = w.scene.physics().velocity(b.id);
            top = std::max(top, std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z));
        }
        w.steps(90);
        for (auto [e, ch, b] : reg.view<const DebrisChunk, const PhysicsBody>().each()) {
            const Vec3f v = w.scene.physics().velocity(b.id);
            later += std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        }
        return std::pair{top, later};
    };
    const auto [full, fullLater] = fastest(1.0f, 0.0f);
    const auto [none, noneLater] = fastest(0.0f, 0.0f);
    const auto [held, heldLater] = fastest(1.0f, 4.0f);
    std::printf("     fastest piece: kick 1 %.1f m/s, kick 0 %.1f m/s; moving 1.5 s on: settle 0 %.1f, settle 4 %.1f\n", full, none, fullLater, heldLater);
    check(full > 3.0f && none < 0.5f, "Kick: how hard a break throws the pieces (0: they just drop)");
    check(heldLater < fullLater, "Settle: drag on the pieces brings them to rest sooner");
}

/// The Demo's bomb.swag in a game session: lit from the start, it goes off, breaks the crate, throws the box.
/// A storey duplicated on top of another: its walls, "anchored to the ground" but standing on the walls below, rest on
/// them (dynamic) and come down when those break; the ground floor's hold.
void stacked() {
    World w;
    FractureAsset asset;
    asset.settings.pieces = 10;
    (void)w.sub->library().buildFrom("wall", asset, box({0.5f, 0.5f, 0.5f}));
    auto& reg = w.scene.registry();
    const auto wall = [&](const char* name, float y) {
        const entt::entity e = w.body(name, {0, y, 0}, ColliderShape::Box, {1.5f, 1.0f, 0.15f}, BodyType::Static, 1800.0f);
        reg.get<TransformComponent>(e).scale = {3.0f, 2.0f, 0.3f};
        reg.get<Collider>(e).halfExtents = {0.5f, 0.5f, 0.5f};
        reg.emplace<MeshRenderer>(e);
        reg.emplace<Destructible>(e, Destructible{.asset = "wall", .strength = 2000.0f, .spread = 0.3f, .anchor = Destructible::Anchor::Ground, .effect = ""});
        return e;
    };
    const entt::entity low = wall("Low", 1.0f), high = wall("High", 3.0f);
    w.steps(2);
    check(reg.get<RigidBody>(low).type == BodyType::Static && reg.get<RigidBody>(high).type == BodyType::Dynamic,
          "anchored to the ground: the bottom wall holds on, the one stacked on it rests on it instead");
    w.steps(30);
    const float rested = reg.get<TransformComponent>(high).position.y;
    const Matrix whole = hierarchy::worldMatrix(reg, low);
    (void)w.sub->damage(low, {0, 1.0f, 0.2f}, 2.0e6f); // all of it apart
    std::vector<SubsystemDraw> draws;
    w.sub->collectDraws({}, draws);
    const auto same = [](const Matrix& a, const Matrix& b) {
        const float *x = &a.m0, *y = &b.m0;
        return std::ranges::all_of(std::views::iota(0, 16), [&](int k) { return std::fabs(x[k] - y[k]) < 1e-3f; });
    };
    const bool atRest = draws.size() == 1 && same(draws[0].transform, whole) &&
                        std::ranges::all_of(draws[0].pieces, [&](const Matrix& m) { return m.m15 == 0.0f || same(m, MatrixIdentity()); });
    check(atRest, "its pieces draw from where the whole stood (patterns stay on them as they fly): where they broke, they haven't moved yet");
    std::vector<SubsystemDraw> near, far;
    const float pixel = 60.0f * DEG2RAD / 1080.0f; // a 1080p view's
    w.sub->collectDraws({.viewer = {0, 1, 10}, .pixelAngle = pixel}, near);
    w.sub->collectDraws({.viewer = {0, 1, 3000}, .pixelAngle = pixel}, far);
    check(near.size() == 1 && far.empty(), "pieces too small to see from the camera (under 2 pixels) aren't drawn");
    // A long wall breaks into areas (Draw Huge Wrecks In Parts): each drawn (and culled) on its own, one shadow draw for all.
    DebrisSettings inParts = w.sub->debris();
    inParts.drawInAreas = true;
    w.sub->setDebris(inParts);
    const entt::entity longWall = wall("Long", 6.0f);
    reg.get<TransformComponent>(longWall).position = {0, 6, 10};
    reg.get<TransformComponent>(longWall).scale = {40.0f, 2.0f, 0.3f};
    w.scene.invalidateBody(longWall);
    w.steps(1);
    (void)w.sub->damage(longWall, {0, 6, 10}, 1.0e8f);
    std::vector<SubsystemDraw> parts;
    w.sub->collectDraws({}, parts);
    const auto shadows = std::ranges::count_if(parts, [](const SubsystemDraw& d) { return d.shadowOnly; });
    const auto areas = std::ranges::count_if(parts, [](const SubsystemDraw& d) { return d.noShadow; });
    std::printf("     a 40 m wall broken: %td areas, %td shadow draw\n", areas, shadows);
    check(areas >= 2 && shadows == 1, "a big broken thing draws in areas (culled one by one), its shadow in one draw");
    w.steps(90);
    const float now = reg.all_of<Broken>(high) ? 0.0f : reg.get<TransformComponent>(high).position.y;
    std::printf("     the top wall rested at %.2f m; after the bottom one broke: %s %.2f m\n", rested, reg.all_of<Broken>(high) ? "broken," : "at", now);
    check(std::fabs(rested - 3.0f) < 0.05f && now < 2.0f, "...and comes down when the bottom one breaks");
}

/// Settled debris goes still: a static body and its own static draw (shadows cached); a blast sets it moving again.
void settled() {
    World w;
    FractureAsset asset;
    asset.settings.pieces = 12;
    (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
    auto& reg = w.scene.registry();
    const entt::entity crate = w.body("Crate", {0, 0.5f, 0}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 400.0f);
    reg.emplace<MeshRenderer>(crate);
    reg.emplace<Destructible>(crate, Destructible{.asset = "crate", .strength = 10.0f, .spread = 1.0f, .anchor = Destructible::Anchor::None, .effect = ""});
    w.steps(2);
    (void)w.sub->damage(crate, {0, 0.9f, 0}, 2000.0f);
    const auto still = [&] {
        size_t n = 0;
        for (auto [e, c] : reg.view<const DebrisChunk>().each()) n += c.still ? 1 : 0;
        return n;
    };
    w.steps(60 * 6);
    std::vector<SubsystemDraw> draws;
    w.sub->collectDraws({}, draws);
    const bool staticDraw = std::ranges::any_of(draws, [](const SubsystemDraw& d) { return d.renderer->isStatic && !d.pieces.empty(); });
    std::printf("     %zu of %zu pieces still after 6 s, %d bodies awake\n", still(), reg.view<const DebrisChunk>().size(), w.scene.physics().awakeBodies());
    check(still() > 0 && staticDraw && w.scene.physics().awakeBodies() == 0, "pieces at rest go still: static bodies, drawn in a static draw (cached shadows)");
    const bool cascades = std::ranges::all_of(draws, [](const SubsystemDraw& d) { return d.renderer->isStatic ? d.shadowCascades == 255 : d.shadowCascades == 2; });
    check(cascades, "moving debris casts into the two nearest shadow cascades only (Debris Shadow Cascades), settled debris into all");
    w.scene.explode({0, 0.2f, 0}, 3.0f, 4000.0f);
    check(still() == 0, "...and a blast among them sets them moving again");
}

/// A Structure: four columns hold a slab with a balcony off its side (held up sideways). One column gone: it stands.
/// The opposite one gone too: the two left carry too much and give way, and the slab and the balcony come down.
void structure() {
    World w;
    FractureAsset asset;
    asset.settings.pieces = 8;
    (void)w.sub->library().buildFrom("block", asset, box({0.5f, 0.5f, 0.5f}));
    auto& reg = w.scene.registry();
    const entt::entity root = w.scene.create("Block");
    reg.emplace<Structure>(root, Structure{.carries = 500.0f, .crumble = 0.5f, .delay = 0.2f});
    const auto part = [&](const char* name, Vector3 at, Vector3 size, float strength) {
        const entt::entity e = w.body(name, at, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 2400.0f);
        reg.get<TransformComponent>(e).scale = size;
        reg.emplace<MeshRenderer>(e);
        reg.emplace<Destructible>(e, Destructible{.asset = "block", .strength = strength, .spread = 0.3f, .anchor = Destructible::Anchor::Ground, .effect = ""});
        hierarchy::attach(reg, e, root);
        reg.get<TransformComponent>(e).position = at, reg.get<TransformComponent>(e).scale = size; // (attach keeps the world pose: the root is at 0)
        return e;
    };
    std::vector<entt::entity> columns;
    for (const auto& [x, z] : {std::pair{-2.0f, -2.0f}, {2.0f, -2.0f}, {-2.0f, 2.0f}, {2.0f, 2.0f}})
        columns.push_back(part("Column", {x, 1.5f, z}, {0.4f, 3.0f, 0.4f}, 3000.0f));
    const entt::entity slab = part("Slab", {0, 3.15f, 0}, {4.4f, 0.3f, 4.4f}, 6000.0f);
    const entt::entity balcony = part("Balcony", {0, 3.15f, 2.95f}, {2.0f, 0.25f, 1.5f}, 3000.0f);
    w.scene.setSimulating(false), w.scene.setSimulating(true); // Play starts with it built (structures are found then)
    w.steps(2);
    const Structures& s = w.sub->structures();
    const auto ratio = [&](entt::entity e) { return s.load(e).carried / std::max(s.load(e).capacity, 1.0f); };
    std::printf("     columns carry %.0f%% of what they can\n", ratio(columns[0]) * 100.0f);
    check(s.count() == 1 && reg.get<RigidBody>(slab).type == BodyType::Static && reg.get<RigidBody>(balcony).type == BodyType::Static && ratio(columns[0]) > 0.3f && ratio(columns[0]) < 0.7f,
          "a Structure holds its parts where they stand (a balcony off the side too), each carrying what rests on it");
    w.steps(60);
    check(std::fabs(reg.get<TransformComponent>(balcony).position.y - 3.15f) < 0.01f, "...and the balcony stays up, held by the slab beside it");
    (void)w.sub->damage(columns[0], {-2, 1, -2}, 12000.0f);
    w.steps(90);
    std::printf("     one column gone: slab %s at %.2f m, column 2 %s\n", reg.all_of<Broken>(slab) ? "broken" : "whole", reg.get<TransformComponent>(slab).position.y,
                reg.all_of<Broken>(columns[1]) ? "broken" : "standing");
    check(!reg.all_of<Broken>(slab) && std::fabs(reg.get<TransformComponent>(slab).position.y - 3.15f) < 0.01f && !reg.all_of<Broken>(columns[1]),
          "one column gone: the other three carry it");
    (void)w.sub->damage(columns[3], {2, 1, 2}, 12000.0f); // the opposite corner: two left, on the diagonal
    w.steps(2);
    std::printf("     two left: they carry %.0f%% of what they can\n", ratio(columns[1]) * 100.0f);
    w.steps(180);
    const bool slabDown = reg.all_of<Broken>(slab) || reg.get<TransformComponent>(slab).position.y < 2.5f;
    const bool balconyDown = reg.all_of<Broken>(balcony) || reg.get<TransformComponent>(balcony).position.y < 2.5f;
    check((reg.all_of<Broken>(columns[1]) || reg.all_of<Broken>(columns[2])) && slabDown && balconyDown,
          "the opposite one gone too: the two left give way under the weight, and the slab and balcony come down");
}

/// Break Budget: a blast that breaks many things at once breaks the first now and the rest over the next steps.
void breakBudget() {
    World w;
    FractureAsset asset;
    asset.settings.pieces = 10;
    (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
    DebrisSettings tight = w.sub->debris();
    tight.breakBudget = 0.0f; // one break a step
    w.sub->setDebris(tight);
    auto& reg = w.scene.registry();
    for (int i = 0; i < 6; ++i) {
        const float a = static_cast<float>(i) * 1.047f;
        const entt::entity c = w.body("Crate", {2.0f * std::cos(a), 0.5f, 2.0f * std::sin(a)}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 400.0f);
        reg.emplace<MeshRenderer>(c);
        reg.emplace<Destructible>(c, Destructible{.asset = "crate", .strength = 10.0f, .spread = 1.0f, .anchor = Destructible::Anchor::None, .effect = ""});
    }
    w.steps(2);
    const auto whole = [&] { return static_cast<size_t>(std::ranges::distance(reg.view<const Destructible>(entt::exclude<Broken>))); };
    w.scene.explode({0, 0.5f, 0}, 4.0f, 50000.0f);
    const size_t now = whole(), waiting = w.sub->breaksWaiting();
    w.steps(8);
    std::printf("     a blast among 6 crates: %zu left whole at once (%zu waiting), %zu after 8 steps\n", now, waiting, whole());
    check(now == 5 && waiting == 5 && whole() == 0, "Break Budget: a blast breaks the first thing at once and the rest over the next steps");
}

/// Pulverize: of the pieces knocked loose near the impact, the share asked for (smallest first) turns to dust; a fracture
/// asset's own value wins over the project's.
void pulverize() {
    const auto smash = [](float project, float own) {
        World w;
        DebrisSettings d = exact();
        d.pulverize = project, d.pulverizeReach = 1.0f, d.smallSize = d.tinySize = 0.0f;
        w.sub->setDebris(d);
        FractureAsset asset;
        asset.settings.pieces = 24, asset.pulverize = own;
        (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
        auto& reg = w.scene.registry();
        const entt::entity crate = w.body("Crate", {0, 0.5f, 0}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 100.0f);
        reg.emplace<MeshRenderer>(crate);
        reg.emplace<Destructible>(crate, Destructible{.asset = "crate", .strength = 50.0f, .spread = 1.0f, .anchor = Destructible::Anchor::None, .effect = ""});
        w.steps(2);
        (void)w.sub->damage(crate, {0, 0.5f, 0.5f}, 20000.0f);
        return std::pair{w.sub->loosePieces(), w.sub->timing().pulverized};
    };
    const auto [none, n0] = smash(0.0f, -1.0f);
    const auto [half, n1] = smash(0.5f, -1.0f);
    const auto [own, n2] = smash(0.5f, 0.0f);
    std::printf("     24 pieces smashed: %zu loose with Pulverize 0, %zu with 0.5 (%u dust), %zu with the asset's own 0\n", none, half, n1, own);
    check(n0 == 0 && n1 > 6 && half + n1 == none && own == none && n2 == 0, "Pulverize turns a share of the loose pieces to dust; the asset's own value wins");
}

/// Max Bodies (stage 1): past it the oldest loose bodies become bits, still falling; the wrangler lowers quality over budget.
void stagesAndWrangler() {
    World w;
    DebrisSettings d = exact();
    d.maxBodies = 6, d.smallSize = d.tinySize = 0.0f;
    w.sub->setDebris(d);
    FractureAsset asset;
    asset.settings.pieces = 20;
    (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
    auto& reg = w.scene.registry();
    const entt::entity crate = w.body("Crate", {0, 3.0f, 0}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 100.0f);
    reg.emplace<MeshRenderer>(crate);
    reg.emplace<Destructible>(crate, Destructible{.asset = "crate", .strength = 50.0f, .spread = 1.0f, .anchor = Destructible::Anchor::None, .effect = ""});
    w.steps(2);
    (void)w.sub->damage(crate, {0, 3.0f, 0.5f}, 20000.0f);
    w.steps(1);
    size_t bodies = 0, bits = 0;
    for (auto [e, c] : reg.view<const DebrisChunk>().each()) reg.all_of<PhysicsBody>(e) ? ++bodies : reg.all_of<DebrisBit>(e) ? ++bits : 0;
    float falling = 0.0f;
    for (auto [e, b] : reg.view<const DebrisBit>().each()) falling = std::min(falling, b.velocity.y);
    std::printf("     Max Bodies 6: %zu bodies, %zu bits (falling at %.1f m/s)\n", bodies, bits, -falling);
    check(bodies <= 6 && bits > 0 && falling < -0.1f, "Max Bodies: past it the oldest become bits, which keep falling");

    d.physicsBudget = 0.001f, d.maxBodies = 100; // every step is over
    w.sub->setDebris(d);
    w.steps(30);
    const float low = w.sub->quality();
    const auto lim = w.sub->limits();
    std::printf("     wrangler over budget: quality %.2f, bodies %zu, pulverize %.2f\n", low, lim.bodies, lim.pulverize);
    check(low < 0.5f && lim.bodies < 100 && lim.pulverize > d.pulverize, "the physics wrangler lowers destruction quality while steps run over budget");
    d.physicsBudget = 1000.0f;
    w.sub->setDebris(d);
    w.steps(120);
    check(w.sub->quality() > low, "...and brings it back up with room to spare");
}

/// Bits resting on something that goes (fading rubble, a table knocked away) fall on to what's under them now.
void bitsFallWhenUnsupported() {
    World w;
    DebrisSettings d = exact();
    d.smallSize = 10.0f, d.tinySize = 0.0f; // every loose piece a bit
    w.sub->setDebris(d);
    FractureAsset asset;
    asset.settings.pieces = 10;
    (void)w.sub->library().buildFrom("crate", asset, box({0.3f, 0.3f, 0.3f}));
    auto& reg = w.scene.registry();
    const entt::entity table = w.body("Table", {0, 1.0f, 0}, ColliderShape::Box, {1.0f, 0.1f, 1.0f}, BodyType::Static, 100.0f);
    const entt::entity crate = w.body("Crate", {0, 1.4f, 0}, ColliderShape::Box, {0.3f, 0.3f, 0.3f}, BodyType::Dynamic, 100.0f);
    reg.emplace<MeshRenderer>(crate);
    reg.emplace<Destructible>(crate, Destructible{.asset = "crate", .strength = 50.0f, .spread = 1.0f, .anchor = Destructible::Anchor::None, .effect = ""});
    w.steps(2);
    (void)w.sub->damage(crate, {0, 1.7f, 0}, 300.0f);
    w.steps(120);
    const auto highest = [&] {
        float y = -100.0f;
        for (auto [e, b, t] : reg.view<const DebrisBit, const TransformComponent>().each()) y = std::max(y, t.position.y);
        return y;
    };
    const float onTable = highest();
    w.scene.destroy(table);
    w.steps(90);
    std::printf("     bits on a table: highest at %.2f m; the table gone, %.2f m\n", onTable, highest());
    check(onTable > 1.05f && highest() < 0.5f, "bits whose support goes fall on to what's under them");
}

/// A blast among loose pieces already lying there turns a share of the nearest to dust (Pulverize), none far off.
void blastPulverizes() {
    World w;
    DebrisSettings d = exact();
    d.pulverize = 0.6f, d.pulverizeReach = 0.5f, d.smallSize = 10.0f, d.tinySize = 0.0f;
    w.sub->setDebris(d);
    FractureAsset asset;
    asset.settings.pieces = 30;
    (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
    auto& reg = w.scene.registry();
    const entt::entity crate = w.body("Crate", {0, 0.5f, 0}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 100.0f);
    reg.emplace<MeshRenderer>(crate);
    reg.emplace<Destructible>(crate, Destructible{.asset = "crate", .strength = 50.0f, .spread = 1.0f, .anchor = Destructible::Anchor::None, .effect = ""});
    w.steps(2);
    d.pulverize = 0.0f; // the break itself: all of them
    w.sub->setDebris(d);
    (void)w.sub->damage(crate, {0, 1.0f, 0}, 60.0f);
    w.steps(120);
    const size_t before = w.sub->loosePieces();
    d.pulverize = 0.6f;
    w.sub->setDebris(d);
    w.scene.explode({0, 0.2f, 0}, 4.0f, 100.0f);
    const uint32_t dust = w.sub->timing().pulverized;
    std::printf("     a blast on %zu loose pieces: %u turned to dust, %zu left\n", before, dust, w.sub->loosePieces());
    check(before > 10 && dust > 0 && w.sub->loosePieces() == before - dust, "a blast pulverizes a share of the loose pieces near it");
}

/// Far Distance: a break far from every camera keeps Far Keep of its loose pieces, grown, all bits (no bodies).
void farBreaks() {
    const auto smash = [](float cameraAt) {
        World w;
        DebrisSettings d = exact();
        d.farDistance = 50.0f, d.farKeep = 0.5f, d.smallSize = d.tinySize = 0.0f;
        w.sub->setDebris(d);
        FractureAsset asset;
        asset.settings.pieces = 24;
        (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
        auto& reg = w.scene.registry();
        const entt::entity crate = w.body("Crate", {0, 0.5f, 0}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 100.0f);
        reg.emplace<MeshRenderer>(crate);
        reg.emplace<Destructible>(crate, Destructible{.asset = "crate", .strength = 50.0f, .spread = 1.0f, .anchor = Destructible::Anchor::None, .effect = ""});
        std::vector<SubsystemDraw> draws;
        w.sub->collectDraws(DrawRequest{{cameraAt, 2, 0}, true, true, 1.0f, 0.001f}, draws); // a camera, seen by the next step
        w.steps(2);
        (void)w.sub->damage(crate, {0, 0.5f, 0.5f}, 20000.0f);
        size_t bodies = 0, bits = 0, far = 0;
        for (auto [e, c] : reg.view<const DebrisChunk>().each()) {
            if (c.anchored) continue;
            reg.all_of<DebrisBit>(e) ? ++bits : ++bodies;
            if (const auto* b = reg.try_get<DebrisBit>(e); b && b->far) ++far;
        }
        return std::tuple{bodies, bits, far, w.sub->timing().farDropped};
    };
    const auto [nb, nbits, nfar, ndrop] = smash(10.0f);
    const auto [fb, fbits, ffar, fdrop] = smash(200.0f);
    std::printf("     24 pieces, camera 10 m off: %zu bodies %zu bits; 200 m off: %zu bodies, %zu bits (%zu far), %u left out\n", nb, nbits, fb, fbits, ffar, fdrop);
    check(nfar == 0 && ndrop == 0 && nb + nbits > 16, "near a camera: every piece");
    check(fb == 0 && ffar == fbits && fdrop > 4 && fbits + fdrop == nb + nbits, "far from every camera: about half the pieces, all far bits");
}

void bomb() {
    World w;
    FractureAsset asset;
    asset.settings.pieces = 12;
    (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
    auto& reg = w.scene.registry();
    const entt::entity crate = w.body("Crate", {1.5f, 0.5f, 0}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 100.0f);
    reg.emplace<MeshRenderer>(crate);
    reg.emplace<Destructible>(crate, Destructible{.asset = "crate", .strength = 300.0f, .spread = 0.35f, .anchor = Destructible::Anchor::None, .effect = ""});
    const entt::entity target = w.body("Box", {-1.5f, 0.3f, 0}, ColliderShape::Box, {0.3f, 0.3f, 0.3f}, BodyType::Dynamic, 100.0f);
    const entt::entity b = w.body("Bomb", {0, 0.2f, 0}, ColliderShape::Sphere, {0.17f, 0.17f, 0.17f}, BodyType::Dynamic, 250.0f);
    reg.emplace<MeshRenderer>(b);
    reg.emplace<Script>(b, Script{"bomb.swag", {{"fuse", 0.5}, {"armed", true}}});
    std::filesystem::create_directories(w.dir / "assets" / "effects"); // what it plays (world.effect reads the level's assets)
    std::filesystem::copy_file(std::filesystem::path(DESTRUCTION_DEMO_ASSETS) / "effects" / "Boom.fx.json", w.dir / "assets" / "effects" / "Boom.fx.json");
    AudioEngine audio(AudioEngine::Output::Offline);
    Input players;
    ScriptSystem scripts(DESTRUCTION_DEMO_ASSETS, players, audio);
    GameSession session(w.scene, scripts, players);
    session.start(ProjectSettings{});
    bool blinked = false;
    for (int i = 0; i < 20; ++i) session.fixedUpdate(1.0f / 60.0f), blinked |= reg.valid(b) && reg.get<MeshRenderer>(b).tint.r == 255;
    check(scripts.errorCount() == 0 && reg.valid(b) && blinked, "bomb.swag runs: lit, it blinks while the fuse burns");
    for (int i = 0; i < 40; ++i) session.fixedUpdate(1.0f / 60.0f);
    const float vx = reg.valid(target) && reg.all_of<PhysicsBody>(target) ? w.scene.physics().velocity(reg.get<PhysicsBody>(target).id).x : 0.0f;
    std::printf("     the bomb went off: crate broken %d, the box flies at %.1f m/s; errors %u\n", reg.all_of<Broken>(crate), -vx, scripts.errorCount());
    check(!reg.valid(b) && reg.all_of<Broken>(crate) && vx < -2.0f, "...then goes off: breaks the crate, throws the box, and it's gone");
    check(!reg.view<const EffectPlayer>().empty(), "...in its Boom particle system (effects/Boom.fx.json)");
    session.stop();
    w.scene.setSimulating(false);
    check(!reg.all_of<Broken>(crate) && w.sub->chunks() == 0, "Stop puts the crate back");
}

/// The Demo's sledgehammer.swag: a swing breaks the crate in front of it (forward: -z), not the one behind.
void sledgehammer() {
    World w;
    FractureAsset asset;
    asset.settings.pieces = 12;
    (void)w.sub->library().buildFrom("crate", asset, box({0.5f, 0.5f, 0.5f}));
    auto& reg = w.scene.registry();
    const auto crate = [&](float z) {
        const entt::entity e = w.body("Crate", {0, 0.5f, z}, ColliderShape::Box, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 100.0f);
        reg.emplace<MeshRenderer>(e);
        reg.emplace<Destructible>(e, Destructible{.asset = "crate", .strength = 1500.0f, .spread = 0.3f, .anchor = Destructible::Anchor::None, .effect = ""});
        return e;
    };
    const entt::entity front = crate(-1.8f), back = crate(1.8f);
    const entt::entity hammer = w.scene.create("Sledgehammer");
    reg.get<TransformComponent>(hammer).position = {0, 0.5f, 0};
    reg.emplace<Script>(hammer, Script{"sledgehammer.swag", {}});
    AudioEngine audio(AudioEngine::Output::Offline);
    Input players;
    ScriptSystem scripts(DESTRUCTION_DEMO_ASSETS, players, audio);
    GameSession session(w.scene, scripts, players);
    session.start(ProjectSettings{});
    for (int i = 0; i < 3; ++i) session.fixedUpdate(1.0f / 60.0f);
    const ScriptValue by[] = {EntityRef{w.scene.idOf(hammer)}};
    const ScriptCallResult r = scripts.call(hammer, "swing", by);
    for (int i = 0; i < 3; ++i) session.fixedUpdate(1.0f / 60.0f);
    std::printf("     swing: found %d ok %d %s\n", r.found, r.ok, r.error.c_str());
    check(r.ok && reg.all_of<Broken>(front) && !reg.all_of<Broken>(back), "a sledgehammer swing breaks what's in front of it (and only that)");
    session.stop();
}

// DESTRUCTION_BENCH=1: 12 brick walls + 12 crates blown up at once; step cost and awake bodies over 10 s.
void bench(const char* name, DebrisSettings debris, float energy = 8000.0f) {
    World w;
    w.sub->setDebris(debris);
    FractureAsset brick, wood;
    brick.applyPreset("Brick"), brick.settings.pieces = 40;
    wood.applyPreset("Wood");
    (void)w.sub->library().buildFrom("wall", brick, box({2.0f, 1.0f, 0.1f}, {0, 1, 0}));
    (void)w.sub->library().buildFrom("crate", wood, box({0.35f, 0.35f, 0.35f}));
    auto& reg = w.scene.registry();
    const entt::entity ground = w.body("Ground", {0, -1.0f, 0}, ColliderShape::Box, {300, 0.5f, 300}, BodyType::Static, 1.0f);
    (void)ground;
    for (int i = 0; i < 12; ++i) {
        const float x = static_cast<float>(i % 4) * 7.0f - 10.5f, z = static_cast<float>(i / 4) * 7.0f - 7.0f;
        const entt::entity wall = w.body("Wall", {x, 1.0f, z}, ColliderShape::Box, {2.0f, 1.0f, 0.1f}, BodyType::Static, 1800.0f);
        reg.emplace<MeshRenderer>(wall).pivot = {0, 1.0f, 0};
        reg.emplace<Destructible>(wall, Destructible{.asset = "wall", .strength = 400.0f, .spread = 0.2f, .anchor = Destructible::Anchor::Ground, .effect = ""});
        const entt::entity crate = w.body("Crate", {x + 1.0f, 0.35f, z - 1.0f}, ColliderShape::Box, {0.35f, 0.35f, 0.35f}, BodyType::Dynamic, 150.0f);
        reg.emplace<MeshRenderer>(crate);
        reg.emplace<Destructible>(crate, Destructible{.asset = "crate", .strength = 300.0f, .spread = 0.35f, .anchor = Destructible::Anchor::None, .effect = ""});
    }
    w.steps(5);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 12; ++i) {
        const float x = static_cast<float>(i % 4) * 7.0f - 10.5f, z = static_cast<float>(i / 4) * 7.0f - 7.0f;
        (void)w.scene.explode({x + 0.3f, 0.8f, z - 1.2f}, 3.5f, energy);
    }
    const double breakMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const size_t bodies = w.sub->chunks();
    double win[3] = {}, peak = 0;
    int awake[3] = {};
    for (int f = 0; f < 600; ++f) {
        const auto s0 = std::chrono::steady_clock::now();
        w.scene.fixedUpdate(1.0f / 60.0f);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s0).count();
        peak = std::max(peak, ms);
        (f < 60 ? win[0] : f < 180 ? win[1] : win[2]) += ms;
        if (f == 59) awake[0] = w.scene.physics().awakeBodies();
        if (f == 179) awake[1] = w.scene.physics().awakeBodies();
        if (f == 599) awake[2] = w.scene.physics().awakeBodies();
    }
    std::printf("BENCH %-34s break %5.1f ms | %4zu bodies %4zu loose | step 0-1s %5.2f  1-3s %5.2f  3-10s %5.2f ms (peak %5.1f) | awake %4d %4d %4d\n", name, breakMs,
                bodies, w.sub->loosePieces(), win[0] / 60, win[1] / 120, win[2] / 420, peak, awake[0], awake[1], awake[2]);
}

} // namespace

int main() {
    if (std::getenv("DESTRUCTION_BENCH")) {
        destruction::registerTypes();
        scene_subsystems::add("Destruction", [](Scene& s) { return std::make_unique<DestructionSubsystem>(s); });
        const DebrisSettings stay = debris(DebrisSettings::Keep::Stay, 8, 1, 0);
        bench("default sizes (bits < 20 cm, gone < 6 cm)", stay);
        DebrisSettings moving = stay;
        moving.stillAfter = 0.0f;
        bench("...never still (settled stays dynamic)", moving);
        DebrisSettings real = stay;
        real.smallSize = real.tinySize = 0.0f;
        bench("every piece a body", real);
        DebrisSettings a = stay;
        a.smallSize = 0.3f, a.tinySize = 0.12f;
        bench("bits < 30 cm, gone < 12 cm", a);
        a.smallSize = 0.4f, a.tinySize = 0.15f;
        bench("bits < 40 cm, gone < 15 cm", a);
        bench("fade after 3 s", debris(DebrisSettings::Keep::Fade, 3, 1, 0));
        DebrisSettings now; // the project defaults: Max Bodies, Pulverize, the wrangler at 10 ms
        now.keep = DebrisSettings::Keep::Stay, now.maxPieces = 0;
        now.physicsBudget = 0.0f, now.passThrough = 0.0f;
        bench("defaults, no wrangler, all collide", now);
        now.passThrough = 0.4f;
        bench("...pieces under 0.4 m pass through", now);
        now.physicsBudget = 10.0f;
        bench("defaults (wrangler at 10 ms)", now);
        return 0;
    }
    destruction::registerTypes();
    scene_subsystems::add("Destruction", [](Scene& s) { return std::make_unique<DestructionSubsystem>(s); });
    fracturing();
    {
        AssetManager assets{std::filesystem::temp_directory_path()};
        FractureLibrary lib(assets);
        breaking(lib);
    }
    inScene();
    giSettings();
    spawned();
    turned();
    cloudsAndThrowing();
    stacked();
    settled();
    structure();
    breakBudget();
    pulverize();
    stagesAndWrangler();
    bitsFallWhenUnsupported();
    blastPulverizes();
    farBreaks();
    bomb();
    sledgehammer();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
