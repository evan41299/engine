// The Destruction plugin with a window, in the Demo's Snow Lab: a cannonball thrown through the brick wall and the
// glass pane breaks them where it hits, the pieces are drawn (lit, shadowed) and the wall's base still stands.
// RENDER_TEST_PNG=<folder> saves before / after pictures.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>

#include <raylib.h>
#include <raymath.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/audio/AudioEngine.hpp>
#include <engine/core/Input.hpp>
#include <engine/game/GameSession.hpp>
#include <engine/game/Hands.hpp>
#include <engine/game/Interaction.hpp>
#include <engine/script/ScriptSystem.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/project/Project.hpp>
#include <engine/render/GlobalIllumination.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/core/Profiler.hpp>
#include <engine/core/Jobs.hpp>
#include <engine/render/RenderPipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/SceneSerializer.hpp>

#include <destruction/Destruction.hpp>

using namespace eng;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) ++failures;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
}

entt::entity named(Scene& scene, const char* name) {
    for (auto [e, tag] : scene.registry().view<const Tag>().each())
        if (tag.name == name) return e;
    return entt::null;
}

void snowLab(MaterialLibrary& materials, AssetManager& assets) {
    Scene scene(assets);
    if (!scene_io::load(scene, assets.path("scenes/main.scene.json"))) return check(false, "the Snow Lab loads");
    const auto project = Project::load(assets.root().parent_path());
    ProjectSettings settings = project ? project->settings : ProjectSettings{};
    settings.post.enabled = false;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    const int kW = std::getenv("RENDER_TEST_PNG") ? 960 : 480, kH = kW * 9 / 16;
    const Camera3D cam{{-3.0f, 2.2f, 9.0f}, {-8.5f, 0.8f, 12.0f}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE};
    const auto shoot = [&](const char* name) {
        for (int i = 0; i < 3; ++i) (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        ImageFlipVertical(&img);
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) ExportImage(img, TextFormat("%s/destruction_%s.png", dir, name));
        return img;
    };
    auto* sub = scene.subsystem<DestructionSubsystem>();
    const entt::entity wall = named(scene, "BrickWall"), glass = named(scene, "GlassPane");
    check(sub && wall != entt::null && glass != entt::null, "the Snow Lab has a breakable wall and glass pane");
    if (!sub || wall == entt::null || glass == entt::null) return;
    sub->configure(settings);
    scene.setSimulating(true);
    for (int i = 0; i < 10; ++i) scene.fixedUpdate(1.0f / 60.0f);
    Image before = shoot("before");

    auto& reg = scene.registry();
    const auto throwAt = [&](Vector3 from, Vector3 v) {
        const entt::entity ball = scene.create("Cannonball");
        reg.get<TransformComponent>(ball).position = from;
        reg.get<TransformComponent>(ball).scale = {0.5f, 0.5f, 0.5f};
        auto& c = reg.emplace<Collider>(ball);
        c.shape = ColliderShape::Sphere;
        reg.emplace<RigidBody>(ball).density = 180.0f;
        scene.fixedUpdate(1.0f / 60.0f);
        scene.physics().setVelocity(reg.get<PhysicsBody>(ball).id, {v.x, v.y, v.z});
    };
    throwAt({-10.3f, 1.1f, 9.5f}, {0, 0, 14});
    throwAt({-6.0f, 1.0f, 10.0f}, {0, 0, 12});
    for (int i = 0; i < 45; ++i) scene.fixedUpdate(1.0f / 60.0f);
    size_t standing = 0, loose = 0;
    for (auto [e, c] : reg.view<const DebrisChunk>().each()) (c.anchored ? standing : loose) += c.pieces.size();
    std::printf("     wall and glass hit: %llu breaks, %zu pieces standing, %zu loose\n", static_cast<unsigned long long>(sub->breaks()), standing, loose);
    check(reg.all_of<Broken>(wall) && reg.all_of<Broken>(glass) && sub->breaks() >= 2, "a cannonball breaks the wall and the pane");
    check(standing > 0 && loose > 0, "the wall breaks where it's hit, its base still stands");
    Image after = shoot("after");
    size_t changed = 0;
    const auto *a = static_cast<const unsigned char*>(before.data), *b = static_cast<const unsigned char*>(after.data);
    for (int i = 0; i < kW * kH; ++i) changed += std::abs(a[i * 4] - b[i * 4]) + std::abs(a[i * 4 + 1] - b[i * 4 + 1]) > 40;
    std::printf("     %zu of %d pixels changed\n", changed, kW * kH);
    check(changed > static_cast<size_t>(kW * kH / 50), "the broken pieces are drawn where the whole was");
    UnloadImage(before), UnloadImage(after);
}

/// Global illumination's rays and a static wall that breaks: what still stands blocks them, where pieces fell they pass,
/// another break leaves the pieces that stay alone, and nothing loose counts.
void wallInGI(MaterialLibrary& materials, AssetManager& assets) {
    Scene scene(assets);
    auto& reg = scene.registry();
    auto* sub = scene.subsystem<DestructionSubsystem>();
    if (!sub) return check(false, "the destruction subsystem");
    DebrisSettings s;
    s.pulverize = 0.0f, s.maxBodies = 0, s.physicsBudget = 0.0f, s.keep = DebrisSettings::Keep::Stay, s.maxPieces = 0;
    sub->setDebris(s);
    const auto solid = [&](const char* name, Vector3 at, Vector3 size) {
        const entt::entity e = scene.create(name);
        auto& t = reg.get<TransformComponent>(e);
        t.position = at, t.scale = size;
        auto& mr = reg.emplace<MeshRenderer>(e);
        mr.model = assets.model("builtin:cube"), mr.isStatic = true;
        reg.emplace<Collider>(e).halfExtents = {0.5f, 0.5f, 0.5f};
        auto& rb = reg.emplace<RigidBody>(e);
        rb.type = BodyType::Static, rb.density = 400.0f;
        return e;
    };
    solid("Floor", {0, -0.5f, 0}, {30, 1, 30});
    const entt::entity wall = solid("Wall", {0, 1.5f, 0}, {4.0f, 3.0f, 0.3f});
    FractureAsset asset;
    asset.settings.pieces = 60;
    asset.scale = {4.0f, 3.0f, 0.3f}; // cut at the size it stands: pieces as thick as the wall, one layer
    const Model* cube = assets.get(reg.get<MeshRenderer>(wall).model);
    (void)sub->library().buildFrom("giwall", asset, fracture::fromModel(*cube));
    reg.emplace<Destructible>(wall, Destructible{.asset = "giwall", .strength = 200.0f, .spread = 0.2f, .anchor = Destructible::Anchor::Ground, .effect = ""});
    scene.setSimulating(true);
    const auto steps = [&](int n) { for (int i = 0; i < n; ++i) scene.fixedUpdate(1.0f / 60.0f); };
    steps(2);

    GlobalIllumination gi(materials);
    GlobalIlluminationSettings gs;
    gs.enabled = true, gs.geometryInterval = 0.05f;
    gi.configure(gs);
    const Environment env;
    const SkySettings sky;
    const auto look = [&] {
        WaitTime(0.06);
        gi.update(scene, env, nullptr, sky, {0, 1.7f, 4}, {}, 6.0f);
        gi.update(scene, env, nullptr, sky, {0, 1.7f, 4}, {}, 6.0f);
    };
    struct Seen { int standing = 0, blocked = 0, fallen = 0, open = 0; };
    const Matrix at = hierarchy::worldMatrix(reg, wall);
    const auto f = sub->library().get("giwall");
    const auto probe = [&] { // a ray through the middle of every piece's place, straight across the wall
        std::vector<char> stands(f->count(), 0);
        for (auto [e, c] : reg.view<const DebrisChunk>().each())
            if (c.anchored) for (const uint16_t i : c.pieces) stands[i] = 1;
        Seen r;
        for (size_t i = 0; i < f->count(); ++i) {
            const Vector3 mid = Vector3Transform(f->geometry.pieces[i].center, at);
            const bool hit = gi.worker()->grid().cast({mid.x, mid.y, 3.0f}, {0, 0, -1}, 5.0f).valid;
            ++(stands[i] ? r.standing : r.fallen), (stands[i] ? r.blocked : r.open) += stands[i] ? hit : !hit;
        }
        return r;
    };
    const auto keys = [&] {
        std::map<uint64_t, uint64_t> k;
        sub->visitStaticParts(materials, [&](uint64_t id, uint64_t key, const auto&) { k[id] = key; });
        return k;
    };
    look();
    check(keys().empty() && probe().open == 0, "GI: a whole wall is its own mesh and blocks every ray");
    check(sub->damage(wall, {1.2f, 2.4f, 0.15f}, 400.0f, {0, 0, -2}), "GI: the wall breaks");
    steps(2), look();
    const Seen one = probe();
    const auto first = keys();
    std::printf("     one hit: %d pieces stand (%d block light), %d fell (%d let it through)\n", one.standing, one.blocked, one.fallen, one.open);
    check(one.fallen > 0 && one.standing > 30 && one.blocked == one.standing && static_cast<int>(first.size()) == one.standing, "GI: what still stands of a broken wall blocks light");
    // (A slanted cut can leave a neighbour across the middle of a gap.)
    check(one.fallen > 5 && one.open * 5 >= one.fallen * 4, "GI: light passes where the wall is gone");
    for (auto [e, c] : reg.view<const DebrisChunk>().each())
        if (c.anchored) { (void)sub->damage(e, {-1.5f, 2.5f, 0.15f}, 400.0f, {0, 0, -2}); break; }
    steps(2), look();
    size_t moved = 0;
    const auto second = keys();
    for (const auto& [id, key] : second) moved += !first.contains(id) || first.at(id) != key;
    std::printf("     hit again: %zu stand, %zu of them changed for GI\n", second.size(), moved);
    check(second.size() < first.size() && moved == 0, "GI: another break only takes pieces out, the rest isn't traced again");
    s.gi = DebrisSettings::GI::Rubble, s.giRubbleSize = 0.0f, s.stillAfter = 0.1f;
    sub->setDebris(s), steps(600);
    check(keys().size() > second.size(), "GI, with rubble: settled pieces count too");
    s.gi = DebrisSettings::GI::Off;
    sub->setDebris(s), look();
    check(keys().empty() && probe().blocked == 0, "GI Off: nothing of a broken wall counts");
    scene.setSimulating(false), look();
    check(keys().empty() && probe().open == 0, "GI: Stop puts the whole wall back");
}

/// The Destruction Lab's house: it stands while nobody touches it; knock out the ground-floor walls and it comes down.
void house(MaterialLibrary& materials, AssetManager& assets) {
    Scene scene(assets);
    if (!scene_io::load(scene, assets.path("scenes/Destruction.scene.json"))) return check(false, "the Destruction Lab loads");
    auto* sub = scene.subsystem<DestructionSubsystem>();
    auto& reg = scene.registry();
    const auto heightOf = [&](const char* name) { // the highest one of that name, whole or in pieces
        float y = -INFINITY;
        for (auto [e, tag, t] : reg.view<const Tag, const TransformComponent>().each())
            if (tag.name == name && !reg.all_of<Inactive>(e)) y = std::max(y, t.position.y);
        return y;
    };
    const entt::entity roof = named(scene, "Roof");
    check(sub && roof != entt::null, "the lab has a house with a roof");
    if (!sub || roof == entt::null) return;
    DebrisSettings exact = sub->debris();
    exact.physicsBudget = 0.0f; // no wrangler: it follows wall-clock time, and llvmpipe's frames would change what breaks
    sub->setDebris(exact);
    scene.setSimulating(true);
    for (int i = 0; i < 300; ++i) scene.fixedUpdate(1.0f / 60.0f);
    const float roofY = reg.get<TransformComponent>(roof).position.y;
    std::printf("     left alone 5 s: %llu breaks, roof at %.3f m (built at 6.45)\n", static_cast<unsigned long long>(sub->breaks()), roofY);
    check(sub->breaks() == 0 && std::fabs(roofY - 6.45f) < 0.05f, "the house stands on its own (nothing breaks, nothing sinks)");

    RenderPipeline pipeline(materials);
    ProjectSettings settings;
    settings.post.enabled = false;
    pipeline.configure(settings);
    const int kW = std::getenv("RENDER_TEST_PNG") ? 960 : 320, kH = kW * 9 / 16;
    const Camera3D cam{{9.0f, 4.0f, 0.0f}, {0.0f, 2.5f, -12.0f}, {0, 1, 0}, 65, CAMERA_PERSPECTIVE};
    const auto shoot = [&](const char* name) {
        for (int i = 0; i < 2; ++i) (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) {
            Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
            ImageFlipVertical(&img);
            ExportImage(img, TextFormat("%s/house_%s.png", dir, name));
            UnloadImage(img);
        }
    };
    shoot("standing");
    // Bombs at the ground floor's walls, inside.
    for (const Vector3 at : {Vector3{-2.2f, 1.0f, -12.0f}, Vector3{2.2f, 1.0f, -12.0f}, Vector3{0.0f, 1.0f, -14.2f}, Vector3{0.0f, 1.0f, -9.8f}})
        (void)scene.explode(at, 3.0f, 30000.0f);
    for (int i = 0; i < 60; ++i) { // drawn every step: the dust is spawned frame by frame
        scene.fixedUpdate(1.0f / 60.0f);
        if (std::getenv("RENDER_TEST_PNG")) (void)pipeline.render(scene, 1.0f, cam, kW, kH);
    }
    std::printf("     dust clouds %zu, spray puffs %zu\n", scene.clouds().size(), pipeline.weather().sprayCount());
    shoot("falling");
    const auto calls = [&](const char* when) {
        const RenderStats& r = pipeline.stats().scene;
        std::printf("     %s: %u draw calls, %u shadow draw calls, %u hidden behind others, %zu loose pieces\n", when, r.drawCalls, r.shadowDrawCalls, r.occluded, sub->loosePieces());
        return r.drawCalls + r.shadowDrawCalls;
    };
    const uint32_t falling = calls("falling");
    for (int i = 0; i < 240; ++i) scene.fixedUpdate(1.0f / 60.0f);
    shoot("down");
    (void)calls("down");
    const float top = std::max(heightOf("Roof"), heightOf("Chunk"));
    std::printf("     4 bombs in the ground floor: %llu breaks, the roof (whole or in chunks) now tops out at %.2f m, %zu chunks\n",
                static_cast<unsigned long long>(sub->breaks()), top, sub->chunks());
    check(sub->breaks() >= 5 && (reg.all_of<Broken>(roof) || heightOf("Roof") < 4.0f), "knock out the ground floor and the floors above come down (and break)");
    check(falling < 200, "the falling house's pieces draw in a few calls (one per broken thing and pass)");
}

/// The whole stack in the Snow Lab (meshes, the project's input map, scripts): a crate in front of the player is in
/// focus with its prompt, and a tap of E picks it up. (Loading a level before any game session still knows Interactor.)
void pickup(AssetManager& assets) {
    Scene scene(assets);
    if (!scene_io::load(scene, assets.path("scenes/main.scene.json"))) return check(false, "the Snow Lab loads");
    auto& reg = scene.registry();
    const entt::entity me = named(scene, "FirstPersonPlayer");
    const entt::entity crate = scene.create("TestCrate");
    reg.get<TransformComponent>(crate).position = {0, 1.0f, 3.6f};
    reg.get<TransformComponent>(crate).scale = {2.0f, 2.0f, 2.0f};
    reg.emplace<Collider>(crate);
    reg.emplace<RigidBody>(crate).density = 1.0f;
    reg.emplace<Pickup>(crate);
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    const auto project = Project::load(assets.root().parent_path());
    if (project) input.setMap(project->input);
    ScriptSystem scripts(assets.root(), input, audio);
    GameSession session(scene, scripts, input);
    scene.setSimulating(true);
    session.start(project ? project->settings : ProjectSettings{});
    DeviceState dev;
    const auto run = [&](int n) { for (int i = 0; i < n; ++i) input.process(dev), session.fixedUpdate(1.0f / 60.0f); };
    run(20);
    const auto* st = session.interactions().state(me);
    const std::string prompt = session.interactions().prompt(scene, me, InteractButton::Use);
    check(reg.all_of<Interactor, Hands>(me) && st && st->focus == crate && prompt == "TestCrate: Pick up / hold: Drag",
          "Snow Lab: the player has its Interactor and Hands, and a crate in front is in focus with its prompt");
    dev.keysMouse.set(KEY_E), run(2), dev.keysMouse.reset(KEY_E), run(3);
    check(reg.all_of<HeldBy>(crate), "...and a tap of E picks it up");
}

} // namespace

/// The lab's office block, a Structure: it stands on its own; take out the front row of ground-floor columns and the
/// load moves to the back until something gives way, and the front of the building comes down.
void office(MaterialLibrary& materials, AssetManager& assets) {
    Scene scene(assets);
    if (!scene_io::load(scene, assets.path("scenes/Destruction.scene.json"))) return check(false, "the Destruction Lab loads");
    auto* sub = scene.subsystem<DestructionSubsystem>();
    auto& reg = scene.registry();
    if (sub) {
        DebrisSettings clear = sub->debris();
        clear.dustAmount = 0.0f; // to see what falls
        clear.physicsBudget = 0.0f; // no wrangler (wall-clock: the same collapse every run)
        sub->setDebris(clear);
    }
    scene.setSimulating(true);
    for (int i = 0; i < 180; ++i) scene.fixedUpdate(1.0f / 60.0f);
    const auto parts = [&](const char* name, auto&& pred) {
        std::vector<entt::entity> out;
        for (auto [e, tag] : reg.view<const Tag>().each())
            if (tag.name == name && !reg.all_of<Inactive>(e) && reg.all_of<TransformComponent>(e) && pred(hierarchy::worldPose(reg, e).position)) out.push_back(e);
        return out;
    };
    const auto roofs = [&] { return parts("OfficeRoof", [](Vector3 p) { return p.y > 10.0f; }).size(); };
    const size_t roofsAtFirst = roofs();
    const auto worst = [&] {
        float most = 0.0f;
        for (auto [e, tag] : reg.view<const Tag>().each()) {
            const auto l = sub->structures().load(e);
            if (l.capacity > 0.0f && !reg.all_of<Broken>(e)) most = std::max(most, l.carried / l.capacity);
        }
        return most * 100.0f;
    };
    std::printf("     the most loaded part carries %.0f%% of what it can\n", worst());
    std::printf("     office: %zu structure(s), %zu roof slabs up, %llu breaks after 3 s\n", sub->structures().count(), roofsAtFirst, static_cast<unsigned long long>(sub->breaks()));
    check(sub->structures().count() == 1 && roofsAtFirst == 6 && sub->breaks() == 0, "the office block stands on its own, held by its Structure");

    RenderPipeline pipeline(materials);
    ProjectSettings settings;
    settings.post.enabled = false;
    pipeline.configure(settings);
    const int kW = std::getenv("RENDER_TEST_PNG") ? 960 : 320, kH = kW * 9 / 16;
    const Camera3D cam{{28.0f, 6.0f, -12.0f}, {20.0f, 4.5f, -28.0f}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
    const auto shoot = [&](const char* name) {
        for (int i = 0; i < 2; ++i) (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) {
            Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
            ImageFlipVertical(&img);
            ExportImage(img, TextFormat("%s/office_%s.png", dir, name));
            UnloadImage(img);
        }
    };
    shoot("standing");
    // The front two rows of ground-floor columns, one after another.
    const auto front = parts("OfficeColumn", [](Vector3 p) { return p.y < 3.0f && p.z > -28.5f; });
    // How the frames go: the worst physics step (and what it spent breaking), the worst draw.
    double worstStep = 0, worstBreak = 0, worstStructure = 0, worstRender = 0, worstSubmit = 0, worstDraws = 0, stepTotal = 0, mostBreaking = 0;
    uint32_t mostBroken = 0, mostCalls = 0;
    uint32_t worstBreaks = 0, worstBodies = 0, steps = 0;
    const auto step = [&] {
        const double t0 = GetTime();
        scene.fixedUpdate(1.0f / 60.0f);
        const double ms = (GetTime() - t0) * 1000.0;
        const auto& tm = sub->timing();
        stepTotal += ms, ++steps;
        if (ms > worstStep) worstStep = ms, worstBreak = tm.breakMs, worstStructure = tm.structureMs, worstBreaks = tm.breaks, worstBodies = tm.bodies;
        if (tm.breakMs > mostBreaking) mostBreaking = tm.breakMs, mostBroken = tm.breaks;
    };
    Profiler& prof = Profiler::get();
    prof.setGpuBackend(gfx::gpuTimers()); // where each frame's time goes, CPU and GPU
    const size_t firstFrame = prof.frames();
    const auto frame = [&] {
        prof.beginFrame();
        step();
        const double t0 = GetTime();
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        const double t1 = GetTime();
        gfx::finish();
        worstSubmit = std::max(worstSubmit, (t1 - t0) * 1000.0);
        mostCalls = std::max(mostCalls, pipeline.stats().scene.drawCalls + pipeline.stats().scene.shadowDrawCalls);
        worstRender = std::max(worstRender, (GetTime() - t0) * 1000.0), worstDraws = std::max(worstDraws, sub->timing().drawsMs);
        prof.endFrame();
    };
    std::vector<double> standing;
    for (int i = 0; i < 60; ++i) { // the building standing, for comparison
        const double t0 = GetTime();
        frame();
        standing.push_back((GetTime() - t0) * 1000.0);
    }
    worstStep = worstRender = worstSubmit = stepTotal = 0, steps = 0;
    const auto standingCpu = prof.stats(prof.frames() - 60, 60, false), standingGpu = prof.stats(prof.frames() - 60, 60, true);
    std::ranges::sort(standing);
    std::printf("     standing: frames %.1f ms (median), %.1f ms worst\n", standing[standing.size() / 2], standing.back());
    std::vector<double> collapsing;
    const auto timed = [&] {
        const double t0 = GetTime();
        frame();
        collapsing.push_back((GetTime() - t0) * 1000.0);
    };
    for (const entt::entity c : front) {
        const Vector3 at = hierarchy::worldPose(reg, c).position;
        const double t0 = GetTime();
        (void)sub->damage(c, at, 20000.0f);
        const double ms = (GetTime() - t0) * 1000.0;
        if (ms > mostBreaking) mostBreaking = ms, mostBroken = 1;
        for (int i = 0; i < 20; ++i) timed();
        std::printf("     a column out: the most loaded part carries %.0f%%\n", worst());
    }
    for (int i = 0; i < 90; ++i) timed();
    shoot("falling");
    for (int i = 0; i < 300; ++i) timed();
    std::ranges::sort(collapsing);
    std::printf("     collapsing: frames %.1f ms (median), %.1f ms (95th), %.1f ms worst; at most %u draw calls with shadows\n", collapsing[collapsing.size() / 2],
                collapsing[collapsing.size() * 95 / 100], collapsing.back(), mostCalls);
    std::printf("     the collapse: worst physics step %.1f ms (%.1f ms breaking %u things into %u bodies, %.1f ms structure), average %.1f ms;"
                " most breaking in one step %.1f ms (%u things); worst frame drawn %.1f ms (%.1f ms submitting, %.2f ms collecting pieces)\n",
                worstStep, worstBreak, worstBreaks, worstBodies, worstStructure, stepTotal / std::max(steps, 1u), mostBreaking, mostBroken, worstRender, worstSubmit, worstDraws);
    if (std::getenv("DESTRUCTION_PROFILE")) { // the zones that cost most, a frame on average over the collapse
        const size_t n = std::min(prof.frames() - firstFrame, Profiler::kHistory);
        for (const bool gpu : {false, true}) {
            std::printf("     %s (avg / worst ms a frame) collapsing:\n", gpu ? "GPU" : "CPU");
            const auto stats = prof.stats(prof.frames() - std::min<size_t>(n, 200), std::min<size_t>(n, 200), gpu);
            for (size_t i = 0; i < std::min<size_t>(stats.size(), 10); ++i)
                std::printf("       %-34s self %6.2f  total %6.2f  worst %6.2f\n", std::string(prof.name(stats[i].name)).c_str(), stats[i].selfMs, stats[i].totalMs, stats[i].maxMs);
            std::printf("     %s standing:\n", gpu ? "GPU" : "CPU");
            const auto& before = gpu ? standingGpu : standingCpu;
            for (size_t i = 0; i < std::min<size_t>(before.size(), 6); ++i)
                std::printf("       %-34s self %6.2f  total %6.2f\n", std::string(prof.name(before[i].name)).c_str(), before[i].selfMs, before[i].totalMs);
        }
    }
    shoot("down");
    const size_t left = roofs();
    std::printf("     front columns out (%zu): %llu breaks, %zu of 6 roof slabs still up\n", front.size(), static_cast<unsigned long long>(sub->breaks()), left);
    check(front.size() == 8 && left < roofsAtFirst && sub->breaks() > 8, "take out the front columns and the building comes down under its own weight");
}

/// The office block duplicated (as the editor does), both brought down at once, drawn every frame.
void twoOffices(MaterialLibrary& materials, AssetManager& assets) {
    Scene scene(assets);
    if (!scene_io::load(scene, assets.path("scenes/Destruction.scene.json"))) return check(false, "the Destruction Lab loads");
    auto& reg = scene.registry();
    entt::entity office = entt::null;
    for (auto [e, st] : reg.view<const Structure>().each()) office = e;
    const entt::entity copy = scene_io::instantiate(scene, scene_io::entityToJson(scene, office));
    reg.get<TransformComponent>(copy).position.x += 30.0f;
    Jobs jobs; // physics on worker threads, as in the editor
    jobs.start(std::max(Jobs::autoWorkers(), 3u));
    PhysicsWorld::setDefaultJobs(&jobs);
    scene.setSimulating(true);
    RenderPipeline pipeline(materials);
    ProjectSettings settings;
    pipeline.configure(settings);
    const Camera3D cam{{35.0f, 12.0f, 5.0f}, {35.0f, 4.5f, -28.0f}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE};
    const auto frames = [&](int n) {
        for (int i = 0; i < n; ++i) scene.fixedUpdate(1.0f / 60.0f), (void)pipeline.render(scene, 1.0f, cam, 320, 180);
    };
    frames(10);
    for (const entt::entity b : {office, copy}) {
        const Vector3 at = hierarchy::worldPose(reg, b).position;
        scene.explode({at.x, at.y + 1.0f, at.z + 5.0f}, 6.0f, 80000.0f);
        scene.explode({at.x, at.y + 1.0f, at.z}, 6.0f, 80000.0f);
    }
    frames(400);
    scene.setSimulating(false);
    PhysicsWorld::setDefaultJobs(nullptr);
    check(true, "two office blocks brought down at once, drawn every frame: no crash");
}

int main() {
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(64, 64, "destruction render tests");
    plugins::manager().setEngineDir(DESTRUCTION_PLUGINS_DIR);
    plugins::manager().load({}, {});
    {
        AssetManager assets(DESTRUCTION_DEMO_ASSETS);
        MaterialLibrary materials(assets);
        pickup(assets);
        snowLab(materials, assets);
        wallInGI(materials, assets);
        house(materials, assets);
        office(materials, assets);
        twoOffices(materials, assets);
    }
    plugins::manager().shutdown();
    CloseWindow();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
