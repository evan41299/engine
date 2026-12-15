// Headless (no window): entity ids, scene/prefab round trips, file-format upgrades, input actions and
// C++ game components/systems (game/Registry.hpp).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <engine/assets/AssetManager.hpp>
#include <engine/core/Input.hpp>
#include <engine/core/Migration.hpp>
#include <engine/game/Registry.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>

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
    check(!input.down("jump", 1) && !input.pressed("jump", 1), "while the UI has focus, no player gets input");
    input.setBlocked(false);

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
    check(hierarchy::ownerOf(scene.registry(), child) == 1 && hierarchy::ownerOf(scene.registry(), loose) == 0,
          "ownership is inherited down the tree; unowned means player one");
    const std::string text = scene_io::toJson(scene);
    const EntityId cameraId = scene.idOf(child); // handles don't survive a reload; ids do
    check(json::parse(text)["entities"][0]["Owner"]["player"] == 2, "files count players from 1");
    scene_io::fromJson(scene, text);
    check(hierarchy::ownerOf(scene.registry(), scene.find(cameraId)) == 1, "ownership round-trips (and is still inherited)");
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

int main() {
    ids();
    roundTrip();
    upgrades();
    inputs();
    players();
    gameCode();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
