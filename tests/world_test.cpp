// Headless: plugins (descriptors, enabling, dependencies, start/stop order, content keys, scene
// subsystem settings kept while a plugin is off) and the world partition.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <engine/assets/AssetManager.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/scene/SceneSubsystem.hpp>
#include <engine/scene/WorldPartition.hpp>

using namespace eng;
namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) ++failures;
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
}

std::vector<std::string> events; // modules starting and stopping, in order

struct Weather final : SceneSubsystem {
    using SceneSubsystem::SceneSubsystem;
    float rain = 0.0f;
    const char* settingsKey() const override { return "climate"; } // "weather" is the engine's own (World Settings > Weather)
    void readSettings(const nlohmann::json& j) override { rain = j.value("rain", 0.0f); }
    void writeSettings(nlohmann::json& j) const override { j = {{"rain", rain}}; }
    void resetSettings() override { rain = 0.0f; }
    std::optional<float> groundHeight(float, float) const override { return 3.0f; }
};

struct CoreModule final : plugins::Module {
    void startup() override { events.push_back("+Core"); }
    void shutdown() override { events.push_back("-Core"); }
};
struct WeatherModule final : plugins::Module {
    void startup() override {
        events.push_back("+Weather");
        scene_subsystems::add("Weather", [](Scene& s) { return std::make_unique<Weather>(s); });
    }
    void shutdown() override {
        events.push_back("-Weather");
        scene_subsystems::remove("Weather");
    }
};
struct WeatherEditorModule final : plugins::Module {};

void writePlugin(const fs::path& root, const std::string& name, bool onByDefault, std::vector<std::string> deps, std::vector<plugins::ModuleInfo> modules) {
    plugins::Descriptor d;
    d.name = name, d.enabledByDefault = onByDefault, d.dependencies = std::move(deps), d.modules = std::move(modules), d.dir = root / name;
    plugins::writeDescriptor(d);
}

void pluginsCore() {
    const fs::path dir = fs::temp_directory_path() / "eng_plugins_test";
    fs::remove_all(dir);
    using plugins::ModuleInfo, plugins::ModuleType;
    writePlugin(dir / "engine", "Core", true, {}, {{"CoreRuntime", ModuleType::Runtime}});
    writePlugin(dir / "engine", "Weather", false, {"Core"},
                {{"WeatherRuntime", ModuleType::Runtime}, {"WeatherEditor", ModuleType::Editor}, {"WeatherMissing", ModuleType::Runtime}});
    writePlugin(dir / "engine", "Broken", false, {"Nowhere"}, {});
    fs::create_directories(dir / "engine" / "Weather" / "content" / "textures");
    std::ofstream(dir / "engine" / "Weather" / "content" / "textures" / "rain.txt") << "drops";
    fs::create_directories(dir / "engine" / "Bad");
    std::ofstream(dir / "engine" / "Bad" / "Bad.plugin.json") << "{ not json";
    writePlugin(dir / "project" / "plugins", "Mine", false, {}, {});

    plugins::Manager& m = plugins::manager();
    m.setEngineDir(dir / "engine");
    m.load(dir / "project", {});
    check(m.plugins().size() == 4 && m.find("Mine") && m.find("Mine")->fromProject && !m.find("Core")->fromProject,
          "plugins are found in the engine's and the project's plugins/ (a bad descriptor is reported, not loaded)");
    check(!m.problems().empty(), "...with the bad one in problems()");
    check(m.enabled("Core") && m.running("Core") && !m.enabled("Weather") && !m.enabled("Mine"), "enabledByDefault decides when the project doesn't");
    check(events == std::vector<std::string>{"+Core"}, "an enabled plugin's modules start");

    m.load(dir / "project", {{"Weather", true}, {"Core", false}});
    check(m.enabled("Core") && m.enabled("Weather"), "a dependency is on while something needs it, whatever the project says");
    check(events == std::vector<std::string>{"+Core", "+Weather"}, "dependencies start first; already running modules aren't restarted");
    check(m.missingModules("Weather", true) == std::vector<std::string>{"WeatherMissing"} &&
              m.missingModules("Weather", false) == std::vector<std::string>{"WeatherMissing"},
          "modules this executable lacks are reported (editor ones only when asked)");

    AssetManager assets{dir / "project" / "assets"};
    check(assets.path("plugin:Weather/textures/rain.txt") == dir / "engine" / "Weather" / "content" / "textures" / "rain.txt" &&
              assets.keyOf(dir / "engine" / "Weather" / "content" / "textures" / "rain.txt") == "plugin:Weather/textures/rain.txt",
          "plugin:<Name>/<path> keys reach a plugin's content/ (and back)");

    m.load(dir / "project", {{"Broken", true}});
    check(!m.enabled("Broken") && !m.enabled("Weather"), "a plugin missing a dependency stays off");
    check(events.back() == "-Weather", "turning a plugin off stops its modules");
    m.shutdown();
    check(events.back() == "-Core", "shutdown stops the rest");
    fs::remove_all(dir);
}

void subsystems() {
    const fs::path dir = fs::temp_directory_path() / "eng_plugins_subsystems";
    fs::remove_all(dir);
    writePlugin(dir, "Weather", false, {}, {{"WeatherRuntime", plugins::ModuleType::Runtime}});
    plugins::Manager& m = plugins::manager();
    m.setEngineDir(dir);
    AssetManager assets{{}};
    Scene scene(assets);
    check(scene.subsystems().empty() && scene.groundHeight(0, 0) == 0.0f, "no plugins: no subsystems, no ground");

    m.load({}, {{"Weather", true}});
    auto* w = scene.subsystem<Weather>();
    check(w != nullptr && scene.groundHeight(5, 5) == 3.0f, "a running plugin's subsystem joins existing scenes (and answers ground queries)");
    if (!w) return;
    w->rain = 0.75f;
    const std::string saved = scene_io::toJson(scene);
    check(nlohmann::json::parse(saved)["world"]["climate"]["rain"] == 0.75f, "its settings save in the scene's world");

    m.load({}, {});
    check(scene.subsystem<Weather>() == nullptr && scene_io::toJson(scene) == saved, "plugin off: the subsystem goes, its settings stay in the level");
    Scene other(assets);
    scene_io::fromJson(other, saved);
    check(scene_io::toJson(other) == saved, "a level loaded while it's off saves its settings back unchanged");
    m.load({}, {{"Weather", true}});
    check(other.subsystem<Weather>() && other.subsystem<Weather>()->rain == 0.75f, "on again: they're handed back");
    other.clear();
    check(other.subsystem<Weather>()->rain == 0.0f && other.pluginSettings().size() == 1, "clear() resets them");
    m.shutdown();
    fs::remove_all(dir);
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

ENGINE_MODULE(CoreRuntime, CoreModule);
ENGINE_MODULE(WeatherRuntime, WeatherModule);
ENGINE_MODULE(WeatherEditor, WeatherEditorModule);

int main() {
    pluginsCore();
    subsystems();
    partition();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
