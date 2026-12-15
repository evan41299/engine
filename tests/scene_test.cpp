// Headless (no window): entity ids, scene/prefab round trips, file-format upgrades and input actions.
#include <cmath>
#include <cstdio>
#include <set>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

#include <engine/assets/AssetManager.hpp>
#include <engine/core/Input.hpp>
#include <engine/core/Migration.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>

using namespace eng;
using json = nlohmann::json;

namespace {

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

} // namespace

int main() {
    ids();
    roundTrip();
    upgrades();
    inputs();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
