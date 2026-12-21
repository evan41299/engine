// New Plugin (Window > Plugins): the skeleton's files, and the manager finding it as a project plugin.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include <engine/plugin/Plugins.hpp>
#include <engine/project/Project.hpp>

#include "PluginsWindow.hpp"

namespace fs = std::filesystem;

int main() {
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        failures += ok ? 0 : 1;
        std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
    };
    const fs::path root = fs::temp_directory_path() / "eng_plugin_skeleton";
    fs::remove_all(root);
    auto project = eng::Project::create(root, "Skeleton");
    std::string error;
    check(project && createPluginSkeleton(*project, "Gadgets", "Handy things", true, &error), "New Plugin writes a skeleton");
    check(!createPluginSkeleton(*project, "9lives", "", false, &error) && !createPluginSkeleton(*project, "Bad Name", "", false, &error),
          "names must be C++-friendly");
    const fs::path dir = root / "plugins" / "Gadgets";
    check(fs::exists(dir / "source" / "Gadgets" / "src" / "GadgetsModule.cpp") && fs::exists(dir / "source" / "GadgetsEditor" / "src" / "GadgetsEditorModule.cpp") &&
              fs::is_directory(dir / "content"),
          "...with a runtime module, an editor module and content/");
    std::string code;
    { // closed before the folder is deleted (Windows won't delete open files)
        std::ifstream in(dir / "source" / "Gadgets" / "src" / "GadgetsModule.cpp");
        code.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    check(code.find("ENGINE_MODULE(Gadgets, GadgetsModule);") != std::string::npos && code.find("@NAME@") == std::string::npos, "...named throughout");

    eng::plugins::manager().setEngineDir(root / "no-engine-plugins");
    eng::plugins::manager().load(root, project->plugins);
    const auto* d = eng::plugins::manager().find("Gadgets");
    check(d && d->fromProject && d->modules.size() == 2 && eng::plugins::manager().enabled("Gadgets"), "the manager finds it in the project, on");
    check(!createPluginSkeleton(*project, "Gadgets", "", false, &error), "a taken name is refused");
    check(eng::plugins::manager().missingModules("Gadgets", true).size() == 2, "...and reports its modules as not built in until a rebuild");
    eng::plugins::manager().shutdown();
    std::error_code ec;
    fs::remove_all(root, ec);
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
