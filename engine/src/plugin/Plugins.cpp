#include "engine/plugin/Plugins.hpp"

#include <algorithm>
#include <fstream>
#include <functional>
#include <unordered_map>

#include <nlohmann/json.hpp>
#include <raylib.h>

#include "engine/core/Platform.hpp"

namespace eng::plugins {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

std::unordered_map<std::string, ModuleFactory>& registry() {
    static std::unordered_map<std::string, ModuleFactory> modules;
    return modules;
}

void fail(std::string* error, std::string text) {
    if (error) *error = std::move(text);
}

} // namespace

bool registerModule(std::string_view module, ModuleFactory factory) {
    registry().insert_or_assign(std::string(module), factory);
    return true;
}

bool compiledIn(std::string_view module) { return registry().contains(std::string(module)); }

std::optional<Descriptor> readDescriptor(const fs::path& file, std::string* error) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return fail(error, "can't read " + utf8(file)), std::nullopt;
    try {
        const json j = json::parse(in);
        Descriptor d;
        d.dir = file.parent_path();
        d.name = j.value("name", std::string());
        if (d.name.empty() || d.name + ".plugin.json" != utf8(file.filename()))
            return fail(error, utf8(file) + ": \"name\" must match the file name (<name>.plugin.json)"), std::nullopt;
        d.version = j.value("version", d.version);
        d.description = j.value("description", d.description);
        d.category = j.value("category", d.category);
        d.author = j.value("author", d.author);
        d.enabledByDefault = j.value("enabledByDefault", d.enabledByDefault);
        for (const json& dep : j.value("dependencies", json::array()))
            if (dep.is_string()) d.dependencies.push_back(dep.get<std::string>());
        for (const json& m : j.value("modules", json::array())) {
            ModuleInfo info{m.value("name", std::string()), m.value("type", std::string("runtime")) == "editor" ? ModuleType::Editor : ModuleType::Runtime};
            if (info.name.empty()) return fail(error, utf8(file) + ": a module without a name"), std::nullopt;
            d.modules.push_back(std::move(info));
        }
        return d;
    } catch (const json::exception& ex) {
        return fail(error, utf8(file) + ": " + ex.what()), std::nullopt;
    }
}

bool writeDescriptor(const Descriptor& d, std::string* error) {
    json modules = json::array();
    for (const ModuleInfo& m : d.modules) modules.push_back({{"name", m.name}, {"type", m.type == ModuleType::Editor ? "editor" : "runtime"}});
    const json j{{"name", d.name},
                 {"version", d.version},
                 {"description", d.description},
                 {"category", d.category},
                 {"author", d.author},
                 {"enabledByDefault", d.enabledByDefault},
                 {"dependencies", d.dependencies},
                 {"modules", modules}};
    std::error_code ec;
    fs::create_directories(d.dir, ec);
    std::ofstream out(d.file(), std::ios::binary);
    if (!(out << j.dump(2) << '\n')) return fail(error, "can't write " + utf8(d.file())), false;
    return true;
}

std::vector<Descriptor> discover(const fs::path& dir, bool fromProject, std::vector<std::string>* errors) {
    std::vector<Descriptor> out;
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(dir, ec)) return out;
    for (const fs::directory_entry& sub : fs::directory_iterator(dir, ec)) {
        if (!sub.is_directory(ec)) continue;
        const fs::path file = sub.path() / (utf8(sub.path().filename()) + ".plugin.json");
        if (!fs::exists(file, ec)) continue;
        std::string error;
        if (auto d = readDescriptor(file, &error)) {
            d->fromProject = fromProject;
            out.push_back(std::move(*d));
        } else if (errors) {
            errors->push_back(error);
        }
    }
    std::ranges::sort(out, {}, &Descriptor::name);
    return out;
}

fs::path enginePluginDir() {
    static const fs::path dir = [] {
        std::error_code ec;
        const fs::path beside = fs::path(GetApplicationDirectory()) / "plugins";
        return fs::is_directory(beside, ec) ? beside : fs::path(ENGINE_PLUGIN_DIR);
    }();
    return dir;
}

// ---- Manager ---------------------------------------------------------------------------------

const Descriptor* Manager::find(std::string_view name) const {
    const auto it = std::ranges::find(plugins_, name, &Descriptor::name);
    return it == plugins_.end() ? nullptr : &*it;
}

bool Manager::enabled(std::string_view name) const { return std::ranges::find(enabled_, name) != enabled_.end(); }

bool Manager::running(std::string_view name) const { return std::ranges::any_of(running_, [&](const Running& r) { return r.plugin == name; }); }

std::vector<std::string> Manager::missingModules(std::string_view name, bool editor) const {
    std::vector<std::string> out;
    if (const Descriptor* d = find(name))
        for (const ModuleInfo& m : d->modules)
            if ((editor || m.type == ModuleType::Runtime) && !compiledIn(m.name)) out.push_back(m.name);
    return out;
}

fs::path Manager::contentDir(std::string_view name) const {
    const Descriptor* d = find(name);
    return d ? d->content() : fs::path{};
}

void Manager::load(const fs::path& projectRoot, const std::map<std::string, bool>& choices) {
    problems_.clear();
    plugins_ = discover(engineDir_.empty() ? enginePluginDir() : engineDir_, false, &problems_);
    // A project's own plugins; a shipped game's are already among the engine's (one plugins/ folder).
    for (Descriptor& d : discover(projectRoot.empty() ? fs::path{} : projectRoot / "plugins", true, &problems_)) {
        if (const Descriptor* same = find(d.name)) {
            if (same->dir != d.dir) problems_.push_back("Two plugins are called " + d.name + ": the engine's is used");
            continue;
        }
        plugins_.push_back(std::move(d));
    }

    // Enabled: asked for (or on by default), plus everything they depend on; dependencies first.
    std::vector<std::string> order;
    std::vector<std::string> visiting;
    const std::function<bool(const std::string&, const std::string&)> visit = [&](const std::string& name, const std::string& wantedBy) {
        if (std::ranges::find(order, name) != order.end()) return true;
        if (std::ranges::find(visiting, name) != visiting.end()) {
            problems_.push_back("Plugins depend on each other in a circle through " + name);
            return false;
        }
        const Descriptor* d = find(name);
        if (!d) {
            problems_.push_back(wantedBy.empty() ? "No plugin called " + name : wantedBy + " needs the plugin " + name + ", which isn't installed");
            return false;
        }
        visiting.push_back(name);
        bool ok = true;
        for (const std::string& dep : d->dependencies) ok = visit(dep, name) && ok;
        visiting.pop_back();
        if (ok) order.push_back(name);
        return ok;
    };
    for (const Descriptor& d : plugins_) {
        const auto it = choices.find(d.name);
        if (it != choices.end() ? it->second : d.enabledByDefault) visit(d.name, {});
    }
    for (const auto& [name, on] : choices)
        if (on && !find(name)) problems_.push_back("The project turns on " + name + ", which isn't installed");
    enabled_ = order;

    // Stop what's no longer wanted (last started first), then start what's new, in order.
    for (auto it = running_.rbegin(); it != running_.rend();) {
        if (enabled(it->plugin)) {
            ++it;
            continue;
        }
        TraceLog(LOG_INFO, "PLUGINS: stopping %s (%s)", it->module.c_str(), it->plugin.c_str());
        it->instance->shutdown();
        it = decltype(it)(running_.erase(std::next(it).base()));
    }
    for (const std::string& name : order) {
        for (const ModuleInfo& m : find(name)->modules) {
            if (std::ranges::any_of(running_, [&](const Running& r) { return r.module == m.name; })) continue;
            const auto factory = registry().find(m.name);
            if (factory == registry().end()) continue; // not in this executable (an editor module in a game, or not built yet)
            Running r{name, m.name, factory->second()};
            TraceLog(LOG_INFO, "PLUGINS: starting %s (%s)", m.name.c_str(), name.c_str());
            r.instance->startup();
            running_.push_back(std::move(r));
        }
    }
    for (const std::string& p : problems_) TraceLog(LOG_WARNING, "PLUGINS: %s", p.c_str());
}

void Manager::shutdown() {
    while (!running_.empty()) {
        running_.back().instance->shutdown();
        running_.pop_back();
    }
    enabled_.clear();
}

Manager& manager() {
    static Manager m;
    return m;
}

} // namespace eng::plugins
