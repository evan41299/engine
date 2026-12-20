#pragma once
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// Plugins, the way Unreal has them: optional features (terrain, ...) and anyone's own C++, kept out of
/// the engine core and turned on per project.
///
///     <engine>/plugins/Terrain/            engine plugins (shipped builds: plugins/ beside the executable)
///     <project>/plugins/MyThing/           a project's own plugins
///         MyThing.plugin.json              the descriptor (below)
///         source/<Module>/src/*.cpp        each module's C++ (include/ for headers others may use)
///         content/                         its assets: keys "plugin:MyThing/<path>"
///
///     {"name": "MyThing", "version": "1.0", "description": "...", "category": "Gameplay",
///      "enabledByDefault": false, "dependencies": ["Terrain"],
///      "modules": [{"name": "MyThing", "type": "runtime"}, {"name": "MyThingEditor", "type": "editor"}]}
///
/// Every discovered plugin's modules are compiled into the editor (runtime ones into packaged games too,
/// but only the project's enabled plugins: cmake/Plugins.cmake). A module registers itself:
///
///     struct MyThingModule : eng::plugins::Module {
///         void startup() override { /* register components, scene subsystems, editor panels... */ }
///         void shutdown() override { /* ...and remove them */ }
///     };
///     ENGINE_MODULE(MyThing, MyThingModule);
///
/// The manager starts the modules of enabled plugins (project.json "plugins": {"Terrain": true}, else
/// the descriptor's enabledByDefault), dependencies first, and stops them when they're turned off.
namespace eng::plugins {

enum class ModuleType { Runtime, Editor };

struct ModuleInfo {
    std::string name;
    ModuleType type = ModuleType::Runtime;
};

struct Descriptor {
    std::string name;
    std::string version = "1.0";
    std::string description;
    std::string category = "Other";
    std::string author;
    bool enabledByDefault = false;
    std::vector<std::string> dependencies;
    std::vector<ModuleInfo> modules;
    std::filesystem::path dir; // the folder holding <name>.plugin.json
    bool fromProject = false;  // in the project's plugins/ (else the engine's)

    [[nodiscard]] std::filesystem::path file() const { return dir / (name + ".plugin.json"); }
    [[nodiscard]] std::filesystem::path content() const { return dir / "content"; }
};

/// What a module does when its plugin is turned on and off.
class Module {
public:
    virtual ~Module() = default;
    virtual void startup() {}
    virtual void shutdown() {}
};
using ModuleFactory = std::unique_ptr<Module> (*)();

/// Called by ENGINE_MODULE: this module's code is in this executable.
bool registerModule(std::string_view module, ModuleFactory factory);
[[nodiscard]] bool compiledIn(std::string_view module);

/// Reads one descriptor. Its folder must be named like the plugin.
[[nodiscard]] std::optional<Descriptor> readDescriptor(const std::filesystem::path& file, std::string* error = nullptr);
/// Writes it back (the New Plugin wizard).
bool writeDescriptor(const Descriptor& d, std::string* error = nullptr);
/// Every plugin in <dir>/*/<name>.plugin.json.
[[nodiscard]] std::vector<Descriptor> discover(const std::filesystem::path& dir, bool fromProject, std::vector<std::string>* errors = nullptr);
/// The engine's plugins: plugins/ beside the executable (shipped), else the repo's.
[[nodiscard]] std::filesystem::path enginePluginDir();

class Manager {
public:
    /// Finds the engine's plugins (and the project's, when `projectRoot` isn't empty) and makes the
    /// running modules match: enabled plugins' modules start, dependencies first; others stop.
    /// `enabled` is project.json's "plugins" (missing names: the descriptor's enabledByDefault).
    void load(const std::filesystem::path& projectRoot, const std::map<std::string, bool>& enabled);
    /// Stops every module (last started first).
    void shutdown();
    /// Where to look for engine plugins (tests; default enginePluginDir()).
    void setEngineDir(std::filesystem::path dir) { engineDir_ = std::move(dir); }

    [[nodiscard]] const std::vector<Descriptor>& plugins() const noexcept { return plugins_; }
    [[nodiscard]] const Descriptor* find(std::string_view name) const;
    /// Turned on for this project (directly, or as a dependency of one that is).
    [[nodiscard]] bool enabled(std::string_view name) const;
    /// Its modules are running.
    [[nodiscard]] bool running(std::string_view name) const;
    /// Modules it declares that this executable doesn't have (editor modules don't count in a game).
    [[nodiscard]] std::vector<std::string> missingModules(std::string_view name, bool editor) const;
    /// What went wrong finding or starting plugins (bad descriptors, missing dependencies, cycles).
    [[nodiscard]] const std::vector<std::string>& problems() const noexcept { return problems_; }
    /// Its content/ folder ("" for an unknown plugin): AssetManager's "plugin:<name>/..." keys.
    [[nodiscard]] std::filesystem::path contentDir(std::string_view name) const;

private:
    std::filesystem::path engineDir_;
    std::vector<Descriptor> plugins_;
    std::vector<std::string> enabled_, problems_;
    struct Running {
        std::string plugin, module;
        std::unique_ptr<Module> instance;
    };
    std::vector<Running> running_; // in start order
};

/// The process's plugin manager.
[[nodiscard]] Manager& manager();

} // namespace eng::plugins

#define ENG_MODULE_CAT2(a, b) a##b
#define ENG_MODULE_CAT(a, b) ENG_MODULE_CAT2(a, b)
/// Registers a module of a plugin: ENGINE_MODULE(Terrain, TerrainModule). `Name` is the module's name
/// in the plugin descriptor.
#define ENGINE_MODULE(Name, Type)                                                                                          \
    [[maybe_unused]] static const bool ENG_MODULE_CAT(engModuleRegistered_, Name) = ::eng::plugins::registerModule( \
        #Name, []() -> std::unique_ptr<::eng::plugins::Module> { return std::make_unique<Type>(); })
