// Headless (no window): entity ids, scene/prefab round trips, file-format upgrades, input actions and
// C++ game components/systems (game/Registry.hpp).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <engine/render/Sky.hpp>
#include <engine/assets/AssetManager.hpp>
#include <engine/assets/Gltf.hpp>
#include <engine/render/PointLights.hpp>
#include <engine/render/PostProcessVolumes.hpp>
#include <engine/scene/CameraLens.hpp>
#include <engine/core/Input.hpp>
#include <engine/core/Migration.hpp>
#include <engine/audio/AudioEngine.hpp>
#include <engine/core/Console.hpp>
#include <engine/game/GameSession.hpp>
#include <engine/game/Interaction.hpp>
#include <engine/game/Registry.hpp>
#include <engine/game/Water.hpp>
#include <engine/project/Project.hpp>
#include <engine/project/QuickMenu.hpp>
#include <engine/render/Clouds.hpp>
#include <engine/scene/Effect.hpp>
#include <engine/scene/Particles.hpp>
#include <engine/render/GameView.hpp>
#include <engine/scene/Spline.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/render/SceneRenderer.hpp>
#include <engine/script/Hud.hpp>
#include <engine/script/ScriptSystem.hpp>
#include <engine/debug/DebugDraw.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/ComponentJson.hpp>
#include <engine/scene/Hierarchy.hpp>
#include "CoopCard.hpp"
#include "CoopHistory.hpp"
#include "ModelMaterial.hpp"
#include "Pivot.hpp"
#include <engine/scene/Particles.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/scene/Sequence.hpp>

#include "AssetCatalog.hpp"

using namespace eng;
using json = nlohmann::json;

namespace {

enum class Mood { Calm, Angry, Sleepy };
constexpr const char* kMoods[] = {"calm", "angry", "sleepy"};

/// Every field type a game component can have.
struct Probe {
    static constexpr const char* kName = "Probe";
    bool flag = false;
    int32_t count = 1;
    float speed = 2.5f;
    std::string label = "probe";
    Vector2 size{1, 2};
    Vector3 offset{0, 0, 0};
    Color tint = WHITE;
    Mood mood = Mood::Calm;
    EntityRef friendOf;
    void fields(Fields& f) {
        f("flag", flag);
        f("count", count);
        f("speed", speed);
        f("label", label);
        f("size", size);
        f("offset", offset);
        f("tint", tint);
        f("mood", mood, {.names = kMoods});
        f("friendOf", friendOf);
    }
};
ENGINE_COMPONENT(Probe);

struct Marker { // a tag component: no data
    static constexpr const char* kName = "Marker";
    void fields(Fields&) {}
};
ENGINE_COMPONENT(Marker);

struct Imposter { // tries to take a built-in name
    static constexpr const char* kName = "Transform";
    int x = 0;
    void fields(Fields& f) { f("x", x); }
};

std::vector<std::string> ran;
ENGINE_SYSTEM_ORDERED("second", Tick, 5, [](game::Context&) { ran.push_back("second"); });
ENGINE_SYSTEM("first", Tick, [](game::Context&) { ran.push_back("first"); });
ENGINE_SYSTEM("thrower", PhysicsStep, [](game::Context&) {
    ran.push_back("thrower");
    throw std::runtime_error("boom");
});

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

entt::entity named(Scene& scene, std::string_view name) {
    for (auto [e, tag] : scene.registry().view<const Tag>().each())
        if (tag.name == name) return e;
    return entt::null;
}

bool throws(auto&& f) {
    try {
        f();
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

void simpleSun() {
    // Not physical: an arc facing Sun Direction, up at 6:00, highest at noon, down at 18:00.
    SkySettings sky;
    sky.physical = false, sky.sunAzimuth = 90.0f, sky.sunHeight = 40.0f;
    const auto at = [&](float hours) { return sky.timeOfDay = hours, evaluateSky(sky, 0.0); };
    const SkyState noon = at(12.0f), rise = at(6.0f), night = at(0.0f);
    check(std::abs(noon.sun.altitude - 40.0f * DEG2RAD) < 1e-4f && std::abs(noon.sun.azimuth - PI / 2) < 1e-4f, "simple sun: Sun Height, facing Sun Direction at noon");
    check(std::abs(rise.sun.altitude) < 1e-4f && std::abs(rise.sun.azimuth) < 1e-4f && night.sun.altitude < 0.0f && night.moon.altitude > 0.0f,
          "simple sun: rises 90 degrees round at 6:00, down at night with the moon up");
}

void ids() {
    check(EntityId::parse(EntityId{0x00f3}.str()) == EntityId{0x00f3} && EntityId{0x00f3}.str() == "00000000000000f3", "id text is fixed-width hex and round-trips");
    check(!EntityId::parse("") && !EntityId::parse("0") && !EntityId::parse("xyz") && !EntityId::parse("12345678901234567"), "bad id text is rejected");

    AssetManager assets{{}};
    Scene scene(assets);
    std::set<uint64_t> seen;
    for (int i = 0; i < 1000; ++i) seen.insert(scene.idOf(scene.create()).value);
    check(seen.size() == 1000 && !seen.contains(0), "every new entity gets a unique id");

    const entt::entity a = scene.create("A", EntityId{42});
    const entt::entity b = scene.create("B", EntityId{42});
    check(scene.idOf(a) == EntityId{42} && scene.idOf(b) != EntityId{42} && scene.find(EntityId{42}) == a, "a taken id is replaced, not shared");
    scene.destroy(a);
    check(scene.find(EntityId{42}) == entt::null, "destroyed entities can't be found");
    scene.clear();
    check(scene.find(scene.idOf(b)) == entt::null && scene.idOf(scene.create()), "clear() empties the index and ids keep working");
}

void roundTrip() {
    AssetManager assets{{}};
    Scene scene(assets);
    const entt::entity parent = scene.create("Parent");
    const entt::entity child = scene.create("Child");
    scene.registry().emplace<Parent>(child, parent);
    const EntityId pid = scene.idOf(parent), cid = scene.idOf(child);

    const std::string text = scene_io::toJson(scene);
    check(json::parse(text).value("version", 0) == 2, "scenes are written as format 2");
    scene_io::fromJson(scene, text);
    const entt::entity p2 = scene.find(pid), c2 = scene.find(cid);
    check(p2 != entt::null && c2 != entt::null, "ids survive save and load");
    check(hierarchy::parentOf(scene.registry(), c2) == p2, "parents are linked by id");
    check(scene_io::toJson(scene) == text, "save -> load -> save is byte-identical (undo and dirty tracking rely on it)");

    // World Settings alone (Web Edit's World Settings): every section, even off; a change goes back in.
    {
        json w = json::parse(scene_io::worldToJson(scene));
        const bool all = w.contains("weather") && w.contains("clouds") && w.contains("players") && w.contains("sky");
        w["weather"]["snowDepth"] = 0.42, w["weather"]["snowShading"] = 1, w["fogDensity"] = 0.01;
        scene_io::worldFromJson(scene, w.dump());
        const bool back = std::abs(scene.world().weather.snowDepth - 0.42f) < 1e-5f && scene.world().weather.snowShading == 1 &&
                          std::abs(scene.world().environment.fogDensity - 0.01f) < 1e-6f;
        bool threw = false;
        try { scene_io::worldFromJson(scene, "[1]"); } catch (const std::runtime_error&) { threw = true; }
        check(all && back && threw, "World Settings to JSON and back (every section; not an object: refused)");
        scene.world() = {};
    }

    // Prefab text: every instance gets its own ids; the tree stays linked.
    const std::string prefab = scene_io::entityToJson(scene, p2);
    const entt::entity i1 = scene_io::instantiate(scene, prefab), i2 = scene_io::instantiate(scene, prefab);
    const auto ids = std::set{scene.idOf(i1).value, scene.idOf(i2).value, pid.value};
    check(ids.size() == 3, "instances get fresh ids");
    const auto kids = [&](entt::entity root) { return hierarchy::subtree(scene.registry(), root).size(); };
    check(kids(i1) == 2 && kids(i2) == 2 && kids(p2) == 2, "each instance keeps its own child");
}

void upgrades() {
    AssetManager assets{{}};
    Scene scene(assets);
    // A format-1 scene: no ids, "Parent" is an array index (pointing forward here).
    scene_io::fromJson(scene, R"({"version":1,"entities":[{"Tag":"Kid","Parent":1},{"Tag":"Mum"}]})");
    const entt::entity kid = named(scene, "Kid"), mum = named(scene, "Mum");
    check(scene.idOf(kid) && scene.idOf(mum), "format-1 scenes get ids on load");
    check(hierarchy::parentOf(scene.registry(), kid) == mum, "format-1 parent indices become id links");

    // Format-1 prefab / clipboard text was sometimes one bare entity object.
    const entt::entity bare = scene_io::instantiate(scene, R"({"Tag":"Bare","Transform":{"position":[1,2,3]}})");
    check(scene.registry().get<Tag>(bare).name == "Bare" && scene.registry().get<TransformComponent>(bare).position.y == 2.0f,
          "a bare format-1 entity still instantiates");

    check(throws([&] { scene_io::fromJson(scene, R"({"version":99,"entities":[]})"); }), "files from a newer engine are refused");

    json doc = {{"version", 1}};
    check(throws([&] { upgrade(doc, {}, 3, "thing"); }), "a gap in the upgrade chain is an error, not a silent skip");
    constexpr Migration steps[] = {{1, [](json& d) { d["a"] = 1; }}, {2, [](json& d) { d["b"] = d["a"].get<int>() + 1; }}};
    json old = json::object();
    check(upgrade(old, steps, 3, "thing") == 1 && old["b"] == 2 && old["version"] == 3, "upgrade steps run in order from the file's version");
}

void inputs() {
    bool allNames = true;
    for (const std::string_view name : controlNames()) {
        const auto c = parseControl(name);
        allNames &= c && controlName(*c) == name;
    }
    check(allNames && controlNames().size() > 60, "every control name parses and prints back the same");
    check(parseControl("SPACE") == parseControl("space") && parseControl("esc") == parseControl("escape"), "names ignore case and accept aliases");
    check(!parseControl("pad_q") && !parseControl("f13") && !parseControl(""), "unknown names are rejected");

    InputMap map;
    for (const char* c : {"w", "up", "pad_ly-"}) map.bind("Forward", *parseControl(c));
    map.bind("jump", *parseControl("space"));
    check(!map.bind("FORWARD", *parseControl("w")) && map.find("forward")->controls.size() == 3, "binding twice is a no-op; action names ignore case");

    Input input;
    input.setMap(map);
    const auto w = *parseControl("w"), space = *parseControl("space");
    InputFrame f;
    f.axes[GAMEPAD_AXIS_LEFT_Y] = -0.3f; // stick a bit forward
    input.setStep(f);
    check(std::abs(input.value("forward") - 0.3f) < 1e-6f && !input.down("forward"), "a half-axis gives analog strength below the threshold");
    f.down.set(w.code);
    input.setStep(f);
    check(input.value("forward") == 1.0f && input.down("forward"), "the strongest control wins (no adding up past 1)");

    f = {};
    f.prevAxes[GAMEPAD_AXIS_LEFT_Y] = -0.2f;
    f.axes[GAMEPAD_AXIS_LEFT_Y] = -0.9f;
    input.setStep(f);
    check(input.pressed("forward") && !input.released("forward"), "a half-axis 'presses' when it crosses half way");

    f = {};
    f.pressed.set(space.code); // tapped and let go between two steps: not down, but pressed and released
    f.released.set(space.code);
    input.setStep(f);
    check(input.pressed("jump") && input.released("jump") && !input.down("jump"), "a tap shorter than a step still counts once");
    input.setStep({});
    check(!input.pressed("jump"), "...and only in that step");

    input.bind("jump", *parseControl("pad_a"));
    check(input.map().find("jump")->controls.size() == 2, "runtime bind adds to the map");
    input.setMap(map);
    check(input.map().find("jump")->controls.size() == 1, "setMap drops runtime binds (each Play starts from the project's)");
    check(input.value("nothing") == 0.0f && !input.pressed("nothing"), "unbound actions are simply off");
}

void players() {
    using D = PlayerDevices;
    const auto one = Input::autoAssign(1, 0b0011);
    check(one[0] == D{true, 0b0011}, "one player gets the keyboard, mouse and every gamepad");
    const auto twoOnePad = Input::autoAssign(2, 0b0001);
    check(twoOnePad[0] == D{true, 0} && twoOnePad[1] == D{false, 0b0001}, "two players, one pad: keyboard for one, the pad for two");
    const auto twoTwoPads = Input::autoAssign(2, 0b0011);
    check(twoTwoPads[0] == D{true, 0b0001} && twoTwoPads[1] == D{false, 0b0010}, "a pad each: player one keeps the keyboard too");
    const auto gaps = Input::autoAssign(3, 0b0101);
    check(gaps[1] == D{false, 0b0001} && gaps[2] == D{false, 0b0100}, "pads go out in order, skipping empty ports");
    const auto waiting = Input::autoAssign(4, 0);
    check(waiting[1] == D{} && waiting[3] == D{}, "players without a device wait for one");

    InputMap map;
    for (const char* c : {"space", "pad_a"}) map.bind("jump", *parseControl(c));
    Input input;
    input.setMap(map);
    input.setPlayers(2);
    DeviceState s;
    s.connected = 0b0001;
    s.keysMouse.set(KEY_SPACE);
    s.mouseDelta = {5, 0};
    input.process(s);
    input.beginStep();
    check(input.devices(1) == D{false, 0b0001}, "plugging a pad in hands it out");
    check(input.pressed("jump", 0) && !input.pressed("jump", 1), "the keyboard only drives its player");
    check(input.step(0).mouseDelta.x == 5 && input.step(1).mouseDelta.x == 0, "mouse movement goes to the keyboard player");
    s.keysMouse.reset();
    s.padButtons[0].set(GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
    input.process(s);
    input.beginStep();
    check(input.pressed("jump", 1) && !input.down("jump", 0), "the pad drives player two, with the same bindings");
    check(!input.down("jump", 3) && input.step(7).down.none(), "players past the count (or out of range) are silent");

    input.setBlocked(true);
    s.padButtons[0].reset();
    input.process(s);
    s.padButtons[0].set(GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
    input.process(s);
    input.beginStep();
    check(input.pressed("jump", 1), "while the UI has keyboard & mouse, gamepads still reach the game (they never drive the UI)");
    s.padButtons[0].reset();
    s.keysMouse.set(KEY_SPACE);
    s.mouseDelta = {7, 0};
    input.process(s);
    input.beginStep();
    check(!input.down("jump", 0) && !input.pressed("jump", 0) && input.step(0).mouseDelta.x == 0, "...but the keyboard player gets no keys or mouse");
    input.setBlocked(false);
    s.mouseDelta = {};
    input.process(s);
    input.beginStep();
    check(input.down("jump", 0) && !input.pressed("jump", 0), "a key held out of the UI is down, not a fresh press");
    s.keysMouse.reset();
    input.process(s);

    input.setDevices(1, {});
    s.connected = 0b0011;
    input.process(s);
    check(input.devices(1) == D{}, "hand-picked devices aren't reassigned on hot-plug");
    input.autoDevices();
    check(input.devices(1) == D{false, 0b0010}, "...until automatic assignment is back on");

    AssetManager assets{{}};
    Scene scene(assets);
    const entt::entity root = scene.create("P2");
    const entt::entity child = scene.create("Camera");
    const entt::entity loose = scene.create("Prop");
    scene.registry().emplace<Parent>(child, root);
    scene.registry().emplace<Owner>(root, PlayerId{1});
    scene.registry().emplace<PlanarReflection>(loose, PlanarReflection{0.6f, 0.05f});
    check(hierarchy::ownerOf(scene.registry(), child) == 1 && hierarchy::ownerOf(scene.registry(), loose) == kAnyPlayer,
          "ownership is inherited down the tree; unowned means shared");
    const std::string text = scene_io::toJson(scene);
    const EntityId cameraId = scene.idOf(child); // handles don't survive a reload; ids do
    check(json::parse(text)["entities"][0]["Owner"]["player"] == 2, "files count players from 1");
    scene_io::fromJson(scene, text);
    check(hierarchy::ownerOf(scene.registry(), scene.find(cameraId)) == 1, "ownership round-trips (and is still inherited)");
    const auto mirrors = scene.registry().view<const PlanarReflection>();
    check(mirrors.size() == 1 && mirrors.get<const PlanarReflection>(mirrors.front()).strength == 0.6f &&
              mirrors.get<const PlanarReflection>(mirrors.front()).distortion == 0.05f,
          "PlanarReflection round-trips");
}

void splitScreen() {
    // ---- shared input and joining ----
    InputMap map;
    for (const char* c : {"space", "pad_a"}) map.bind("jump", *parseControl(c));
    Input input;
    input.setMap(map);
    input.setPlayers(2);
    DeviceState s;
    s.connected = 0b0011;
    s.padButtons[1].set(GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
    input.process(s);
    input.beginStep();
    check(input.pressed("jump", 1) && !input.pressed("jump", 0) && input.pressed("jump", kAnyPlayer), "shared input hears any player");

    Input join;
    join.setMap(map);
    join.setPlayers(1); // player one: keyboard + both pads
    join.setJoining(4);
    DeviceState d;
    d.connected = 0b0011;
    join.process(d);
    d.padButtons[1].set(GAMEPAD_BUTTON_MIDDLE_RIGHT); // Start on pad 2
    d.padButtons[1].set(GAMEPAD_BUTTON_RIGHT_FACE_DOWN); // ...while holding A
    join.process(d);
    const auto joins = join.takeJoins();
    check(joins == std::vector<PlayerId>{1} && join.players() == 2, "Start on a spare pad adds a player");
    check(join.devices(0) == PlayerDevices{true, 0b0001} && join.devices(1) == PlayerDevices{false, 0b0010}, "...who takes that pad from player one");
    join.beginStep();
    check(!join.pressed("jump", 1), "the button held while joining isn't the new player's first press");
    join.process(d);
    check(join.takeJoins().empty(), "holding Start doesn't join again");
    d.padButtons[1].reset();
    join.process(d);
    d.padButtons[1].set(GAMEPAD_BUTTON_MIDDLE_RIGHT);
    join.process(d);
    check(join.takeJoins().empty() && join.players() == 2, "a player's only device never leaves them");
    d.padButtons[0].set(GAMEPAD_BUTTON_MIDDLE_RIGHT);
    join.process(d);
    check(join.players() == 3 && join.devices(0) == PlayerDevices{true, 0} && join.devices(2) == PlayerDevices{false, 0b0001},
          "pad 1 splits off too: player one keeps the keyboard");
    Input kb;
    kb.setPlayers(1);
    kb.setDevices(0, {false, 0b0001});
    kb.setJoining(2);
    DeviceState k;
    k.connected = 0b0001;
    kb.process(k);
    k.keysMouse.set(KEY_ENTER);
    kb.process(k);
    check(kb.takeJoins() == std::vector<PlayerId>{1} && kb.devices(1) == PlayerDevices{true, 0}, "Enter on a free keyboard joins");
    {
        Input a; // the defaults: A / X / Start
        a.setPlayers(1);
        a.setJoining(4);
        DeviceState pd;
        pd.connected = 0b0011;
        a.process(pd);
        pd.padButtons[0].set(GAMEPAD_BUTTON_RIGHT_FACE_DOWN); // A on a pad player one hasn't touched
        a.process(pd);
        check(a.takeJoins() == std::vector<PlayerId>{1} && a.devices(1) == PlayerDevices{false, 0b0001}, "A on a fresh pad joins");
        pd.padButtons[0].reset();
        pd.padAxes[1][GAMEPAD_AXIS_LEFT_X] = 1.0f; // player one plays with pad 2...
        a.process(pd);
        pd.padAxes[1] = {};
        a.process(pd);
        pd.padButtons[1].set(GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
        a.process(pd);
        check(a.takeJoins().empty() && a.devices(0) == PlayerDevices{true, 0b0010}, "...but on a pad player one has played with, A is theirs (a jump, not a join)");
    }

    // ---- layouts ----
    bool tiled = true;
    for (int n = 1; n <= kMaxPlayers; ++n)
        for (const SplitLayout layout : {SplitLayout::SideBySide, SplitLayout::Stacked}) {
            const auto r = splitViews(n, 1281, 721, layout);
            float area = 0;
            for (int i = 0; i < n; ++i) area += r[static_cast<size_t>(i)].width * r[static_cast<size_t>(i)].height;
            for (int i = 0; i < n; ++i)
                for (int j = i + 1; j < n; ++j) tiled &= !CheckCollisionRecs(r[static_cast<size_t>(i)], r[static_cast<size_t>(j)]) ||
                                                        GetCollisionRec(r[static_cast<size_t>(i)], r[static_cast<size_t>(j)]).width == 0 ||
                                                        GetCollisionRec(r[static_cast<size_t>(i)], r[static_cast<size_t>(j)]).height == 0;
            tiled &= area == 1281.0f * 721.0f;
        }
    check(tiled, "split views tile the screen exactly for 1-4 players, both layouts");
    const auto side = splitViews(2, 100, 50, SplitLayout::SideBySide), stacked = splitViews(2, 100, 50, SplitLayout::Stacked);
    check(side[1].x == 50 && side[1].height == 50 && stacked[1].y == 25 && stacked[1].width == 100, "side by side / stacked");

    // ---- split-screen GI groups (join 3 m, leave 4.5 m from the group's middle) ----
    const auto groups = [](std::initializer_list<Vector3> at, std::array<int, kMaxPlayers> previous) {
        const std::vector<Vector3> v(at);
        return giGroups(v, previous, 3.0f, 4.5f);
    };
    constexpr std::array<int, kMaxPlayers> none{-1, -1, -1, -1};
    const auto together = groups({{0, 0, 0}, {5, 0, 0}}, none);
    check(together[0] == 0 && together[1] == 0, "players 5 m apart share a GI");
    check(groups({{0, 0, 0}, {8, 0, 0}}, together)[1] == 0, "...and still do at 8 m (they only part past the leave distance)");
    const auto apart = groups({{0, 0, 0}, {10, 0, 0}}, together);
    check(apart[0] == 0 && apart[1] == 1, "at 10 m they get one each");
    check(groups({{0, 0, 0}, {8, 0, 0}}, apart)[1] == 1, "...and don't merge again at 8 m");
    check(groups({{0, 0, 0}, {5, 0, 0}}, apart)[1] == 0, "...but do once they're close again");
    const auto pairs = groups({{0, 0, 0}, {30, 0, 0}, {1, 0, 1}, {31, 0, 0}}, none);
    check(pairs == std::array<int, kMaxPlayers>{0, 1, 0, 1}, "four players in two pairs: two GIs, numbered by first view");

    // ---- cameras and a session ----
    const auto dir = std::filesystem::temp_directory_path() / "eng_split_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "prefabs");
    std::filesystem::create_directories(dir / "scripts");
    std::ofstream(dir / "prefabs" / "Hero.prefab.json")
        << R"({"version":2,"entities":[{"Id":"0000000000000001","Tag":"Hero","Script":{"path":"tag.swag"}},{"Id":"0000000000000002","Tag":"Eyes","Parent":"0000000000000001","Camera":{"fov":70,"primary":true}}]})";
    std::ofstream(dir / "scripts" / "tag.swag") << R"(when tick
    hud.text("me", 0, 0, 10, white)
    numbers = [:]
    foreach p in world.players
        numbers[p.player] = p.name
    save.set("inv", ["gold": me.player, "tags": [1, 2], "tint": red])
    got = save.get("inv", null)
    hud.text("players {numbers} saved {got}", 0, 0, 10, white)
    hud.player = 0
    hud.text("all", 0, 0, 10, white)
)";
    AssetManager assets{dir};
    Scene scene(assets);
    const entt::entity sharedCam = scene.create("Overview");
    scene.registry().emplace<CameraComponent>(sharedCam, CameraComponent{40, true});
    const entt::entity startAny = scene.create("Start");
    scene.registry().get<TransformComponent>(startAny).position = {1, 0, 0};
    scene.registry().emplace<PlayerStart>(startAny);
    const entt::entity startTwo = scene.create("Start P2");
    scene.registry().get<TransformComponent>(startTwo).position = {2, 0, 0};
    scene.registry().emplace<PlayerStart>(startTwo, PlayerId{1});
    scene.world().playerPrefab = "Hero";

    std::vector<PlayerId> joinedInCpp;
    static std::vector<PlayerId>* sink = nullptr;
    sink = &joinedInCpp;
    game::registry().addSystem({"recordJoin", game::Phase::Join, [](game::Context& c) { sink->push_back(c.player); }});
    AudioEngine audio(AudioEngine::Output::Offline);
    Input players;
    ScriptSystem scripts(dir, players, audio);
    GameSession session(scene, scripts, players);
    ProjectSettings settings;
    settings.localPlayers = 2;
    scene.setSimulating(true);
    session.start(settings);
    for (int i = 0; i < 3; ++i) session.fixedUpdate(1.0f / 60.0f);
    const entt::entity h1 = session.character(0), h2 = session.character(1);
    check(h1 != entt::null && h2 != entt::null && h1 != h2, "every starting player joins and gets the level's player prefab");
    check(hierarchy::ownerOf(scene.registry(), h1) == 0 && hierarchy::ownerOf(scene.registry(), h2) == 1, "...owned by them");
    check(scene.registry().get<TransformComponent>(h2).position.x == 2 && scene.registry().get<TransformComponent>(h1).position.x == 1,
          "...at their own PlayerStart, else one for anyone");
    check(joinedInCpp == std::vector<PlayerId>{0, 1}, "C++ Join systems hear each player, one per tick");
    std::set<int> mine, all;
    std::set<std::string> reports;
    for (const HudCommand& c : scripts.hud())
        if (c.text.starts_with("players ")) reports.insert(c.text);
        else (c.text == "me" ? mine : all).insert(c.player);
    check(reports == std::set<std::string>{"players [1: Hero, 2: Hero] saved [\"gold\": 1, \"tags\": [1, 2], \"tint\": red]",
                                           "players [1: Hero, 2: Hero] saved [\"gold\": 2, \"tags\": [1, 2], \"tint\": red]"},
          "world.players is an array of characters; save keeps maps, arrays and colors (through JSON)");
    check(mine == std::set<int>{0, 1}, "a script's hud (and input) belongs to its entity's player, not to everyone");
    check(all == std::set<int>{kAnyPlayer}, "hud.player = 0 sends the next hud calls across the whole screen (and each tick starts over)");
    const auto cam1 = playerCamera(scene, 1, 1.0f), shared = playerCamera(scene, kAnyPlayer, 1.0f);
    check(cam1 && cam1->fovy == 70 && shared && shared->fovy == 40, "each player looks through their own camera; a shared view through the shared one");
    session.stop();
    const auto savePath = dir.parent_path() / ".engine" / "save.json"; // written when the game stops
    std::ifstream saveFile(savePath);
    const json saved = json::parse(saveFile, nullptr, false);
    check(!saved.is_discarded() && saved["inv"]["map"][1] == json::parse(R"(["tags", [1, 2]])") && saved["inv"]["map"][2][1].contains("color"),
          "a saved map keeps its order and key types on disk: {\"map\": [[key, value], ...]}");
    saveFile.close();
    std::filesystem::remove(savePath);
    std::filesystem::remove_all(dir);
}

void gameCode() {
    auto& registry = game::registry();
    check(registry.component("Probe") != nullptr, "ENGINE_COMPONENT registers the type");
    bool allReserved = true;
    for (const char* n : {"Tag", "Transform", "MeshRenderer", "RigidBody", "Collider", "Script", "Camera", "CameraArm", "Id", "Parent"})
        allReserved &= game::Registry::reserved(n);
    check(allReserved && !registry.addComponent<Imposter>() && !registry.addComponent<Probe>(), "built-in and taken names are refused");

    AssetManager assets{{}};
    Scene scene(assets);
    const entt::entity a = scene.create("A");
    const entt::entity b = scene.create("B");
    scene.registry().emplace<Parent>(b, a);
    Probe& p = scene.registry().emplace<Probe>(b);
    scene.registry().emplace<Marker>(a);
    p = {true, 7, -1.5f, "hello", {3, 4}, {5, 6, 7}, Color{1, 2, 3, 4}, Mood::Sleepy, {scene.idOf(a)}};

    const std::string text = scene_io::toJson(scene);
    const json saved = json::parse(text);
    const json& probeJson = saved["entities"][1]["Probe"];
    check(probeJson["mood"] == "sleepy" && probeJson["friendOf"] == scene.idOf(a).str(), "enums save by name, references by id");
    scene_io::fromJson(scene, text);
    const auto* q = scene.registry().try_get<Probe>(scene.find(scene.idOf(b)));
    check(q && q->flag && q->count == 7 && q->speed == -1.5f && q->label == "hello" && q->size.y == 4 && q->offset.z == 7 &&
              q->tint.a == 4 && q->mood == Mood::Sleepy && q->friendOf.id == scene.idOf(a),
          "every field type round-trips");
    check(scene_io::toJson(scene) == text, "game components keep save -> load -> save byte-identical");
    check(scene.registry().all_of<Marker>(scene.find(scene.idOf(a))) && saved["entities"][0]["Marker"] == json::object(), "tag components round-trip");

    // A prefab whose child points at its root: each instance's child points at its own root.
    const entt::entity copy = scene_io::instantiate(scene, scene_io::entityToJson(scene, scene.find(scene.idOf(a))));
    const auto tree = hierarchy::subtree(scene.registry(), copy);
    const auto* cp = tree.size() == 2 ? scene.registry().try_get<Probe>(tree[1]) : nullptr;
    check(cp && cp->friendOf.id == scene.idOf(copy), "references inside a copied prefab follow the copy");

    // Missing / mistyped fields keep defaults; components nobody here knows are kept as they are.
    scene_io::fromJson(scene, R"({"version":2,"entities":[{"Id":"00000000000000aa","Tag":"X",
        "Probe":{"count":"lots","speed":9},"Mystery":{"answer":42,"list":[1,2]}}]})");
    const entt::entity x = scene.find(EntityId{0xaa});
    const auto* px = scene.registry().try_get<Probe>(x);
    check(px && px->count == 1 && px->speed == 9.0f && px->label == "probe", "missing or mistyped fields keep their defaults");
    const json again = json::parse(scene_io::toJson(scene));
    check(again["entities"][0]["Mystery"] == json::parse(R"({"answer":42,"list":[1,2]})"), "unknown components survive load and save unchanged");

    Input input;
    game::Context ctx{scene, input, 0.016f};
    game::run(game::Phase::Start, ctx); // a fresh "Play": earlier tests may have switched systems off
    ran.clear();
    game::run(game::Phase::Tick, ctx);
    check(ran == std::vector<std::string>{"first", "second"}, "systems run in order");
    game::run(game::Phase::PhysicsStep, ctx);
    game::run(game::Phase::PhysicsStep, ctx);
    check(std::ranges::count(ran, "thrower") == 1, "a system that throws is switched off...");
    game::run(game::Phase::Start, ctx);
    game::run(game::Phase::PhysicsStep, ctx);
    check(std::ranges::count(ran, "thrower") == 2, "...until the next Play");
}

} // namespace

/// The asset pickers' catalog: what's listed, how it's keyed and ordered, search and slot filters.
void assetCatalog() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "asset_catalog_test";
    fs::remove_all(root);
    const fs::path project = root / "assets", engine = root / "content";
    for (const char* f : {"textures/Rock_Normal.png", "textures/rock_albedo.jpg", "models/tree.glb", "scripts/door.swag", "scripts/ai/guard.swag",
                          ".cache/thumb.png", "materials/Stone.mat.json", "readme.txt"}) {
        fs::create_directories((project / f).parent_path());
        std::ofstream(project / f) << "x";
    }
    for (const char* f : {"textures/white.png", "materials/MasterLit.material.glsl"}) {
        fs::create_directories((engine / f).parent_path());
        std::ofstream(engine / f) << "x";
    }
    const auto all = editor::scanAssets(project, engine);
    std::vector<std::string> keys;
    for (const auto& e : all) keys.push_back(e.key);
    const auto has = [&](std::string_view k) { return std::ranges::find(keys, k) != keys.end(); };
    check(all.size() == 8, "every asset is listed; hidden folders and unknown files aren't");
    check(has("textures/Rock_Normal.png") && has("scripts/ai/guard.swag") && has("engine:textures/white.png") && !has(".cache/thumb.png"),
          "keys are paths under assets/ (forward slashes) or engine:...");
    check(!all.front().engine && all.back().engine, "project assets come before engine content");

    check(editor::searchMatches("textures/Rock_Normal.png", "rock norm"), "search: every word must appear, any case");
    check(!editor::searchMatches("textures/Rock_Normal.png", "rock alb") && editor::searchMatches("anything", ""), "...and a missing word rules it out");

    static constexpr AssetKind kPictures[]{AssetKind::Picture}, kScripts[]{AssetKind::Script};
    const auto count = [&](std::span<const AssetKind> kinds, std::string_view under, bool engineToo) {
        return std::ranges::count_if(all, [&](const editor::AssetEntry& e) { return editor::fitsSlot(e, kinds, under, engineToo); });
    };
    check(count(kPictures, "", false) == 2 && count(kPictures, "", true) == 3, "image slots list images; engine ones only with the toggle");
    check(count(kScripts, "scripts/ai/", false) == 1, "a slot can be limited to a folder");
    fs::remove_all(root);
}

/// What the editor's multi-select builds on: several trees in one clipboard document, one
/// component read and written as JSON, and a component's defaults.
void editorPieces() {
    AssetManager assets{{}};
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity a = scene.create("A"), b = scene.create("B"), kid = scene.create("Kid"), lone = scene.create("Lone");
    reg.emplace<Parent>(kid, a);
    reg.get<TransformComponent>(b).position = {1, 2, 3};

    // a's subtree, b, and kid again (it's under a: copied once, with a).
    const std::vector<entt::entity> picked{a, b, kid};
    const std::string doc = scene_io::entitiesToJson(scene, picked);
    check(json::parse(doc)["entities"].size() == 3, "copying several entities writes each tree once (a child picked with its parent isn't doubled)");
    const auto roots = scene_io::instantiateAll(scene, doc);
    check(roots.size() == 2 && reg.get<Tag>(roots[0]).name == "A" && reg.get<Tag>(roots[1]).name == "B" &&
              hierarchy::subtree(reg, roots[0]).size() == 2 && reg.get<TransformComponent>(roots[1]).position.y == 2.0f,
          "pasting them makes every tree again, roots in order");
    check(scene.idOf(roots[1]) != scene.idOf(b), "...with fresh ids");
    check(scene_io::instantiateAll(scene, scene_io::entityToJson(scene, lone)).size() == 1, "a single entity's copy pastes the same way");

    // One component as JSON.
    const std::string t = scene_io::componentToJson(scene, b, "Transform");
    check(json::parse(t)["position"] == json::parse("[1.0, 2.0, 3.0]"), "a component reads out as its saved JSON");
    json j = json::parse(t);
    j["position"][1] = 9.0;
    check(scene_io::componentFromJson(scene, lone, "Transform", j.dump()) && reg.get<TransformComponent>(lone).position.y == 9.0f &&
              reg.get<TransformComponent>(lone).position.x == 1.0f,
          "...and writes back into another entity");
    check(!scene_io::componentFromJson(scene, lone, "RigidBody", "{}") && scene_io::componentToJson(scene, lone, "RigidBody").empty(),
          "an entity without the component is left alone");
    check(scene_io::componentFromJson(scene, lone, "Tag", R"("Renamed")") && reg.get<Tag>(lone).name == "Renamed" &&
              !scene_io::componentFromJson(scene, lone, "Tag", R"({"x": 1})") && reg.get<Tag>(lone).name == "Renamed",
          "a name (Tag) round-trips; JSON of the wrong shape changes nothing");
    check(json::parse(scene_io::defaultComponentJson(scene, "RigidBody"))["friction"].is_number() &&
              scene_io::defaultComponentJson(scene, "NoSuchThing").empty(),
          "defaults come from a fresh component");
    reg.emplace<Probe>(lone).count = 5;
    check(json::parse(scene_io::componentToJson(scene, lone, "Probe"))["count"] == 5 &&
              scene_io::componentFromJson(scene, lone, "Probe", R"({"count": 8})") && reg.get<Probe>(lone).count == 8,
          "C++ game components work the same way");
}

/// Debug drawing: shapes last one game tick unless given a duration; channels; the `debug` script
/// device (style lasts one script tick); "Debug only" visibility round-trips and stays out of GI.
void debugDrawing() {
    DebugDraw d;
    if constexpr (DebugDraw::kEnabled) {
    d.line({0, 0, 0}, {1, 0, 0});
    d.sphere({0, 0, 0}, 1, {.duration = 0.1f, .channel = "ai"});
    d.text({0, 1, 0}, "hp 3", {.channel = "combat"});
    for (int i = 0; i < 40; ++i) d.point({0, 0, 0}, {.channel = TextFormat("ch%d", i)}); // the list grows (reallocates) as shapes come in
    check(d.size() == 43 && d.channels().size() == 42 && d.channels()[0] == "ai" && d.channels()[41] == "ch39",
          "shapes are kept, and channels listed as they're used");
    d.beginStep(1 / 60.0f);
    check(d.size() == 1, "the next tick: one-tick shapes are gone, timed ones stay");
    d.clear();
    d.sphere({0, 0, 0}, 1, {.duration = 0.1f, .channel = "ai"});
    d.beginStep(1 / 60.0f);
    for (int i = 0; i < 6; ++i) d.beginStep(1 / 60.0f);
    check(d.size() == 1, "...for their duration (0.1 s = 6 ticks)");
    d.beginStep(1 / 60.0f);
    check(d.size() == 0, "...then go too");
    for (int i = 0; i < 70000; ++i) d.point({0, 0, 0}, {.duration = 10});
    check(d.size() <= 65536, "a runaway loop can't keep piling up shapes (the oldest go)");
    }

    // From a script.
    const auto dir = std::filesystem::temp_directory_path() / "eng_debug_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "scripts");
    std::ofstream(dir / "scripts" / "dbg.swag") << R"(when tick
    debug.line(0, 0, 0, 1, 2, 3, red)
    debug.channel = "ai"
    debug.duration = 2
    debug.onTop = true
    debug.arrow(0, 0, 0, 0, 1, 0, green)
    debug.sphere(me.x, me.y, me.z, 1.5, yellow)
    debug.box(0, 0, 0, 1, 1, 1, blue)
    debug.point(1, 1, 1, white)
    debug.text("speed {me.x}", 0, 2, 0, white)
    hud.text("available {debug.available} channel {debug.channel}", 0, 0, 10, white)
    me.visibleTo = "debug"
)";
    AssetManager assets{dir};
    Scene scene(assets);
    const entt::entity e = scene.create("Bot");
    scene.registry().emplace<Script>(e, Script{"dbg.swag", {}});
    scene.registry().emplace<MeshRenderer>(e, MeshRenderer{{}, WHITE, "", true});
    AudioEngine audio(AudioEngine::Output::Offline);
    Input players;
    ScriptSystem scripts(dir, players, audio);
    GameSession session(scene, scripts, players);
    scene.setSimulating(true);
    session.start(ProjectSettings{});
    session.fixedUpdate(1.0f / 60.0f); // scripts start
    session.fixedUpdate(1.0f / 60.0f); // their first tick
    std::string report;
    for (const HudCommand& c : scripts.hud()) report = c.text;
    std::printf("     %zu shapes, channels %zu, \"%s\"; errors %u\n", scene.debug().size(), scene.debug().channels().size(), report.c_str(),
                scripts.errorCount());
    check(scripts.errorCount() == 0 && scene.debug().size() == (DebugDraw::kEnabled ? 6u : 0u) &&
              scene.debug().channels().size() == (DebugDraw::kEnabled ? 1u : 0u),
          "scripts draw lines, arrows, spheres, boxes, points and labels (debug.channel names them)");
    check(report == (DebugDraw::kEnabled ? "available true channel ai" : "available false channel ai"), "debug.available says whether this build draws");
    for (int i = 0; i < 3; ++i) session.fixedUpdate(1.0f / 60.0f);
    check(scene.debug().size() == (DebugDraw::kEnabled ? 1u + 5u * 4u : 0u),
          "each tick the one-tick line is replaced and the 2 s shapes pile up (the style resets every tick)");
    check(scene.registry().get<MeshRenderer>(e).visibleTo == Visibility::Debug, "me.visibleTo = \"debug\"");
    session.stop();

    const std::string saved = scene_io::toJson(scene);
    check(saved.find("\"visibleTo\": \"debug\"") != std::string::npos, "\"Debug only\" is saved...");
    // (Loading it back is in render_tests: meshes need a GL context.)
}


void scriptDevices() {
    const auto dir = std::filesystem::temp_directory_path() / "eng_script_devices";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "scripts");
    std::ofstream(dir / "scripts" / "door.swag") << R"(event opened(Entity by)
isOpen is false

Entity open(Entity by)
    if isOpen
        return null
    isOpen = true
    emit opened(by)
    return by

bool getIsOpen()
    return isOpen
)";
    std::ofstream(dir / "scripts" / "lever.swag") << R"(arg Door door
on begin
    who is door.open(me)
    again is door.open(me)
    found is find("Front Door")
    print "opened by {who}, again {again}, open {door.isOpen}, found {found}"
when door.opened(by)
    print "heard {door} opened by {by}"
when world.playerJoined(n)
    print "player {n} joined"
)";
    std::ofstream(dir / "scripts" / "ball.swag") << R"(when me.hit(other)
    print "ball hit {other}"
)";
    AssetManager assets{dir};
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity door = scene.create("Front Door");
    reg.emplace<Script>(door, Script{"door.swag", {}});
    const entt::entity lever = scene.create("Lever");
    reg.emplace<Script>(lever, Script{"lever.swag", {{"door", EntityRef{scene.idOf(door)}}}});
    const entt::entity floor = scene.create("Floor");
    reg.emplace<RigidBody>(floor, RigidBody{.type = BodyType::Static});
    reg.emplace<Collider>(floor, Collider{.halfExtents = {20, 0.5f, 20}});
    const auto dropAt = [&](const char* name, float x, bool listens) {
        const entt::entity e = scene.create(name);
        reg.get<TransformComponent>(e).position = {x, 2, 0};
        reg.emplace<RigidBody>(e);
        reg.emplace<Collider>(e);
        if (listens) reg.emplace<Script>(e, Script{"ball.swag", {}});
        return e;
    };
    const entt::entity ball = dropAt("Ball", 0, true), crate = dropAt("Crate", 5, false);

    AudioEngine audio(AudioEngine::Output::Offline);
    Input players;
    ScriptSystem scripts(dir, players, audio);
    scene.setSimulating(true);
    scripts.start(scene);
    size_t contacts = 0;
    bool crateReported = false;
    for (int i = 0; i < 90; ++i) {
        scene.fixedUpdate(1.0f / 60.0f);
        for (const BodyPair& p : scene.physics().contactsBegan()) {
            ++contacts;
            crateReported |= p.a == entt::to_integral(crate) || p.b == entt::to_integral(crate);
        }
        scripts.fixedUpdate(1.0f / 60.0f);
    }
    scripts.playerJoined(1);
    scripts.fixedUpdate(1.0f / 60.0f);
    std::set<std::string> said;
    for (const ScriptMessage& m : scripts.messages()) {
        said.insert(m.text);
        if (m.kind != ScriptMessage::Kind::Info) std::printf("     %s: %s\n", m.file.c_str(), m.text.c_str());
    }
    check(said.contains("opened by Lever, again null, open true, found Front Door"),
          "an entity arg reaches another script's entity: door.open(me) runs its function now and returns who; getters, find(name)");
    check(said.contains("heard Front Door opened by Lever"), "emit opened(by) reaches `when door.opened(by)` with the value");
    check(said.contains("ball hit Floor"), "physics events carry the other entity: when me.hit(other)");
    check(said.contains("player 2 joined"), "when world.playerJoined(n): the number comes with it");
    check(reg.all_of<ContactEvents>(ball) && !reg.all_of<ContactEvents>(crate) && !reg.all_of<ContactEvents>(floor) && contacts > 0 && !crateReported,
          "only bodies someone listens to report contacts (the crate landing nearby costs nothing)");
    check(scripts.errorCount() == 0, "...with no script errors");
    scripts.stop();
    check(!reg.all_of<ContactEvents>(ball), "Stop takes the listening marks off");

    // Entity args are saved by id and follow their entities into copies (prefab instances, pastes)
    const std::string saved = scene_io::toJson(scene);
    check(saved.find("\"door\": {\n") != std::string::npos || saved.find("\"entity\": \"" + scene.idOf(door).str() + "\"") != std::string::npos,
          "an entity arg is saved as {\"entity\": id}");
    Scene copy(assets);
    scene_io::fromJson(copy, saved);
    const auto* loaded = copy.registry().try_get<Script>(copy.find(scene.idOf(lever)));
    check(loaded && std::get<EntityRef>(loaded->args.at("door")).id == scene.idOf(door), "...and loads back");
    const std::string prefab = R"({"version":2,"entities":[{"Id":"00000000000000d1","Tag":"Door","Script":{"path":"door.swag"}},
        {"Id":"00000000000000a1","Tag":"Lever","Script":{"path":"lever.swag","args":{"door":{"entity":"00000000000000d1"}}}}]})";
    const auto a = scene_io::instantiateAll(copy, prefab), b = scene_io::instantiateAll(copy, prefab);
    const auto argOf = [&](entt::entity e) { return std::get<EntityRef>(copy.registry().get<Script>(e).args.at("door")).id; };
    check(a.size() == 2 && b.size() == 2 && argOf(a[1]) == copy.idOf(a[0]) && argOf(b[1]) == copy.idOf(b[0]) && argOf(a[1]) != argOf(b[1]),
          "each prefab copy's lever points at its own door");
    check(ScriptSystem::typeName("enemies/door_heavy.swag") == "DoorHeavy" && ScriptSystem::typeName("door.swag") == "Door", "script type names");
    std::filesystem::remove_all(dir);

#ifdef ENGINE_DEMO_ASSETS
    ScriptSystem demo(ENGINE_DEMO_ASSETS, players, audio);
    size_t problems = 0, files = 0;
    for (const std::string& file : demo.listScripts()) {
        std::ifstream in(demo.scriptRoot() / file);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        ++files;
        for (const ScriptMessage& m : demo.diagnose(file, text)) {
            std::printf("     %s:%d %s\n", file.c_str(), m.line, m.text.c_str());
            ++problems;
        }
    }
    check(files > 0 && problems == 0, "every Demo script compiles without errors or warnings");

    // The Demo's door and pressure plate, for real: a box dropped on the plate opens the door.
    const auto level = std::filesystem::temp_directory_path() / "eng_door_demo";
    std::filesystem::remove_all(level);
    std::filesystem::create_directories(level / "scripts");
    for (const char* f : {"door.swag", "lever.swag"}) std::filesystem::copy_file(demo.scriptRoot() / f, level / "scripts" / f);
    AssetManager levelAssets{level};
    Scene world(levelAssets);
    auto& wr = world.registry();
    const entt::entity doorE = world.create("Door");
    wr.get<TransformComponent>(doorE).position = {0, 1.5f, -3};
    wr.emplace<RigidBody>(doorE, RigidBody{.type = BodyType::Kinematic});
    wr.emplace<Collider>(doorE);
    wr.emplace<Script>(doorE, Script{"door.swag", {}});
    const entt::entity plate = world.create("Plate");
    wr.get<TransformComponent>(plate).position = {0, 0.15f, 0};
    wr.emplace<RigidBody>(plate, RigidBody{.type = BodyType::Static});
    wr.emplace<Collider>(plate, Collider{.halfExtents = {0.8f, 0.05f, 0.8f}, .trigger = true});
    wr.emplace<Script>(plate, Script{"lever.swag", {{"door", EntityRef{world.idOf(doorE)}}}});
    const entt::entity box = world.create("Box");
    wr.get<TransformComponent>(box).position = {0, 1.0f, 0};
    wr.emplace<RigidBody>(box);
    wr.emplace<Collider>(box, Collider{.halfExtents = {0.3f, 0.3f, 0.3f}});
    ScriptSystem levelScripts(level, players, audio);
    world.setSimulating(true);
    levelScripts.start(world);
    for (int i = 0; i < 120; ++i) {
        world.fixedUpdate(1.0f / 60.0f);
        levelScripts.fixedUpdate(1.0f / 60.0f);
    }
    bool opened = false;
    for (const ScriptMessage& m : levelScripts.messages()) opened |= m.text == "Box opened Door";
    std::printf("     door at y %.2f; errors %u\n", wr.get<TransformComponent>(doorE).position.y, levelScripts.errorCount());
    check(opened && wr.get<TransformComponent>(doorE).position.y > 3.5f && levelScripts.errorCount() == 0,
          "Demo: something entering the plate (when me.enter(other)) calls door.open(other), and the door slides up");
    levelScripts.stop();
    std::filesystem::remove_all(level);
#endif
}

/// Editor commands: one-off Swag against the scene outside Play, with a host's own device (`editor`).
void commands() {
    AssetManager assets{{}};
    Scene scene(assets);
    AudioEngine audio(AudioEngine::Output::Offline);
    Input players;
    ScriptSystem scripts(std::filesystem::temp_directory_path() / "eng_commands_none", players, audio);
    const entt::entity a = scene.create("Crate A"), b = scene.create("Crate B");
    std::vector<EntityRef> selection{EntityRef{scene.idOf(a)}, EntityRef{scene.idOf(b)}};
    std::string placed;
    bool snap = true;
    const CommandDevice editor{"editor",
                               {{"place", {"asset:string"}, "", "Start placing an asset", [&](std::span<const ScriptValue> v, std::string&) -> CommandResult {
                                     placed = std::get<std::string>(v[0]);
                                     return {};
                                 }},
                                {"getSelection", {}, "entities", "", [&](std::span<const ScriptValue>, std::string&) -> CommandResult { return selection; }},
                                {"getSnap", {}, "bool", "", [&](std::span<const ScriptValue>, std::string&) -> CommandResult { return ScriptValue{snap}; }},
                                {"setSnap", {"on:bool"}, "", "", [&](std::span<const ScriptValue> v, std::string&) -> CommandResult {
                                     snap = std::get<bool>(v[0]);
                                     return {};
                                 }},
                                {"fail", {}, "", "", [&](std::span<const ScriptValue>, std::string& err) -> CommandResult {
                                     err = "nope";
                                     return {};
                                 }}}};
    const std::array devices{editor};
    check(scripts.runCommand(scene, "editor.place(\"builtin:wedge\")", devices).ok && placed == "builtin:wedge", "a command calls the host's device");
    check(scripts.runCommand(scene, "world.timeOfDay = 18.5", devices).ok && std::abs(scene.world().sky.timeOfDay - 18.5f) < 1e-4f,
          "world settings from a command (world.timeOfDay)");
    check(scripts.runCommand(scene, "editor.snap = not editor.snap", devices).ok && !snap, "host properties read and write (getSnap/setSnap)");
    check(scripts.runCommand(scene, "foreach e in editor.selection\n    e.y = e.y + 2", devices).ok &&
              scene.registry().get<TransformComponent>(a).position.y == 2.0f && scene.registry().get<TransformComponent>(b).position.y == 2.0f,
          "commands can be several lines: the selection is an array of entities");
    const CommandOutcome bad = scripts.runCommand(scene, "editor.plase(\"x\")", devices);
    check(!bad.ok && !bad.messages.empty() && bad.messages.front().text.find("place") != std::string::npos, "a typo fails with a suggestion");
    check(!scripts.runCommand(scene, "editor.fail()", devices).ok, "a host function can fail the command");
    check(!scripts.checkCommand("world.timeOfDay = ", devices).empty() && scripts.checkCommand("editor.place(\"a\")", devices).empty(),
          "checkCommand reports errors without running");
    { // the default quick menu's items all compile against an editor device with the same functions
        const auto none = [](std::span<const ScriptValue>, std::string&) -> CommandResult { return {}; };
        const CommandDevice fake{"editor",
                                 {{"place", {"asset:string"}, "", "", none},
                                  {"placeScaled", {"asset:string", "x:float", "y:float", "z:float"}, "", "", none},
                                  {"placeVfx", {"effect:string"}, "", "", none},
                                  {"placeLight", {"preset:string"}, "", "", none},
                                  {"dropSelection", {}, "", "", none},
                                  {"getSelection", {}, "entities", "", none},
                                  {"getSnap", {}, "bool", "", none},
                                  {"setSnap", {"on:bool"}, "", "", none}}};
        const std::array fakeDevices{fake};
        bool clean = true;
        for (const QuickMenuSection& sec : QuickMenu::defaults().sections)
            for (const QuickMenuItem& item : sec.items)
                for (const ScriptMessage& m : scripts.checkCommand(item.command, fakeDevices)) {
                    std::printf("     %s: %s\n", item.label.c_str(), m.text.c_str());
                    clean = false;
                }
        check(clean, "every default quick menu item compiles");
    }
    const CommandOutcome printed = scripts.runCommand(scene, "print \"hi {editor.snap}\"", devices);
    check(printed.ok && printed.messages.size() == 1 && printed.messages[0].text == "hi false", "its prints come back with it");
}

#ifdef ENGINE_DEMO_ASSETS
/// The Demo's Devices scene, played headless: the player walks onto each station and it does its thing.
void devicesDemo() {
    const std::filesystem::path src = ENGINE_DEMO_ASSETS, dir = std::filesystem::temp_directory_path() / "eng_devices_demo";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::filesystem::copy(src / "scripts", dir / "scripts", std::filesystem::copy_options::recursive);
    std::filesystem::copy(src / "prefabs", dir / "prefabs", std::filesystem::copy_options::recursive);
    const auto stripMeshes = [](const std::filesystem::path& file) { // meshes need a window; the rest doesn't
        json doc = json::parse(std::ifstream(file));
        for (json& e : doc["entities"]) e.erase("MeshRenderer");
        return doc;
    };
    const std::string prefab = stripMeshes(dir / "prefabs" / "PlateDoor.prefab.json").dump();
    std::ofstream(dir / "prefabs" / "PlateDoor.prefab.json") << prefab;
    AssetManager assets{dir};
    Scene scene(assets);
    scene_io::fromJson(scene, stripMeshes(src / "scenes" / "Devices.scene.json").dump());
    AudioEngine audio(AudioEngine::Output::Offline);
    Input players;
    ScriptSystem scripts(dir, players, audio);
    GameSession session(scene, scripts, players);
    auto& reg = scene.registry();
    const auto named = [&](std::string_view name) {
        for (auto [e, tag] : reg.view<const Tag>().each())
            if (tag.name == name) return e;
        return entt::entity{entt::null};
    };
    const entt::entity hero = named("ThirdPersonPlayer");
    for (auto [e, script] : reg.view<const Script>().each()) // scripts color their meshes: give them unloaded ones
        if (script.path == "switch.swag") reg.emplace<MeshRenderer>(e);
    const auto walkTo = [&](float x, float z, int steps = 30) {
        reg.get<TransformComponent>(hero).position = {x, 1.0f, z};
        scene.syncBodyToTransform(hero);
        for (int i = 0; i < steps; ++i) session.fixedUpdate(1.0f / 60.0f);
    };
    const auto said = [&](std::string_view text) {
        return std::ranges::any_of(scripts.messages(), [&](const ScriptMessage& m) { return m.text.find(text) != std::string::npos; });
    };
    const auto y = [&](std::string_view name) { return reg.get<TransformComponent>(named(name)).position.y; };
    scene.setSimulating(true);
    session.start(ProjectSettings{});
    walkTo(0, 3, 10);

    walkTo(-8, -4, 70);
    check(said("ThirdPersonPlayer opened Plate Door") && y("Plate Door") > 3.5f, "Devices: the pressure plate opens its door and gets back who did it");
    walkTo(-1.6f, -4);
    walkTo(0, 0);
    check(y("Gate Door") < 2.0f, "Devices: one switch isn't enough for the gate");
    walkTo(1.6f, -4, 70);
    check(said("completed the circuit: Gate Door opens") && y("Gate Door") > 3.5f, "Devices: both switches on: the gate hears their events and opens its door");
    walkTo(-1.6f, -4, 70);
    check(y("Gate Door") < 2.0f, "Devices: a switch off again closes it");

    walkTo(5.5f, -2.5f);
    walkTo(8, 0);
    check(said("picked up Gem 2: 2 so far") && y("Vault Door") < 2.0f, "Devices: gems call board.score() and get the total back");
    walkTo(10.5f, -2.5f, 70);
    check(said("vault opened by ThirdPersonPlayer") && y("Vault Door") > 3.5f, "Devices: the announcer hears board.scored(who, total) and opens the vault");

    walkTo(0, 7);
    walkTo(0, 3, 5);
    walkTo(0, 7);
    std::vector<entt::entity> doors, plates;
    for (auto [e, tag] : reg.view<const Tag>().each())
        if (reg.all_of<Parent>(e)) {
            const entt::entity root = hierarchy::parentOf(reg, e);
            if (reg.get<Tag>(root).name != "PlateDoor") continue;
            if (tag.name == "Door") doors.push_back(e);
            if (tag.name == "Plate") plates.push_back(e);
        }
    bool wired = plates.size() == 2 && doors.size() == 2;
    for (const entt::entity p : plates) {
        const EntityId target = std::get<EntityRef>(reg.get<Script>(p).args.at("door")).id;
        wired = wired && scene.find(target) != entt::null && hierarchy::parentOf(reg, scene.find(target)) == hierarchy::parentOf(reg, p);
    }
    check(wired, "Devices: the builder spawns PlateDoor prefabs, each plate wired to its own door");
    std::printf("     script errors %u\n", scripts.errorCount());
    for (const ScriptMessage& m : scripts.messages())
        if (m.kind != ScriptMessage::Kind::Print) std::printf("     %s:%d %s\n", m.file.c_str(), m.line, m.text.c_str());
    check(scripts.errorCount() == 0, "Devices: no script errors");
    session.stop();
    std::filesystem::remove_all(dir);
}

#ifdef ENGINE_DEMO_ASSETS
/// The Demo's Dash Arena, played headless: player 2 drops in with Start, dashes into player 1 for a
/// point, drops out with Back; player 3 then takes the free number 2.
void arenaDemo() {
    const std::filesystem::path src = ENGINE_DEMO_ASSETS, dir = std::filesystem::temp_directory_path() / "eng_arena_demo";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "prefabs");
    std::filesystem::copy(src / "scripts", dir / "scripts", std::filesystem::copy_options::recursive);
    const auto stripMeshes = [](const std::filesystem::path& file) {
        json doc = json::parse(std::ifstream(file));
        for (json& e : doc["entities"]) e.erase("MeshRenderer");
        return doc;
    };
    std::ofstream(dir / "prefabs" / "Brawler.prefab.json") << stripMeshes(src / "prefabs" / "Brawler.prefab.json").dump();
    AssetManager assets{dir};
    Scene scene(assets);
    json arena = stripMeshes(src / "scenes" / "Arena.scene.json");
    for (json& e : arena["entities"])
        if (e.value("Tag", "") == "Game") e["Script"]["args"]["goal"] = 1; // one knockout wins a round
    scene_io::fromJson(scene, arena.dump());
    check(scene.world().players.override && !scene.world().players.splitScreen && scene.world().players.maxPlayers == 4,
          "Arena: the level has its own player setup (shared view, up to 4)");
    const ProjectSettings project; // one player, no joining: the level's setup wins
    const ProjectSettings play = playSettings(project, scene);
    check(play.maxPlayers == 4 && play.allowLeaving && !play.splitScreen, "playSettings puts the level's setup over the project's");
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(dir, input, audio);
    GameSession session(scene, scripts, input);
    scene.setSimulating(true);
    session.start(project);
    auto& reg = scene.registry();
    DeviceState dev;
    dev.connected = 0b11; // two pads
    const auto run = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) input.process(dev), session.fixedUpdate(1.0f / 60.0f), session.frame(1.0f / 60.0f);
    };
    const auto tap = [&](int pad, int button) {
        dev.padButtons[static_cast<size_t>(pad)].set(static_cast<size_t>(button)), run(1);
        dev.padButtons[static_cast<size_t>(pad)].reset(static_cast<size_t>(button)), run(1);
    };
    run(5);
    check(input.players() == 1 && session.character(0) != entt::null, "Arena: player 1 plays from the start");
    tap(1, GAMEPAD_BUTTON_MIDDLE_RIGHT); // Start on the second pad
    run(3);
    const entt::entity p1 = session.character(0), p2 = session.character(1);
    check(input.players() == 2 && p2 != entt::null && reg.get<Owner>(p2).player == 1, "Start on a free pad drops player 2 in");
    // Line them up and dash player 2 into player 1.
    auto& t1 = reg.get<TransformComponent>(p1);
    auto& t2 = reg.get<TransformComponent>(p2);
    t1.position = {0, 0.95f, -5}, t2.position = {3, 0.95f, -5};
    scene.invalidateBody(p1), scene.invalidateBody(p2);
    run(2);
    dev.padAxes[1][GAMEPAD_AXIS_LEFT_X] = -1.0f; // face player 1
    run(10);
    dev.padButtons[1].set(GAMEPAD_BUTTON_RIGHT_FACE_DOWN); // A: dash
    run(1);
    dev.padButtons[1].reset(GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
    run(40);
    dev.padAxes[1][GAMEPAD_AXIS_LEFT_X] = 0.0f;
    const Vector3 flew = reg.get<TransformComponent>(p1).position;
    std::printf("     arena: player 1 knocked from x 0 to %.2f\n", flew.x);
    check(flew.x < -1.0f, "a dash knocks the other brawler flying");
    const bool won = std::ranges::any_of(scripts.messages(), [](const ScriptMessage& m) { return m.text.find("Player 2 wins") != std::string::npos; });
    check(won, "the knockout scores: player 2 wins the round (arena.swag reads brawler.score)");
    for (const ScriptMessage& m : scripts.messages())
        if (m.kind != ScriptMessage::Kind::Print) std::printf("     %s:%d %s\n", m.file.c_str(), m.line, m.text.c_str());
    check(scripts.errorCount() == 0, "Arena: no script errors");
    tap(1, GAMEPAD_BUTTON_MIDDLE_LEFT); // Back: player 2 leaves
    run(3);
    check(input.players() == 1 && !input.playing(1) && !reg.valid(p2) && session.character(1) == entt::null, "Back drops player 2 out, character and all");
    tap(0, GAMEPAD_BUTTON_MIDDLE_LEFT); // the last player can't leave
    check(input.players() == 1 && input.playing(0), "the last player stays");
    dev.connected = 0b111;
    tap(2, GAMEPAD_BUTTON_MIDDLE_RIGHT); // a third pad joins: takes the free number
    run(3);
    check(input.players() == 2 && input.playing(1) && session.character(1) != entt::null && input.devices(1).gamepads == 0b100,
          "the next to join takes the free number (2), on their own pad");
    check(scripts.errorCount() == 0, "Arena: still no script errors");
    session.stop();
    std::filesystem::remove_all(dir);
}
#endif

/// A body that doesn't exist yet (spawned this tick, or just rebuilt: me.scale) can still be moved:
/// scripts make its physics body on the spot instead of failing with "no physics body".
void buoyancy() {
    // A WaterVolume (a trigger box, its top the surface at y 0): lighter than water floats, at the depth Archimedes
    // says (half a 500 kg/m³ cube under); heavier sinks; the current carries what floats.
    const auto dir = std::filesystem::temp_directory_path() / "eng_buoyancy";
    std::filesystem::create_directories(dir);
    AssetManager assets{dir};
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity pool = scene.create("Pool");
    reg.get<TransformComponent>(pool).position = {0, -2, 0};
    reg.get<TransformComponent>(pool).scale = {20, 4, 20};
    reg.emplace<RigidBody>(pool).type = BodyType::Static;
    reg.emplace<Collider>(pool).trigger = true;
    WaterVolume& water = reg.emplace<WaterVolume>(pool);
    const auto cube = [&](const char* name, float density, float x) {
        const entt::entity e = scene.create(name);
        reg.get<TransformComponent>(e).position = {x, 1.0f, 0};
        RigidBody& rb = reg.emplace<RigidBody>(e);
        rb.density = density;
        reg.emplace<Collider>(e);
        return e;
    };
    const entt::entity wood = cube("Wood", 500.0f, -3.0f), stone = cube("Stone", 2500.0f, 3.0f);
    scene.setSimulating(true);
    for (int i = 0; i < 360; ++i) scene.fixedUpdate(1.0f / 60.0f);
    const float woodY = reg.get<TransformComponent>(wood).position.y, stoneY = reg.get<TransformComponent>(stone).position.y;
    std::printf("     after 6 s: a 500 kg/m3 cube floats at %.3f (half under: 0), a 2500 one is at %.2f\n", woodY, stoneY);
    check(std::abs(woodY) < 0.06f && stoneY < -2.0f, "WaterVolume: lighter than water floats, half under at half its density; heavier sinks");
    water.current = {1.0f, 0.0f, 0.0f};
    const float before = reg.get<TransformComponent>(wood).position.x;
    for (int i = 0; i < 120; ++i) scene.fixedUpdate(1.0f / 60.0f);
    const float carried = reg.get<TransformComponent>(wood).position.x - before;
    check(carried > 0.8f && carried < 2.2f, "...and its current carries what floats along (1 m/s for 2 s: about 1.5 m)");
    // Dropped in from 2 m up, a floater settles without bouncing: it comes back up through the surface no more than
    // a little, and doesn't spring out; a player (a rotation-locked capsule, density 1: ever so light) wades and sinks
    // instead of being thrown back up like off a trampoline.
    water.current = {};
    const entt::entity crate = cube("Crate", 300.0f, 6.0f);
    reg.get<TransformComponent>(crate).position.y = 2.5f;
    const entt::entity player = scene.create("Player");
    reg.get<TransformComponent>(player).position = {-7.0f, 2.5f, 0};
    RigidBody& prb = reg.emplace<RigidBody>(player);
    prb.lockRotation = true;
    Collider& pc = reg.emplace<Collider>(player);
    pc.shape = ColliderShape::Capsule, pc.radius = 0.4f, pc.halfExtents = {0.4f, 0.9f, 0.4f};
    (void)scene.ensureBody(crate), (void)scene.ensureBody(player);
    float crateLow = 10.0f, crateHighAfter = -10.0f, playerHigh = -10.0f;
    bool wentDown = false;
    for (int i = 0; i < 360; ++i) {
        scene.fixedUpdate(1.0f / 60.0f);
        const float y = reg.get<TransformComponent>(crate).position.y;
        if (y < 0.0f) wentDown = true;
        if (wentDown) crateLow = std::min(crateLow, y), crateHighAfter = std::max(crateHighAfter, y);
        if (reg.get<TransformComponent>(player).position.y < 0.5f) playerHigh = std::max(playerHigh, reg.get<TransformComponent>(player).position.y);
    }
    const float crateEnd = reg.get<TransformComponent>(crate).position.y, playerEnd = reg.get<TransformComponent>(player).position.y;
    std::printf("     dropped in: a 300 kg/m3 crate dips to %.2f, comes back up to %.2f, rests at %.2f (0.2: 30%% under); a player ends at %.2f\n", crateLow,
                crateHighAfter, crateEnd, playerEnd);
    check(crateHighAfter < crateEnd + 0.12f && std::abs(crateEnd - 0.2f) < 0.06f && playerEnd < -1.0f,
          "...dropped in, it settles without bouncing; a player wades and sinks, not thrown back out");
    scene.setSimulating(false);
}

void spawnedBodyMoves() {
    const auto dir = std::filesystem::temp_directory_path() / "eng_spawn_body";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "scripts"), std::filesystem::create_directories(dir / "prefabs");
    std::ofstream(dir / "scripts" / "mover.swag") << "on begin\n    me.setVelocity(3, 0, 0)\n\nwhen tick\n    me.scale = 1.0\n    me.setVelocity(3, me.vy, 0)\n";
    std::ofstream(dir / "scripts" / "maker.swag") << "when tick\n    if world.time > 0.05 and world.time < 0.07 then world.spawnAt(\"Mover\", 0, 2, 0)\n";
    std::ofstream(dir / "prefabs" / "Mover.prefab.json") << R"({"version":2,"entities":[{"Id":"00000000000000a1","Tag":"Mover",
        "Transform":{"position":[0,2,0],"rotation":[0,0,0,1],"scale":[1,1,1]},
        "RigidBody":{"type":"dynamic","density":1,"friction":0,"restitution":0,"lockRotation":true},
        "Collider":{"shape":"capsule","radius":0.4,"halfExtents":[0.4,0.9,0.4],"trigger":false},"Script":{"path":"mover.swag"}}]})";
    AssetManager assets{dir};
    Scene scene(assets);
    scene.registry().emplace<Script>(scene.create("Maker")).path = "maker.swag";
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(dir, input, audio);
    GameSession session(scene, scripts, input);
    scene.setSimulating(true);
    session.start(ProjectSettings{});
    for (int i = 0; i < 30; ++i) session.fixedUpdate(1.0f / 60.0f);
    for (const ScriptMessage& m : scripts.messages())
        if (m.kind != ScriptMessage::Kind::Print) std::printf("     %s:%d %s\n", m.file.c_str(), m.line, m.text.c_str());
    entt::entity mover = entt::null;
    for (auto [e, tag] : scene.registry().view<const Tag>().each())
        if (tag.name == "Mover") mover = e;
    check(scripts.errorCount() == 0 && mover != entt::null && scene.registry().get<TransformComponent>(mover).position.x > 0.5f,
          "a body spawned or rebuilt this tick can still be moved (no 'no physics body')");
    session.stop();
    std::filesystem::remove_all(dir);
}

void interaction() {
    const auto dir = std::filesystem::temp_directory_path() / "eng_interaction";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "scripts");
    std::ofstream(dir / "scripts" / "box.swag") << R"(count is 0
locked is true
heard is ""
void poke(Entity by, string label)
    count += 1
int getCount()
    return count
void unlock()
    locked = false
string canPoke(Entity by)
    if locked
        return "Locked"
    return ""
string getHeard()
    return heard
when me.interacted(by, label)
    heard = label
)";
    std::ofstream(dir / "scripts" / "who.swag") << R"(key is false
bool hasItem(string item)
    return key and item == "Key"
void giveKey()
    key = true
)";
    AssetManager assets{dir};
    Scene scene(assets);
    Interactions::registerTypes();
    auto& reg = scene.registry();
    const entt::entity player = scene.create("Player");
    reg.emplace<Script>(player).path = "who.swag";
    reg.emplace<Interactor>(player);
    const entt::entity box = scene.create("Box");
    reg.get<TransformComponent>(box).position = {0, 1.6f, -2};
    reg.emplace<Script>(box).path = "box.swag";
    const entt::entity lamp = scene.create("Lamp");
    reg.emplace<Light>(lamp).intensity = 5.0f;
    reg.get<TransformComponent>(lamp).position = {30, 0, 0};
    auto& it = reg.emplace<Interactable>(box);
    it.options.resize(3);
    it.options[0].label = "Poke", it.options[0].call = "poke", it.options[0].condition = "canPoke";
    it.options[1].label = "Light", it.options[1].button = InteractButton::Alt, it.options[1].target = EntityRef{scene.idOf(lamp)}, it.options[1].call = "Light.toggle";
    it.options[2].label = "Unlock", it.options[2].mode = InteractMode::Hold, it.options[2].holdTime = 0.2f, it.options[2].needs = "Key";
    // The list survives a save and load (Fields lists).
    {
        Scene copy(assets);
        scene_io::fromJson(copy, scene_io::toJson(scene));
        entt::entity b = entt::null;
        for (auto [e, tag] : copy.registry().view<const Tag>().each())
            if (tag.name == "Box") b = e;
        const auto* loaded = b == entt::null ? nullptr : copy.registry().try_get<Interactable>(b);
        check(loaded && loaded->options.size() == 3 && loaded->options[1].call == "Light.toggle" && loaded->options[1].target.id == scene.idOf(lamp) &&
                  loaded->options[1].button == InteractButton::Alt && loaded->options[2].mode == InteractMode::Hold && loaded->options[2].needs == "Key",
              "Interactable options (a list field) save and load");
    }
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(dir, input, audio);
    GameSession session(scene, scripts, input);
    scene.setSimulating(true);
    session.start(ProjectSettings{});
    DeviceState dev;
    const auto run = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) input.process(dev), session.fixedUpdate(1.0f / 60.0f);
    };
    const auto tap = [&](int key) {
        dev.keysMouse.set(static_cast<size_t>(key)), run(1);
        dev.keysMouse.reset(static_cast<size_t>(key)), run(1);
    };
    const auto count = [&] { return std::get<int64_t>(scripts.call(box, "getCount").value); };
    auto& in = session.interactions();
    run(2);
    check(in.state(player) && in.state(player)->focus == box, "an Interactor focuses the interactable it looks at (no collider needed: aim assist)");
    check(in.prompt(scene, player, InteractButton::Use) == "Box: Poke (Locked)", "a failing condition keeps the option, with its reason, in the prompt");
    tap(KEY_E);
    check(count() == 0, "...and E does nothing then");
    scripts.call(box, "unlock");
    run(1);
    tap(KEY_E);
    check(count() == 1 && std::get<std::string>(scripts.call(box, "getHeard").value) == "Poke",
          "E runs the option's script function (poke(by, label)); the interactable hears when me.interacted");
    tap(KEY_F);
    check(reg.get<Light>(lamp).intensity == 0.0f, "F (the Alt button) runs a component action on another entity (Light.toggle)");
    tap(KEY_F);
    check(reg.get<Light>(lamp).intensity == 5.0f, "...and toggles it back to its brightness");
    reg.get<Interactable>(box).options[0].button = InteractButton::Alt; // only the hold option is left on Use
    run(1);
    check(in.prompt(scene, player, InteractButton::Use) == "Box: Unlock (Needs Key)", "needs: the interactor's hasItem(\"Key\") says no");
    scripts.call(player, "giveKey");
    dev.keysMouse.set(KEY_E);
    run(5);
    const bool early = std::get<std::string>(scripts.call(box, "getHeard").value) == "Unlock";
    run(10);
    dev.keysMouse.reset(KEY_E);
    run(1);
    check(!early && std::get<std::string>(scripts.call(box, "getHeard").value) == "Unlock", "a Hold option runs once held for its hold time");
    reg.get<TransformComponent>(box).position = {0, 1.6f, -9};
    run(1);
    check(in.state(player)->focus == entt::null, "out of reach: no focus");
    for (const ScriptMessage& m : scripts.messages())
        if (m.kind == ScriptMessage::Kind::Error) std::printf("     %s:%d %s\n", m.file.c_str(), m.line, m.text.c_str());
    check(scripts.errorCount() == 0, "interaction scripts ran without errors");
    session.stop();
    std::filesystem::remove_all(dir);

    // The Demo's FirstPerson level: the key opens the vault door.
    const std::filesystem::path src = ENGINE_DEMO_ASSETS;
    AssetManager demoAssets{src};
    Scene level(demoAssets);
    json doc = json::parse(std::ifstream(src / "scenes" / "FirstPerson.scene.json"));
    for (json& e : doc["entities"]) e.erase("MeshRenderer");
    scene_io::fromJson(level, doc.dump());
    Input demoInput;
    ScriptSystem demoScripts(src, demoInput, audio);
    GameSession demo(level, demoScripts, demoInput);
    level.setSimulating(true);
    demo.start(ProjectSettings{});
    const auto named = [&](const char* name) {
        for (auto [e, tag] : level.registry().view<const Tag>().each())
            if (tag.name == name) return e;
        return entt::entity{entt::null};
    };
    for (int i = 0; i < 3; ++i) demo.fixedUpdate(1.0f / 60.0f);
    const entt::entity me = named("FirstPersonPlayer"), key = named("Key"), vault = named("Vault Door");
    std::string why;
    const bool lockedOut = !demo.interactions().interact(level, demoScripts, me, vault, "Open", &why) && why == "Needs Key";
    const bool took = demo.interactions().pickUp(level, demoScripts, me, key); // a Pickup: into a hand
    for (int i = 0; i < 2; ++i) demo.fixedUpdate(1.0f / 60.0f);
    const bool opened = demo.interactions().interact(level, demoScripts, me, vault, "Open");
    const auto isOpen = demoScripts.call(vault, "getIsOpen").value;
    for (const ScriptMessage& m : demoScripts.messages())
        if (m.kind == ScriptMessage::Kind::Error) std::printf("     %s:%d %s\n", m.file.c_str(), m.line, m.text.c_str());
    check(lockedOut && took && level.registry().all_of<HeldBy>(key) && hierarchy::isAncestor(level.registry(), me, key) && opened &&
              std::get<bool>(isOpen) && demoScripts.errorCount() == 0,
          "FirstPerson demo: the vault door needs the key; with it in a hand you can open it");
    demo.stop();
}

void hands() {
    const auto dir = std::filesystem::temp_directory_path() / "eng_hands";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "scripts");
    std::ofstream(dir / "scripts" / "mug.swag") << R"(sips is 0
lastHand is ""
picked is 0
void drink(Entity by, string label, string hand)
    sips += 1
    lastHand = hand
int getSips()
    return sips
string getLastHand()
    return lastHand
int getPicked()
    return picked
when me.pickedUp(by, hand)
    picked += 1
)";
    AssetManager assets{dir};
    Scene scene(assets);
    Interactions::registerTypes();
    auto& reg = scene.registry();
    const auto solid = [&](const char* name, Vector3 at, Vector3 half, BodyType type, float density) {
        const entt::entity e = scene.create(name);
        reg.get<TransformComponent>(e).position = at;
        auto& col = reg.emplace<Collider>(e);
        col.shape = ColliderShape::Box, col.halfExtents = half;
        auto& rb = reg.emplace<RigidBody>(e);
        rb.type = type, rb.density = density;
        return e;
    };
    solid("Floor", {0, -0.5f, 0}, {20, 0.5f, 20}, BodyType::Static, 1);
    const entt::entity pedestal = solid("Pedestal", {0, 0.7f, -1.5f}, {0.4f, 0.75f, 0.4f}, BodyType::Static, 1);
    const entt::entity mug = solid("Mug", {0, 1.56f, -1.5f}, {0.1f, 0.1f, 0.1f}, BodyType::Dynamic, 1);
    reg.emplace<Script>(mug).path = "mug.swag";
    reg.emplace<Pickup>(mug);
    auto& mugUse = reg.emplace<Interactable>(mug);
    mugUse.options[0].label = "Drink", mugUse.options[0].button = InteractButton::Held, mugUse.options[0].call = "drink";
    const entt::entity player = scene.create("Player");
    reg.emplace<Interactor>(player);
    reg.emplace<Hands>(player); // strength 60: carry up to 15 kg, drag up to 90 with both hands free
    const entt::entity eye = scene.create("Camera");
    reg.emplace<CameraComponent>(eye);
    reg.get<TransformComponent>(eye).position = {0, 1.6f, 0};
    hierarchy::attach(reg, eye, player);

    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(dir, input, audio);
    GameSession session(scene, scripts, input);
    scene.setSimulating(true);
    session.start(ProjectSettings{});
    DeviceState dev;
    const auto run = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) input.process(dev), session.fixedUpdate(1.0f / 60.0f);
    };
    const auto hold = [&](size_t bit, int ticks) {
        dev.keysMouse.set(bit), run(ticks);
        dev.keysMouse.reset(bit), run(1);
    };
    auto& in = session.interactions();
    const auto st = [&] { return in.state(player); };
    run(3);
    check(st()->focus == mug && in.prompt(scene, player, InteractButton::Use) == "Mug: Pick up / hold: Drag", "Hands: a Pickup in view offers pick up / hold to drag");
    hold(KEY_E, 2);
    run(1);
    check(st()->hand[1] == mug && reg.all_of<HeldBy, PhysicsOff>(mug) && !reg.all_of<PhysicsBody>(mug) && hierarchy::parentOf(reg, mug) == eye,
          "a tap of interact puts it in the right hand: no physics, riding under the camera");
    check(std::get<int64_t>(scripts.call(mug, "getPicked").value) == 1, "...and it hears when me.pickedUp");
    hold(InputFrame::kKeys + MOUSE_BUTTON_LEFT, 1);
    check(std::get<int64_t>(scripts.call(mug, "getSips").value) == 1 && std::get<std::string>(scripts.call(mug, "getLastHand").value) == "right",
          "the right hand's use button (LMB / RT) runs its Held option, with the hand");
    hold(KEY_C, 3);
    run(1);
    check(st()->hand[1] == entt::null && !reg.any_of<HeldBy, PhysicsOff>(mug) && reg.all_of<PhysicsBody>(mug) && hierarchy::parentOf(reg, mug) == entt::null,
          "a tap of drop lets go: physics again, in the world");
    reg.get<TransformComponent>(mug).position = {0, 1.56f, -1.5f};
    reg.get<TransformComponent>(mug).rotation = QuaternionIdentity();
    scene.invalidateBody(mug);
    run(3);
    hold(InputFrame::kKeys + MOUSE_BUTTON_RIGHT, 2); // the left hand's use button, empty: interacts, into that hand
    run(1);
    const bool leftHand = st()->hand[0] == mug;
    dev.keysMouse.set(KEY_Z);
    run(40);
    const float pulled = reg.get<TransformComponent>(mug).position.z - reg.get<Hands>(player).leftHold.z;
    dev.keysMouse.reset(KEY_Z);
    run(2);
    check(leftHand && pulled > 0.15f && st()->hand[0] == entt::null, "an empty hand's trigger picks up into that hand; winding up a throw pulls it back");
    in.pickUp(scene, scripts, player, mug);
    dev.keysMouse.set(KEY_C);
    run(66);
    dev.keysMouse.reset(KEY_C);
    run(2);
    const Vec3f thrown = scene.physics().velocity(reg.get<PhysicsBody>(mug).id);
    check(thrown.z < -10.0f && thrown.y > 0.0f, "holding drop and letting go throws it along the aim, a little up");

    // Pulling: a light crate floats to the middle of the view, a heavy one drags, a heavier one won't.
    scene.destroy(pedestal); // out of the way of looking down
    const entt::entity crate = solid("Crate", {0, 0.3f, -2.0f}, {0.3f, 0.3f, 0.3f}, BodyType::Dynamic, 20); // 4.3 kg
    run(30);
    reg.get<TransformComponent>(eye).rotation = QuaternionFromEuler(-0.55f, 0, 0); // look down at it
    run(2);
    check(st()->focus == crate && st()->grabbable && in.prompt(scene, player, InteractButton::Use) == "Crate: Hold: Drag", "any physics body can be pulled");
    dev.keysMouse.set(KEY_E);
    run(20);
    reg.get<TransformComponent>(eye).rotation = QuaternionIdentity(); // look ahead: it comes up to the middle
    run(40);
    const Vector3 at = reg.get<TransformComponent>(crate).position;
    check(st()->dragged == crate && std::abs(at.x) < 0.3f && std::abs(at.y - 1.6f) < 0.4f, "holding interact: a light thing floats to the middle of the view");
    dev.keysMouse.reset(KEY_E);
    run(2);
    check(st()->dragged == entt::null, "letting go drops it");
    scene.destroy(crate);
    const entt::entity heavy = solid("Heavy", {0, 0.5f, -2.2f}, {0.5f, 0.5f, 0.5f}, BodyType::Dynamic, 50); // 50 kg
    run(30);
    reg.get<TransformComponent>(eye).rotation = QuaternionFromEuler(-0.5f, 0, 0);
    run(2);
    const float startZ = reg.get<TransformComponent>(heavy).position.z;
    dev.keysMouse.set(KEY_E);
    run(20);
    reg.get<TransformComponent>(player).position.z = 1.0f; // step back: it should follow, along the ground
    run(60);
    const Vector3 dragged = reg.get<TransformComponent>(heavy).position;
    check(st()->dragged == heavy && dragged.z > startZ + 0.3f && dragged.y < 0.7f, "a heavy one drags along the ground toward you");
    reg.get<TransformComponent>(player).position.z = 9.0f; // far away: out of range, let go
    run(3);
    check(st()->dragged == entt::null, "...and is let go when it's out of range");
    dev.keysMouse.reset(KEY_E);
    run(1);
    reg.get<RigidBody>(heavy).density = 200; // 200 kg
    scene.invalidateBody(heavy);
    reg.get<TransformComponent>(player).position.z = 0.0f;
    run(30);
    check(st()->focus == heavy && in.prompt(scene, player, InteractButton::Use) == "Heavy: Drag (Too heavy)", "past its strength: too heavy");
    for (const ScriptMessage& m : scripts.messages())
        if (m.kind == ScriptMessage::Kind::Error) std::printf("     %s:%d %s\n", m.file.c_str(), m.line, m.text.c_str());
    check(scripts.errorCount() == 0, "hands scripts ran without errors");
    session.stop();
    std::filesystem::remove_all(dir);
}

void coopEditing() {
    using editor::CoopHistory;
    AssetManager assets{std::filesystem::temp_directory_path()};
    Scene s(assets);
    auto& reg = s.registry();
    const entt::entity crate = s.create("Crate");
    const EntityId crateId = s.idOf(crate);
    const auto x = [&](EntityId id) { const entt::entity e = s.find(id); return e == entt::null ? -99.0f : reg.get<TransformComponent>(e).position.x; };
    CoopHistory h;
    // P1 moves the crate, P2 puts down a box: each one's undo only takes back their own.
    std::string before = CoopHistory::capture(s, crate);
    reg.get<TransformComponent>(crate).position.x = 3;
    h.record(0, {"Crate", {CoopHistory::change(s, crate, before)}});
    const entt::entity box = s.create("Box");
    const EntityId boxId = s.idOf(box);
    h.record(1, {"Box", {CoopHistory::change(s, box, {})}});
    const bool own = h.undo(0, s) == "Crate" && x(crateId) == 0.0f && s.find(boxId) != entt::null;
    const bool blocked = h.undo(1, s, [&](EntityId id) { return id == boxId; }).empty() && s.find(boxId) != entt::null;
    const bool gone = h.undo(1, s) == "Box" && s.find(boxId) == entt::null && h.redo(1, s) == "Box" && s.find(boxId) != entt::null;
    check(own && blocked && gone && h.redo(0, s) == "Crate" && x(crateId) == 3.0f, "Co-op undo: per member, by id, held things wait");
    { // B held deletes (EditorCoop: the step's after is ""), and their undo brings it back as it was
        const entt::entity c = s.find(crateId);
        editor::EntityEdit deletion{crateId, EntityId{}, CoopHistory::capture(s, c), {}};
        s.destroy(c);
        h.record(0, {"Delete Crate", {std::move(deletion)}});
        const bool deleted = s.find(crateId) == entt::null;
        check(deleted && h.undo(0, s) == "Delete Crate" && x(crateId) == 3.0f && h.redo(0, s) == "Delete Crate" && s.find(crateId) == entt::null &&
                  h.undo(0, s) == "Delete Crate" && x(crateId) == 3.0f,
              "Co-op delete (B held): undo brings it back where it was, redo deletes it again");
    }

    // Simulate: the level goes back as it was, then what people did during it goes back on, and undo
    // puts things where they were in the level (not where the simulation had rolled them).
    const std::string level = scene_io::toJson(s);
    h.beginSimulation();
    reg.get<TransformComponent>(s.find(crateId)).position.x = 7; // physics rolled it
    before = CoopHistory::capture(s, s.find(crateId));
    reg.get<TransformComponent>(s.find(crateId)).position.x = 5; // P1 put it here
    h.record(0, {"Crate", {CoopHistory::change(s, s.find(crateId), before)}});
    reg.get<TransformComponent>(s.find(crateId)).position.x = 6; // and it rolled on
    const entt::entity made = s.create("Ramp");
    const EntityId rampId = s.idOf(made);
    h.record(1, {"Ramp", {CoopHistory::change(s, made, {})}});
    scene_io::fromJson(s, level);
    const int replayed = h.endSimulation(s);
    const bool stuck = replayed == 2 && x(crateId) == 5.0f && s.find(rampId) != entt::null;
    check(stuck && h.undo(0, s) == "Crate" && x(crateId) == 3.0f && h.undo(1, s) == "Ramp" && s.find(rampId) == entt::null,
          "Co-op Simulate: edits stick, undo goes back to the level's state");

    // The tweak card: rows from the components' JSON, the stick and D-pad change values, A flips and cycles.
    const entt::entity c = s.find(crateId);
    reg.emplace<RigidBody>(c);
    reg.emplace<Collider>(c);
    editor::CoopCard card;
    card.open(s, c);
    const auto find = [&](const std::string& label) {
        const auto rows = card.rows(s);
        const auto it = std::ranges::find_if(rows, [&](const auto& r) { return r.label == label; });
        return it == rows.end() ? -1 : static_cast<int>(it - rows.begin());
    };
    const auto go = [&](const std::string& label) {
        for (int i = 0; i < 200 && card.cursor() != find(label); ++i) card.update(s, {.move = 1});
        if (card.cursor() != find(label)) std::printf("  no row '%s'\n", label.c_str());
    };
    go("position y");
    card.update(s, {.step = 1});
    card.update(s, {.adjust = 1.0f, .dt = 0.5f}); // +1.5 m/s at full tilt from |y| < 1, x1.25 held for 0.5 s
    const float y = reg.get<TransformComponent>(c).position.y;
    go("rotation yaw");
    card.update(s, {.step = 2}); // two 15 degree steps
    const float yaw = QuaternionToEuler(reg.get<TransformComponent>(c).rotation).y * RAD2DEG;
    go("RigidBody");
    card.update(s, {.press = true}); // open it
    go("type");
    const auto was = reg.get<RigidBody>(c).type;
    card.update(s, {.press = true}); // a dropdown of the enum's names
    const bool listed2 = card.menuOpen() && reg.get<RigidBody>(c).type == was;
    card.update(s, {.move = 1});
    card.update(s, {.press = true}); // the next one down
    const bool cycled = listed2 && !card.menuOpen() && reg.get<RigidBody>(c).type != was && card.rows(s).back().kind == editor::CoopCard::Row::Kind::Delete;
    check(std::abs(y - 1.0375f) < 0.01f && std::abs(yaw - 30.0f) < 0.5f && cycled && card.before().find("Crate") != std::string::npos,
          "Co-op card: numbers (faster held), degrees, enum names, a Delete row");

    // Add component, and a Script's args (from the script, with its @range).
    const auto dir = std::filesystem::temp_directory_path() / "eng_coopcard";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "scripts");
    std::ofstream(dir / "scripts" / "spin.swag") << "arg speed = 2.0   // @range(0,10) How fast\narg lit = true\n";
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(dir, input, audio);
    reg.emplace<Script>(c, Script{"spin.swag", {}});
    card.open(s, c, &scripts);
    go("Add component");
    card.update(s, {.press = true});
    const bool listed = card.adding() && std::ranges::none_of(card.rows(s), [](const auto& r) { return r.label == "Script"; });
    go("Light");
    card.update(s, {.press = true});
    const bool added = reg.all_of<Light>(c) && !card.adding();
    go("Script");
    card.update(s, {.press = true});
    go("speed");
    card.update(s, {.step = 1}); // a tenth of half its range
    go("lit");
    card.update(s, {.press = true});
    const auto& args = reg.get<Script>(c).args;
    const bool argsSet = args.contains("speed") && std::get<double>(args.at("speed")) == 2.5 && args.contains("lit") && !std::get<bool>(args.at("lit"));
    check(listed && added && argsSet && card.update(s, {.back = true}) == editor::CoopCard::Outcome::Close, "Co-op card: add component, script args");

    // A game component from its fields(): lists (add / remove), entity refs (picked), "call:" choices.
    const entt::entity lever = s.create("Lever");
    const entt::entity door = s.create("Door");
    s.registry().emplace<Interactable>(lever);
    editor::CoopCard fc;
    fc.open(s, lever, nullptr, nullptr, [](const Scene&, entt::entity) { return std::vector<std::string>{"open", "close"}; });
    const auto fgo = [&](const std::string& field, editor::CoopCard::Row::Kind kind) {
        const auto at = [&] {
            const auto rows = fc.rows(s);
            const auto it = std::ranges::find_if(rows, [&](const auto& r) { return r.field == field && r.kind == kind; });
            return it == rows.end() ? -1 : static_cast<int>(it - rows.begin());
        };
        for (int i = 0; i < 300 && fc.cursor() != at(); ++i) fc.update(s, {.move = 1});
        return fc.cursor() == at();
    };
    using RK = editor::CoopCard::Row::Kind;
    fgo("Interactable", RK::Component);
    for (int i = 0; i < 300 && fc.rows(s)[static_cast<size_t>(fc.cursor())].label != "Interactable"; ++i) fc.update(s, {.move = 1});
    fc.update(s, {.press = true}); // open it
    const bool addRow = fgo("options", RK::AddItem);
    fc.update(s, {.press = true});
    fc.update(s, {.press = true}); // two options
    const bool two = s.registry().get<Interactable>(lever).options.size() == 2;
    fgo("options/1/target", RK::Entity);
    const bool asks = fc.update(s, {.press = true}) == editor::CoopCard::Outcome::Pick && fc.picking();
    fc.pick(s, door);
    fgo("options/1/call", RK::Choice);
    fc.update(s, {.press = true}); // the dropdown: (just the event), open, close
    fc.update(s, {.move = 1});
    fc.update(s, {.press = true}); // open
    fgo("options/0", RK::RemoveItem);
    fc.update(s, {.press = true});
    const auto& opts = s.registry().get<Interactable>(lever).options;
    check(addRow && two && asks && opts.size() == 1 && opts[0].target.id == s.idOf(door) && opts[0].call == "open",
          "Co-op card: game component lists, entity refs picked, call choices");

    // A material's parameters: a bare material gets an instance of the entity's own on the first change, saved on close.
    const auto mdir = std::filesystem::temp_directory_path() / "eng_coopmat";
    std::filesystem::remove_all(mdir);
    std::filesystem::create_directories(mdir / "materials");
    std::ofstream(mdir / "materials" / "Plain.material.glsl") << "uniform float roughness = 0.5; // @range(0,1)\nuniform vec3 glow = vec3(0.0); // @color\n";
    AssetManager massets{mdir};
    Scene ms(massets);
    MaterialLibrary lib(massets);
    const entt::entity block = ms.create("Block");
    ms.registry().emplace<MeshRenderer>(block).material = "materials/Plain.material.glsl";
    editor::CoopCard mc;
    mc.open(ms, block, nullptr, &lib);
    const auto mgo = [&](const std::string& label) {
        const auto at = [&] {
            const auto rows = mc.rows(ms);
            const auto it = std::ranges::find_if(rows, [&](const auto& r) { return r.label == label; });
            return it == rows.end() ? -1 : static_cast<int>(it - rows.begin());
        };
        for (int i = 0; i < 200 && mc.cursor() != at(); ++i) mc.update(ms, {.move = 1});
        return mc.cursor() == at();
    };
    const auto choices = editor::CoopCard::materialChoices(ms);
    mgo("MeshRenderer") && (mc.update(ms, {.press = true}), true);
    const bool found = mgo("Roughness") && mgo("Glow g");
    mgo("Roughness");
    mc.update(ms, {.step = 1}); // a tenth of half its range
    const std::string key = ms.registry().get<MeshRenderer>(block).material;
    mc.close();
    std::ifstream saved(mdir / "materials" / "Block.mat.json");
    const std::string text{std::istreambuf_iterator<char>(saved), {}};
    check(found && key == "materials/Block.mat.json" && text.find("roughness") != std::string::npos && text.find("0.55") != std::string::npos &&
              std::ranges::find(choices, "materials/Plain.material.glsl") != choices.end() && choices.front().empty(),
          "Co-op card: material choices, parameters, its own instance, saved");

    // Pivots: the mesh and children stay put while the origin moves to the bounds' center / bottom.
    {
        float verts[]{0, 0, 0, 2, 0, 0, 0, 4, 0, 2, 4, 2}; // bounds (0,0,0)..(2,4,2): an off-center mesh
        Mesh mesh{};
        mesh.vertexCount = 4, mesh.vertices = verts;
        Model model{};
        model.transform = MatrixIdentity(), model.meshCount = 1, model.meshes = &mesh;
        const entt::entity rock = ms.create("Rock"), pebble = ms.create("Pebble");
        auto& t = ms.registry().get<TransformComponent>(rock);
        t.position = {10, 0, 0}, t.rotation = QuaternionFromEuler(0, PI / 2, 0), t.scale = {2, 2, 2};
        ms.registry().emplace<MeshRenderer>(rock);
        hierarchy::attach(ms.registry(), pebble, rock);
        ms.registry().get<TransformComponent>(pebble).position = {1, 1, 1};
        const auto& mr = ms.registry().get<MeshRenderer>(rock);
        const auto world = [&](Vector3 v) { return Vector3Transform(v, meshMatrix(model, mr, hierarchy::worldMatrix(ms.registry(), rock))); };
        const Vector3 cornerBefore = world({2, 4, 2}), pebbleBefore = hierarchy::worldPose(ms.registry(), pebble).position;
        const auto center = editor::pivotOf(model, "center"), bottom = editor::pivotOf(model, "bottom");
        editor::movePivot(ms, rock, *center);
        const Vector3 originAt = ms.registry().get<TransformComponent>(rock).position, expect = world({1, 2, 1});
        const bool still = Vector3Distance(world({2, 4, 2}), cornerBefore) < 1e-3f &&
                           Vector3Distance(hierarchy::worldPose(ms.registry(), pebble).position, pebbleBefore) < 1e-3f;
        editor::movePivot(ms, rock, *bottom);
        check(center && Vector3Distance(*center, {1, 2, 1}) < 1e-4f && bottom && Vector3Distance(*bottom, {1, 0, 1}) < 1e-4f && still &&
                  Vector3Distance(originAt, expect) < 1e-3f && Vector3Distance(world({2, 4, 2}), cornerBefore) < 1e-3f &&
                  scene_io::componentJson(ms, rock, "MeshRenderer")->contains("pivot"),
              "Pivot: center / bottom move the origin, the mesh and children stay, it's saved");
        mesh.vertices = nullptr;
    }

    // A .gltf without its .bin crashed raylib's loader: it's caught before loading.
    std::ofstream(mdir / "car.gltf") << R"({"asset": {"version": "2.0"}, "buffers": [{"uri": "car%20parts.bin", "byteLength": 4}],
        "images": [{"uri": "paint.png"}, {"uri": "data:image/png;base64,AAAA"}]})";
    const auto ext = eng::gltf::externalFiles(mdir / "car.gltf");
    const std::string missing = eng::gltf::problem(mdir / "car.gltf");
    std::ofstream(mdir / "car parts.bin") << "abcd";
    check(ext.size() == 2 && ext[0].path == "car parts.bin" && ext[0].buffer && !ext[1].buffer && missing.find("car parts.bin") != std::string::npos &&
              eng::gltf::problem(mdir / "car.gltf").empty(),
          "glTF: the files it points at, a missing buffer caught");

    // Importing a glTF: its main material becomes a MasterLit instance beside it, the packed image written out.
    {
        std::string js = R"({"asset":{"version":"2.0"},"materials":[{"name":"Paint","doubleSided":true,"pbrMetallicRoughness":{"baseColorFactor":[0.5,0.25,0.1,1],)"
                         R"("metallicFactor":0.2,"roughnessFactor":0.7,"baseColorTexture":{"index":0}}}],"textures":[{"source":0}],)"
                         R"("images":[{"bufferView":0,"mimeType":"image/png"}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":8}],"buffers":[{"byteLength":8}]})";
        while (js.size() % 4) js += ' ';
        const std::string bin = "\x89PNGfake";
        std::string glb = "glTF";
        const auto u32 = [&](uint32_t v) { glb.append(reinterpret_cast<const char*>(&v), 4); };
        u32(2), u32(static_cast<uint32_t>(12 + 8 + js.size() + 8 + bin.size()));
        u32(static_cast<uint32_t>(js.size())), u32(0x4E4F534A), glb += js;
        u32(static_cast<uint32_t>(bin.size())), u32(0x004E4942), glb += bin;
        std::filesystem::create_directories(mdir / "models");
        std::ofstream(mdir / "models" / "car.glb", std::ios::binary) << glb;
        const std::string glbKey = editor::modelMaterial(mdir, "models/car.glb");
        std::ifstream in(mdir / "models" / "car.mat.json");
        const auto j = nlohmann::json::parse(in, nullptr, false);
        const auto& p = j["params"];
        check(glbKey == "models/car.mat.json" && std::filesystem::file_size(mdir / "models" / "car_albedo.png") == 8 && p.value("albedoMap", "") == "models/car_albedo.png" &&
                  p.value("mapByUV", false) && p.value("twoSided", false) && std::abs(p.value("roughness", 0.0f) - 0.7f) < 1e-4f &&
                  std::abs(p["baseColor"][0].get<float>() - std::pow(0.5f, 1.0f / 2.2f)) < 1e-3f && editor::modelMaterial(mdir, "builtin:cube").empty(),
              "glTF import: a MasterLit instance from its material (color, image by UV, two-sided)");
    }
}

void consoleAndStarts() {
    Console c;
    float speed = 1.0f;
    c.var("speed", speed, "test");
    std::vector<std::string> got;
    c.add({"say", "<words>", "test", [&](Console::Args a) { got.assign(a.begin(), a.end()); }});
    c.run("say hello \"two words\"");
    c.run("SPEED 2.5");
    std::string fell;
    c.setFallback([&](std::string_view line) { fell = line; return true; });
    c.run("  editor.setGrid(0.25)  ");
    c.setFallback({});
    c.run("nope");
    check(got == std::vector<std::string>{"hello", "two words"} && speed == 2.5f && fell == "editor.setGrid(0.25)" &&
              c.lines().back().kind == Console::Line::Kind::Error && c.history().size() == 4 && c.complete("sp") == std::vector<std::string>{"speed"},
          "Console: commands with quoted words, settings, the fallback, unknown commands, history, completion");

    // Starting Play without the level's players (simulate), or with players placed where asked (co-op).
    const auto dir = std::filesystem::temp_directory_path() / "eng_playstart";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "prefabs");
    std::ofstream(dir / "prefabs" / "Dude.prefab.json") << R"({"entities": [{"Id": "1000000000000001", "Tag": "Dude"}]})";
    AssetManager assets{dir};
    Scene level(assets);
    level.world().playerPrefab = "Dude";
    const entt::entity start = level.create("Start");
    level.registry().emplace<PlayerStart>(start);
    const std::string doc = scene_io::toJson(level);
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(dir, input, audio);
    GameSession session(level, scripts, input);
    level.setSimulating(true);
    session.start(ProjectSettings{}, {.players = 0});
    for (int i = 0; i < 5; ++i) input.process(DeviceState{}), session.fixedUpdate(1.0f / 60.0f);
    const bool nobody = session.character(0) == entt::null;
    session.stop();
    scene_io::fromJson(level, doc);
    PlayStart two{.players = 2};
    two.at[1] = std::pair{Vector3{3, 2, -4}, QuaternionIdentity()};
    session.start(ProjectSettings{}, two);
    for (int i = 0; i < 5; ++i) input.process(DeviceState{}), session.fixedUpdate(1.0f / 60.0f);
    const entt::entity second = session.character(1);
    const bool placed = second != entt::null && Vector3Distance(level.registry().get<TransformComponent>(second).position, {3, 2, -4}) < 0.5f;
    check(nobody && session.character(0) != entt::null && placed, "PlayStart: nobody (simulate), or N players with chosen spots");
    session.stop();

    // Co-op editing: one plays (fresh), another joins the running world, they drop out; the last one too.
    scene_io::fromJson(level, doc);
    session.start(ProjectSettings{}, {.players = 0}); // simulating: player one's slot has no one in it
    const auto tick = [&](int n) { for (int i = 0; i < n; ++i) input.process(DeviceState{}), session.fixedUpdate(1.0f / 60.0f); };
    tick(2);
    const int a = session.addPlayer({false, 0b01}, std::pair{Vector3{1, 0, 1}, QuaternionIdentity()});
    tick(2);
    const int b = session.addPlayer({false, 0b10}, std::pair{Vector3{5, 0, 5}, QuaternionIdentity()});
    tick(3);
    const entt::entity bc = b >= 0 ? session.character(static_cast<PlayerId>(b)) : entt::null;
    const bool both = a == 0 && b == 1 && session.character(0) != entt::null && bc != entt::null &&
                      Vector3Distance(level.registry().get<TransformComponent>(bc).position, {5, 0, 5}) < 0.5f && input.devices(1).gamepads == 0b10;
    session.dropPlayer(1);
    tick(2);
    const bool oneLeft = session.character(1) == entt::null && session.character(0) != entt::null;
    session.dropPlayer(0);
    tick(1);
    check(both && oneLeft && session.character(0) == entt::null && session.running(), "addPlayer / dropPlayer: join the running world, leave it, the last one too");
    session.stop();
    std::filesystem::remove_all(dir);
}

void sequences() {
    using namespace seq;
    // ---- curves ----
    Track t;
    t.kind = Kind::Float;
    setKey(t, 0.0f, {{0}}), setKey(t, 1.0f, {{10}}), setKey(t, 2.0f, {{5}});
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i <= 200; ++i) {
        const float v = sample(t, i / 100.0f).v[0];
        lo = std::min(lo, v), hi = std::max(hi, v);
    }
    check(lo >= -1e-4f && hi <= 10.0f + 1e-4f && sample(t, 1.0f).v[0] == 10.0f, "smooth keys pass through their values and never overshoot");
    check(std::abs(sample(t, 0.5f).v[0] - 5.0f) < 1e-4f && sample(t, 0.25f).v[0] < 2.5f, "smooth eases in (slower than linear at the start)");
    t.keys[0].interp = Interp::Linear;
    check(std::abs(sample(t, 0.25f).v[0] - 2.5f) < 1e-4f, "linear keys go straight");
    t.keys[1].interp = Interp::Constant;
    check(sample(t, 1.9f).v[0] == 10.0f && sample(t, 2.5f).v[0] == 5.0f, "constant keys hold until the next");
    check(setKey(t, 1.01f, {{7}}, 1.0f / 30.0f) == 1 && t.keys.size() == 3 && t.keys[1].value.v[0] == 7.0f, "a key within half a frame replaces it");
    Track r;
    r.kind = Kind::Quat;
    const Quaternion q90 = QuaternionFromAxisAngle({0, 1, 0}, PI / 2);
    setKey(r, 0, {{0, 0, 0, 1}}, 0.01f, Interp::Linear), setKey(r, 1, {{q90.x, q90.y, q90.z, q90.w}}, 0.01f, Interp::Linear);
    const Value half = sample(r, 0.5f);
    check(std::abs(QuaternionToEuler({half.v[0], half.v[1], half.v[2], half.v[3]}).y - PI / 4) < 1e-3f, "rotations slerp (45 degrees half way to 90)");
    check(kindOf("Transform", "rotation", json::array({0, 0, 0, 1.0})) == Kind::Quat && kindOf("Light", "color", json::array({1, 2, 3, 4})) == Kind::Color &&
              kindOf("Light", "intensity", 6.0) == Kind::Float && kindOf("Camera", "primary", true) == Kind::Bool && !kindOf("Light", "type", "spot"),
          "track kinds come from the property's JSON");

    // ---- applying to a level ----
    AssetManager assets{std::filesystem::temp_directory_path() / "eng_sequences"};
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity lamp = scene.create("Lamp"), camA = scene.create("Wide"), camB = scene.create("Close");
    reg.emplace<Light>(lamp);
    CameraComponent cine;
    cine.depthOfField = true, cine.physical = true;
    reg.emplace<CameraComponent>(camA, cine);
    reg.emplace<CameraComponent>(camB).primary = false;
    Sequence s;
    s.length = 2.0f;
    const auto track = [&](entt::entity e, const char* component, const char* property, Kind kind) -> Track& {
        s.tracks.push_back({{scene.idOf(e), {}, reg.get<Tag>(e).name}, component, property, kind, {}, false});
        return s.tracks.back();
    };
    Track& power = track(lamp, "Light", "intensity", Kind::Float);
    setKey(power, 0, {{0}}, 0.01f, Interp::Linear), setKey(power, 2, {{10}}, 0.01f, Interp::Linear);
    Track& tint = track(lamp, "Light", "color", Kind::Color);
    setKey(tint, 0, {{255, 0, 0, 255}}, 0.01f, Interp::Linear), setKey(tint, 2, {{0, 0, 255, 255}}, 0.01f, Interp::Linear);
    Track& slide = track(lamp, "Transform", "position", Kind::Vec3);
    setKey(slide, 0, {{0, 0, 0}}, 0.01f, Interp::Linear), setKey(slide, 2, {{4, 0, 0}}, 0.01f, Interp::Linear);
    Track& focus = track(camA, "Camera", "depthOfField.focusDistance", Kind::Float);
    setKey(focus, 0, {{2}}, 0.01f, Interp::Linear), setKey(focus, 2, {{12}}, 0.01f, Interp::Linear);
    s.cuts = {{0.0f, {scene.idOf(camA), {}, "Wide"}}, {1.0f, {scene.idOf(camB), {}, "Close"}}};
    apply({scene}, s, 1.0f);
    const Light& l = reg.get<Light>(lamp);
    check(std::abs(l.intensity - 5.0f) < 1e-4f && l.color.r == 128 && l.color.b == 128 && std::abs(reg.get<TransformComponent>(lamp).position.x - 2.0f) < 1e-4f,
          "a sequence sets any component's properties (Light intensity, color; Transform)");
    const CameraComponent& ca = reg.get<CameraComponent>(camA);
    check(std::abs(ca.focusDistance - 7.0f) < 1e-4f && ca.physical && ca.depthOfField, "nested properties (depthOfField.focusDistance) keep the rest of the component");
    check(cutCamera({scene}, s, 0.5f) == camA && cutCamera({scene}, s, 1.0f) == camB, "camera cuts switch at their times");
    s.tracks[0].muted = true;
    apply({scene}, s, 2.0f);
    check(std::abs(reg.get<Light>(lamp).intensity - 5.0f) < 1e-4f, "a muted track leaves its property alone");
    s.tracks[0].muted = false;

    // ---- files ----
    const json j = toJson(s);
    const Sequence back = fromJson(json::parse(j.dump()));
    check(back.tracks.size() == 4 && back.tracks[1].kind == Kind::Color && back.tracks[3].property == "depthOfField.focusDistance" &&
              back.tracks[0].keys[1].value.v[0] == 10.0f && back.tracks[0].keys[0].interp == Interp::Linear && back.cuts.size() == 2 &&
              back.cuts[1].camera.id == scene.idOf(camB) && back.tracks[0].target.name == "Lamp" && back.length == 2.0f,
          "a sequence round-trips through its file");
    {
        Sequence older = back;
        older.bindings.clear(); // a file from before the bindings list: its tracks' targets become the rows
        Sequence fresh = fromJson(json::parse(toJson(older).dump()));
        const size_t n = fresh.bindings.size();
        Sequence empty;
        bind(empty, {EntityId{7}, {}, "Kept"}); // an entity row with no tracks yet stays
        const Sequence kept = fromJson(toJson(empty));
        check(n >= 1 && n <= 4 && fresh.bindings[0].same(back.tracks[0].target) && bind(fresh, back.tracks[0].target) == 0 && kept.bindings.size() == 1 &&
                  kept.bindings[0].name == "Kept",
              "bindings: the Sequencer's entity rows, rebuilt from tracks for older files, kept with no tracks");
    }

    // ---- relative bindings (what a baked, reusable animation uses) ----
    const entt::entity rig = scene.create("Rig"), arm = scene.create("Arm"), hand = scene.create("Hand");
    (void)hierarchy::attach(reg, arm, rig), (void)hierarchy::attach(reg, hand, arm);
    check(resolve({scene, rig}, {{}, "Arm/Hand", {}}) == hand && resolve({scene, rig}, {{}, "", {}}) == rig && resolve({scene, rig}, {{}, "Leg", {}}) == entt::null,
          "names down from a root find the entity (any copy of a prefab)");

    // ---- players in the game: a script starts it and hears it end ----
    const auto dir = std::filesystem::temp_directory_path() / "eng_sequence_play";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "scripts");
    s.length = 0.5f;
    for (Track& tr : s.tracks)
        for (Key& k : tr.keys) k.time = std::min(k.time, 0.5f) / 4.0f * 4.0f;
    s.cuts[1].time = 0.25f;
    check(save(s, dir / "sequences" / "Fade.sequence.json"), "a sequence saves");
    std::ofstream(dir / "scripts" / "director.swag") << "on begin\n    me.playSequence(\"Fade\")\n\nwhen me.sequenceEnd\n    me.x = 50\n";
    AssetManager gameAssets{dir};
    Scene game(gameAssets);
    scene_io::fromJson(game, scene_io::toJson(scene));
    auto& greg = game.registry();
    const entt::entity director = game.create("Director");
    greg.emplace<SequencePlayer>(director).playOnStart = false;
    greg.emplace<Script>(director).path = "director.swag";
    AudioEngine audio(AudioEngine::Output::Offline);
    Input players;
    ScriptSystem scripts(dir, players, audio);
    GameSession session(game, scripts, players);
    game.setSimulating(true);
    session.start(ProjectSettings{});
    const entt::entity close = game.find(scene.idOf(camB));
    bool cutSeen = false;
    for (int i = 0; i < 60; ++i) {
        session.fixedUpdate(1.0f / 60.0f), session.frame(1.0f / 60.0f);
        cutSeen |= playerCameraEntity(game, 0) == close;
    }
    for (const ScriptMessage& m : scripts.messages())
        if (m.kind != ScriptMessage::Kind::Print) std::printf("     %s:%d %s\n", m.file.c_str(), m.line, m.text.c_str());
    check(scripts.errorCount() == 0, "Sequences: no script errors");
    check(cutSeen && greg.view<SequenceCamera>().empty(), "while it plays its camera cut is the view, and lets go at the end");
    check(std::abs(greg.get<Light>(game.find(scene.idOf(lamp))).intensity - 10.0f) < 1e-3f, "me.playSequence played it to the end");
    check(std::abs(greg.get<TransformComponent>(director).position.x - 50.0f) < 1e-3f, "when me.sequenceEnd ran");
    session.stop();
    std::filesystem::remove_all(dir);
}

void particlesDemo() {
    const std::filesystem::path src = ENGINE_DEMO_ASSETS, dir = std::filesystem::temp_directory_path() / "eng_particles_demo";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::filesystem::copy(src / "scripts", dir / "scripts", std::filesystem::copy_options::recursive);
    AssetManager assets{dir};
    Scene scene(assets);
    json doc = json::parse(std::ifstream(src / "scenes" / "Particles.scene.json"));
    for (json& e : doc["entities"]) e.erase("MeshRenderer"); // meshes need a window
    scene_io::fromJson(scene, doc.dump());
    AudioEngine audio(AudioEngine::Output::Offline);
    Input players;
    ScriptSystem scripts(dir, players, audio);
    GameSession session(scene, scripts, players);
    auto& reg = scene.registry();
    const auto named = [&](std::string_view name) {
        for (auto [e, tag] : reg.view<const Tag>().each())
            if (tag.name == name) return e;
        return entt::entity{entt::null};
    };
    const auto countNamed = [&](std::string_view name) {
        int n = 0;
        for (auto [e, tag] : reg.view<const Tag>().each()) n += tag.name == name ? 1 : 0;
        return n;
    };
    for (auto [e, script] : reg.view<const Script>().each()) // scripts color their meshes: give them unloaded ones
        if (script.path == "firepit.swag" || script.path == "cannon.swag") reg.emplace<MeshRenderer>(e);
    const entt::entity hero = named("ThirdPersonPlayer");
    const auto step = [&](int n) {
        for (int i = 0; i < n; ++i) session.fixedUpdate(1.0f / 60.0f), session.frame(1.0f / 60.0f);
    };
    const auto walkTo = [&](float x, float z, int steps = 30) {
        reg.get<TransformComponent>(hero).position = {x, 1.0f, z};
        scene.syncBodyToTransform(hero);
        step(steps);
    };
    const auto alive = [&](std::string_view name) {
        const auto* st = reg.try_get<ParticleState>(named(name));
        return st ? st->count() : size_t{0};
    };
    scene.setSimulating(true);
    session.start(ProjectSettings{});
    walkTo(0, 10, 60);
    check(alive("Sparks") > 0 && !reg.get<ParticleEmitter>(named("Sparks")).playing, "Particles demo: fountain.swag fires the bursts itself (me.burst)");
    const float speed = reg.get<ParticleEmitter>(named("Sparks")).speed;
    const float rate = reg.get<ParticleEmitter>(named("Aura")).rate;
    step(40);
    check(reg.get<ParticleEmitter>(named("Sparks")).speed != speed && reg.get<ParticleEmitter>(named("Aura")).rate != rate,
          "Particles demo: scripts change me.particleSpeed and me.emitRate as they go");

    walkTo(-14, 2.2f, 10);
    check(!reg.get<ParticleEmitter>(named("Fire")).playing && !reg.get<ParticleEmitter>(named("Embers")).playing,
          "Particles demo: the firepit plate puts the fire out (fire.emitting = false)");
    walkTo(-14, 6);
    walkTo(-14, 2.2f, 5);
    check(reg.get<ParticleEmitter>(named("Fire")).playing && countNamed("Sparks") == 2, "...and lights it again, with world.effect(\"Sparks\")");
    walkTo(-14, 6, 200);
    check(countNamed("Sparks") == 1, "a world.effect removes itself once its particles are gone");

    walkTo(14, 2.2f, 10);
    check(alive("Confetti") > 0, "Particles demo: the cannon plate fires confetti.burst()");

    walkTo(0, 10);
    const entt::entity barrel = named("Barrel");
    const float y0 = reg.get<TransformComponent>(barrel).position.y;
    walkTo(reg.get<TransformComponent>(barrel).position.x, -7, 10);
    check(countNamed("Explosion") == 1 && countNamed("Smoke") == 2 && reg.get<TransformComponent>(barrel).position.y < y0 - 50,
          "Particles demo: walking into a barrel plays Explosion and Smoke (world.effect) and hides it");
    walkTo(0, 10, 300);
    check(countNamed("Explosion") == 0 && reg.get<TransformComponent>(barrel).position.y == y0, "...the effects clean up and the barrel comes back");

    for (const ScriptMessage& m : scripts.messages())
        if (m.kind != ScriptMessage::Kind::Print) std::printf("     %s:%d %s\n", m.file.c_str(), m.line, m.text.c_str());
    check(scripts.errorCount() == 0, "Particles demo: no script errors");
    session.stop();
    std::filesystem::remove_all(dir);
}
#endif

/// Particle systems (.fx.json): emitters start at their delays, the system goes once it has played out (or starts over).
void particleSystems() {
    Effect fx;
    fx.emitters.push_back(EffectEmitter::sprites("Sparks", particles::oneShot(*particles::preset("Sparks"))));
    fx.emitters.push_back(EffectEmitter::puffs("Smoke", CloudEffect{}));
    fx.emitters.back().delay = 0.5f, fx.emitters.back().offset = {0, 1, 0};
    fx.emitters.push_back(EffectEmitter::sprites("Off", ParticleEmitter{}));
    fx.emitters.back().enabled = false; // a forever emitter, but off: doesn't count
    const auto back = Effect::fromJson(fx.toJson());
    check(back && back->emitters.size() == 3 && back->emitters[1].kind == EffectEmitter::Kind::Cloud && back->emitters[1].delay == 0.5f &&
              back->emitters[1].offset.y == 1.0f && !back->emitters[2].enabled && back->emitters[0].particles.burstCount == fx.emitters[0].particles.burstCount,
          "a particle system saves and loads (emitters, kinds, delays, offsets, settings)");
    const float length = fx.length();
    check(length > 2.0f && std::isfinite(length) && !std::isfinite(Effect{{EffectEmitter::sprites("Fire", *particles::preset("Fire"))}}.length()),
          "its length: until the last particle and puff are gone (a forever emitter: forever)");

    AssetManager assets{{}};
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity player = effects::play(scene, std::make_shared<const Effect>(fx), {3, 0, 0});
    const auto children = [&] { return hierarchy::childrenOf(reg, player).size(); };
    check(reg.valid(player) && reg.all_of<Transient>(player) && children() == 1 && scene.clouds().empty(), "playing it starts what's due now (the sparks)");
    const auto run = [&](float seconds) {
        for (float t = 0; t < seconds; t += 0.05f) particles::update(reg, 0.05f), effects::update(scene, 0.05f), scene.tickClouds(0.05f);
    };
    run(0.6f);
    check(scene.clouds().size() == 1 && scene.clouds()[0].at.y == 1.0f && scene.clouds()[0].at.x == 3.0f && particles::alive(reg) > 0,
          "...the smoke puffs at its delay, at its offset");
    run(length);
    check(!reg.valid(player), "...and once it has played out, it's gone");
    const entt::entity looping = effects::play(scene, std::make_shared<const Effect>(fx), {}, true);
    run(length + 0.2f);
    check(reg.valid(looping) && reg.get<EffectPlayer>(looping).age < 1.0f && hierarchy::childrenOf(reg, looping).size() == 1, "Loop: it starts over");
}

void particleEmitters() {
    using P = ParticleEmitter;
    AssetManager assets{{}};
    Scene scene(assets);
    auto& reg = scene.registry();
    const auto make = [&](P p) {
        const entt::entity e = scene.create("Emitter");
        reg.emplace<P>(e, std::move(p));
        return e;
    };
    const auto run = [&](float seconds) {
        for (int i = 0, n = static_cast<int>(std::lround(seconds * 60.0f)); i < n; ++i) particles::update(reg, 1.0f / 60.0f);
    };
    const auto count = [&](entt::entity e) { return reg.get<ParticleState>(e).count(); };

    P saved;
    saved.mode = P::Mode::Burst, saved.shape = P::Shape::Box, saved.burstCount = 7, saved.colorEnd = {1, 2, 3, 4}, saved.fadeOut = 1.25f;
    saved.material = P::kLit, saved.worldSpace = false;
    const EntityId id = scene.idOf(make(saved));
    const std::string text = scene_io::toJson(scene);
    scene_io::fromJson(scene, text);
    const P& back = reg.get<P>(scene.find(id));
    check(back.mode == P::Mode::Burst && back.shape == P::Shape::Box && back.burstCount == 7 && back.colorEnd.b == 3 && back.fadeOut == 1.25f &&
              back.material == P::kLit && !back.worldSpace && scene_io::toJson(scene) == text,
          "ParticleEmitter round-trips");
    scene.clear();

    P steady;
    steady.rate = 40.0f, steady.lifetime = 10.0f, steady.lifetimeRandom = 0.0f;
    const entt::entity a = make(steady);
    steady.maxParticles = 25;
    const entt::entity capped = make(steady);
    steady.maxParticles = 1000, steady.lifetime = 0.5f;
    const entt::entity shortLived = make(steady);
    run(1.0f);
    check(count(a) >= 39 && count(a) <= 41, "Continuous: 40 per second");
    check(count(capped) == 25, "Max Alive caps it");
    check(count(shortLived) >= 19 && count(shortLived) <= 21, "particles die at the end of their lifetime");

    P burst;
    burst.mode = P::Mode::Burst, burst.burstCount = 30, burst.burstInterval = 0.0f, burst.lifetime = 0.5f, burst.lifetimeRandom = 0.0f;
    const entt::entity b = make(burst);
    particles::update(reg, 1.0f / 60.0f);
    const size_t first = count(b);
    run(1.0f);
    const size_t later = count(b);
    particles::reset(reg, b);
    particles::update(reg, 1.0f / 60.0f);
    check(first == 30 && later == 0 && count(b) == 30, "Burst fires once (interval 0); Reset fires it again");
    burst.burstInterval = 0.25f, burst.lifetime = 10.0f;
    const entt::entity repeating = make(burst);
    run(1.0f);
    check(count(repeating) >= 120 && count(repeating) <= 150, "Burst repeats every interval");

    P falling;
    falling.mode = P::Mode::Burst, falling.burstCount = 1, falling.burstInterval = 0.0f, falling.speed = 0.0f, falling.gravity = 1.0f;
    falling.lifetime = 5.0f, falling.lifetimeRandom = 0.0f, falling.fadeIn = 2.0f;
    const entt::entity f = make(falling);
    reg.get<TransformComponent>(f).position = {0, 10, 0};
    run(1.0f);
    const Instance& card = reg.get<ParticleState>(f).instances.at(0);
    check(card.model[13] < 6.0f && card.model[13] > 4.5f, "gravity pulls them down about 4.9 m in a second");
    check(card.tint[3] > 0.4f && card.tint[3] < 0.6f, "Fade In: half faded in at half of its fade time");

    P local = falling;
    local.gravity = 0.0f, local.worldSpace = false;
    const entt::entity l = make(local), w = make(falling);
    reg.get<P>(w).gravity = 0.0f;
    run(0.1f);
    reg.get<TransformComponent>(l).position.x = 5.0f;
    reg.get<TransformComponent>(w).position.x = 5.0f;
    run(0.1f);
    check(reg.get<ParticleState>(l).instances.at(0).model[12] == 5.0f && reg.get<ParticleState>(w).instances.at(0).model[12] == 0.0f,
          "World Space off: they move with the emitter; on: they stay behind");

    bool presets = !particles::presetNames().empty() && !particles::preset("nope");
    for (const std::string_view name : particles::presetNames()) presets = presets && particles::preset(name).has_value();
    check(presets && particles::preset("fIrE").has_value(), "every built-in effect exists, found in any case");

    P quiet;
    quiet.playing = false, quiet.lifetime = 0.5f, quiet.lifetimeRandom = 0.0f;
    const entt::entity q = make(quiet);
    particles::update(reg, 1.0f / 60.0f);
    particles::emit(reg, q, 12);
    particles::update(reg, 1.0f / 60.0f);
    check(count(q) == 12, "particles::emit spawns on demand, even while not emitting");

    const entt::entity shot = make(particles::oneShot(*particles::preset("Sparks")));
    const entt::entity steadyShot = make(particles::oneShot(*particles::preset("Fire")));
    particles::update(reg, 1.0f / 60.0f);
    const bool early = particles::finished(reg).empty();
    run(3.0f);
    const auto done = particles::finished(reg);
    check(early && std::ranges::find(done, shot) != done.end() && std::ranges::find(done, steadyShot) != done.end() &&
              std::ranges::find(done, a) == done.end(),
          "one-shot effects (a burst, a second of a continuous one) report finished once their particles are gone");

    P sized;
    sized.mode = P::Mode::Burst, sized.burstCount = 1, sized.burstInterval = 0.0f, sized.speed = 0.0f, sized.sizeStart = sized.sizeEnd = 2.0f, sized.sizeRandom = 0.0f;
    const entt::entity big = make(sized);
    reg.get<TransformComponent>(big).scale = {3, 3, 3};
    particles::update(reg, 1.0f / 60.0f);
    check(std::fabs(reg.get<ParticleState>(big).instances.at(0).model[0] - 6.0f) < 1e-4f, "the emitter's scale scales its particles (2 m x 3)");
    reg.get<P>(big).sizeStart = 500.0f;
    const std::string bigText = scene_io::toJson(scene);
    scene_io::fromJson(scene, bigText);
    bool kept = false;
    for (auto [e, pe] : reg.view<const P>().each()) kept |= pe.sizeStart == 500.0f;
    check(kept, "...and sizes go well past 100 m (a 500 m particle saves and loads)");

    reg.remove<P>(l);
    particles::update(reg, 1.0f / 60.0f);
    check(!reg.all_of<ParticleState>(l), "removing the emitter drops its particles");
    check(particles::alive(reg) > 0, "particles::alive counts them");

    // Light components round-trip.
    const entt::entity lamp = scene.create("Lamp");
    reg.emplace<Light>(lamp, Light{{10, 20, 30, 255}, 12.5f, 20.0f, 0.3f, 0.4f});
    const EntityId lampId = scene.idOf(lamp);
    scene_io::fromJson(scene, scene_io::toJson(scene));
    const Light& lampBack = reg.get<Light>(scene.find(lampId));
    check(lampBack.color.g == 20 && lampBack.intensity == 12.5f && lampBack.range == 20.0f && lampBack.radius == 0.3f && lampBack.flicker == 0.4f, "Light round-trips");

    // Spot lights, light functions and the physical camera round-trip; the lens maths.
    {
        Light spot{{255, 255, 255, 255}, 5.0f, 9.0f, 0.1f, 0.0f, Light::Type::Spot, 12.0f, 25.0f, Light::Function::Leaves, 2.0f, 0.5f, 0.6f};
        const entt::entity s = scene.create("Spot");
        reg.emplace<Light>(s, spot);
        const entt::entity c = scene.create("Cine");
        CameraComponent cine;
        cine.physical = true, cine.sensorWidth = 24.89f, cine.sensorHeight = 18.66f, cine.focalLength = 85.0f;
        cine.depthOfField = true, cine.aperture = 1.8f, cine.focusDistance = 3.5f, cine.autoFocus = true, cine.maxBlur = 3.0f;
        reg.emplace<CameraComponent>(c, cine);
        const EntityId sid = scene.idOf(s), cid = scene.idOf(c);
        scene_io::fromJson(scene, scene_io::toJson(scene));
        const Light& sb = reg.get<Light>(scene.find(sid));
        check(sb.type == Light::Type::Spot && sb.innerAngle == 12.0f && sb.outerAngle == 25.0f && sb.function == Light::Function::Leaves && sb.functionScale == 2.0f &&
                  sb.functionSpeed == 0.5f && sb.functionIntensity == 0.6f,
              "a spot light with a light function round-trips");
        const auto& cb = reg.get<CameraComponent>(scene.find(cid));
        check(cb.physical && cb.sensorWidth == 24.89f && cb.focalLength == 85.0f && cb.depthOfField && cb.aperture == 1.8f && cb.focusDistance == 3.5f && cb.autoFocus &&
                  cb.maxBlur == 3.0f,
              "a physical camera with depth of field round-trips");

        CameraComponent ff;
        ff.physical = true, ff.focalLength = 50.0f; // full frame 50 mm: 27 degrees vertical
        check(std::abs(lens::verticalFov(ff) - 26.99f) < 0.05f, "full frame 50 mm sees 27 degrees vertically");
        check(std::abs(lens::verticalFov(ff, 2.39f) - 2.0f * std::atan(36.0f / 2.39f / 100.0f) * RAD2DEG) < 0.01f, "a wider view crops the sensor's height");
        CameraComponent plain; // non-physical: fov stays, and gives the matching lens
        check(lens::verticalFov(plain, 1.5f) == plain.fov && std::abs(lens::focalLength(plain) - 24.0f / (2.0f * std::tan(30.0f * DEG2RAD))) < 0.01f, "a plain camera keeps its fov");
        ff.depthOfField = true, ff.aperture = 2.0f, ff.focusDistance = 5.0f;
        const auto d = lens::depthOfField(ff);
        // thin lens: c = f^2 / (N (s - f)) * |d - s| / d; at infinity 0.05^2 / (2 * 4.95) = 0.2525 mm over 24 mm
        check(d && std::abs(d->cocScale - 0.0025f / (2.0f * 4.95f) / 0.024f) < 1e-5f, "the circle of confusion is the thin lens's");
        check(std::abs(lens::hyperfocal(ff) - (0.0025f / (2.0f * 0.000016f) + 0.05f)) < 0.5f, "hyperfocal distance");
        check(!lens::depthOfField(plain), "no depth of field unless asked");

        // Spot cone and the time-based light functions (pointLightOf).
        const hierarchy::Pose down{{0, 3, 0}, QuaternionFromAxisAngle({1, 0, 0}, -PI / 2)};
        const PointLight pl = pointLightOf(spot, down, 0.0f, 0.0f);
        check(Vector3Distance(pl.direction, {0, -1, 0}) < 1e-4f && std::abs(pl.cosOuter - std::cos(25.0f * DEG2RAD)) < 1e-5f && pl.pattern == 2,
              "a spot points along its forward with its cone, Leaves as pattern 2");
        Light pulse{};
        pulse.function = Light::Function::Pulse;
        check(pointLightOf(pulse, down, 0.0f, 0.75f).color.x < 0.01f && pointLightOf(pulse, down, 0.0f, 0.25f).color.x > 1.0f, "Pulse goes dark and bright");
        pulse.functionIntensity = 0.25f; // a quarter of the swing: never below 75%
        check(std::abs(pointLightOf(pulse, down, 0.0f, 0.75f).color.x - 0.75f * pointLightOf(pulse, down, 0.0f, 0.25f).color.x) < 0.01f,
              "Function intensity scales the pulse's depth");
        spot.functionIntensity = 0.5f;
        check(std::abs(pointLightOf(spot, down, 0.0f, 0.0f).patternIntensity - 0.5f) < 1e-6f, "and a pattern's");
        Light siren{};
        siren.function = Light::Function::Siren;
        const hierarchy::Pose level{{0, 1, 0}, QuaternionIdentity()};
        check(Vector3Distance(pointLightOf(siren, level, 0.0f, 0.0f).direction, pointLightOf(siren, level, 0.0f, 0.25f).direction) > 1.0f,
              "a Siren turns its beam");
    }

    // Post Process components: round trip, which applies, and what they replace.
    {
        const entt::entity va = scene.create("Level Look"), vb = scene.create("Cave");
        PostProcess look;
        look.priority = 2, look.overrides.bloom = look.overrides.reflections = true, look.settings.bloom.intensity = 0.7f;
        look.settings.reflections.enabled = true, look.settings.reflections.steps = 48;
        look.settings.effects = {PostEffect::of("engine:post/Outline.post.glsl")};
        reg.emplace<PostProcess>(va, look);
        PostProcess cave;
        cave.unbound = false, cave.priority = 5, cave.overrides.exposure = true, cave.exposure = 0.4f;
        reg.emplace<PostProcess>(vb, cave);
        reg.get<TransformComponent>(vb).position = {100, 0, 0}, reg.get<TransformComponent>(vb).scale = {10, 6, 10};
        const EntityId aid = scene.idOf(va), bid = scene.idOf(vb);
        scene_io::fromJson(scene, scene_io::toJson(scene));
        const auto& la = reg.get<PostProcess>(scene.find(aid));
        check(la.priority == 2 && la.overrides.bloom && la.overrides.reflections && !la.overrides.effects && la.settings.bloom.intensity == 0.7f &&
                  la.settings.reflections.steps == 48 && la.settings.effects.size() == 1,
              "a Post Process round-trips (priority, ticked sections, its settings)");
        check(activePostProcess(scene, {0, 1, 0}) == &la, "away from the cave: the unbound one applies");
        check(activePostProcess(scene, {102, 1, -3}) == &reg.get<PostProcess>(scene.find(bid)), "inside the cave's box its higher priority wins");
        check(activePostProcess(scene, {100, 4, 0}) == &la, "above the box (6 m tall, centred): outside again");
        PostSettings project;
        project.bloom.intensity = 0.1f, project.effects = {PostEffect::of("engine:post/CRT.post.glsl")};
        const PostSettings merged = applyPostProcess(project, la);
        check(merged.bloom.intensity == 0.7f && merged.reflections.enabled && merged.effects.size() == 1 && merged.effects[0].shader.ends_with("CRT.post.glsl"),
              "ticked sections replace the project's, the rest stay");
        reg.destroy(scene.find(aid)), reg.destroy(scene.find(bid));
    }
}

/// Splines and cloud banks: the curve passes through its points, and both components (and the world's cloud
/// settings) save and load.
void splinesAndClouds() {
    Spline sp{{{{0, 0, 0}, 1.0f}, {{10, 0, 0}, 2.0f}, {{10, 0, 10}, 1.0f}}, false};
    check(spline::spans(sp) == 2 && Vector3Distance(spline::at(sp, 1.0f), {10, 0, 0}) < 1e-3f && Vector3Distance(spline::at(sp, 2.0f), {10, 0, 10}) < 1e-3f,
          "a spline passes through its points");
    check(std::abs(spline::widthAt(sp, 1.0f) - 2.0f) < 1e-4f && spline::widthAt(sp, 0.5f) > 1.0f && spline::widthAt(sp, 0.5f) < 2.0f, "...widths blend between them");
    sp.closed = true;
    check(spline::spans(sp) == 3 && Vector3Distance(spline::at(sp, 3.0f), {0, 0, 0}) < 1e-3f, "a closed one comes back to the start");
    const auto samples = spline::sample(sp, MatrixTranslate(0, 50, 0), 4);
    check(samples.size() == 13 && std::abs(samples[4].position.y - 50.0f) < 1e-3f, "samples come out in world space");

    AssetManager assets{{}};
    Scene scene(assets);
    scene.world().clouds.enabled = true, scene.world().clouds.layers[0].coverage = 0.7f, scene.world().clouds.layerCount = 3, scene.world().clouds.layers[2].anvil = 0.5f, scene.world().clouds.wind = {1, 2, 3};
    const entt::entity e = scene.create("Bank");
    scene.registry().emplace<Spline>(e, sp);
    scene.registry().emplace<CloudBank>(e, CloudBank{.width = 321.0f, .fill = 0.4f});
    const std::string text = scene_io::toJson(scene);
    Scene back(assets);
    scene_io::fromJson(back, text);
    const entt::entity b = back.find(scene.idOf(e));
    const auto* bsp = back.registry().try_get<Spline>(b);
    const auto* bank = back.registry().try_get<CloudBank>(b);
    check(bsp && bsp->closed && bsp->points.size() == 3 && bsp->points[1].width == 2.0f && bsp->points[2].position.z == 10.0f, "a Spline saves and loads");
    check(bank && bank->width == 321.0f && bank->fill == 0.4f, "a CloudBank saves and loads");
    check(back.world().clouds.enabled && back.world().clouds.layers[0].coverage == 0.7f && back.world().clouds.layerCount == 3 && back.world().clouds.layers[2].anvil == 0.5f && back.world().clouds.wind.z == 3.0f, "World Settings > Volumetric Clouds save and load");
    check(scene_io::toJson(back) == text, "...byte-identical the second time");
}

int main() {
    simpleSun();
    splinesAndClouds();
    ids();
    scriptDevices();
    commands();
#ifdef ENGINE_DEMO_ASSETS
    devicesDemo(); // before tests register C++ systems that would run in its session
    particlesDemo();
    sequences();
    spawnedBodyMoves();
    buoyancy();
    interaction();
    hands();
    consoleAndStarts();
    coopEditing();
#ifdef ENGINE_DEMO_ASSETS
    arenaDemo();
#endif
#endif
    debugDrawing();
    editorPieces();
    assetCatalog();
    roundTrip();
    particleEmitters();
    particleSystems();
    upgrades();
    inputs();
    players();
    splitScreen();
    gameCode();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
