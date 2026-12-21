// Package Game: running tools (Process), the packaging plan for this platform, and progress parsing.
// ENGINE_TEST_PACKAGE=1 also packages the Demo for real (a full release build: minutes).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

#include "Packager.hpp"
#include "Process.hpp"

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}
bool has(const std::vector<std::string>& v, const std::string& s) { return std::ranges::find(v, s) != v.end(); }

} // namespace

int main() {
    namespace fs = std::filesystem;
    const std::string cmake = ENGINE_CMAKE_COMMAND;

    // Process: output (stdout and stderr) line by line, exit codes, stopping.
    {
        Process p;
        check(p.start({cmake, "-E", "echo", "hello packaging"}), "a tool starts");
        while (p.running()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const auto lines = p.takeLines();
        check(lines.size() == 1 && lines[0] == "hello packaging" && p.exitCode() == 0, "its output comes back line by line, with its exit code");
    }
    {
        const auto r = Process::run({cmake, "-E", "cat", "/no/such/file/here"});
        check(r && r->first != 0 && r->second.find("no/such/file") != std::string::npos, "errors (stderr) come back too, with a failing exit code");
    }
    check(!Process::run({"no-such-tool-anywhere-42", "--version"}), "a tool that isn't installed is reported as missing");
    {
        Process p;
        p.start({cmake, "-E", "sleep", "30"});
        const auto t0 = std::chrono::steady_clock::now();
        p.kill();
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        check(!p.running() && s < 3.0, "Cancel stops a running tool right away");
    }

    // Progress lines.
    using editor::buildProgress;
    check(buildProgress("[40/160] Building CXX object x.o") == 0.25f && buildProgress("[ 50%] Building CXX object") == 0.5f &&
              !buildProgress("-- Configuring done"),
          "build progress is read from Ninja's [n/m] and Makefiles' [ nn%]");
    check(editor::gameId("Demo") == "Demo" && editor::gameId("My Game!") == "My_Game_" && editor::gameId("3D Land") == "_3D_Land",
          "the game's folder name is the project name as an identifier (like CMake's)");

    // The plan: defaults for this platform, Shipping vs Development, one build folder per setup.
    const editor::Toolchain tools = editor::detectTools({});
    std::printf("     cmake: %s (%s); ninja: %s\n", tools.cmake.found ? "found" : "missing", tools.cmake.version.c_str(), tools.ninja.found ? "found" : "missing");
    check(tools.cmake.found && tools.engineSource, "detects CMake and the engine's source");
    const fs::path project = fs::path(ENGINE_SOURCE_DIR) / "projects" / "Demo";
    const auto ship = editor::planPackage(project, {}, tools), dev = editor::planPackage(project, {.shipping = false}, tools);
    const auto& cfg = ship.commands[0];
    std::printf("     default: %s, %s -> %s\n", ship.generator->label, ship.compiler->label, ship.build.filename().string().c_str());
    check(ship.generator == &editor::generators().front() || !tools.ninja.found, "the platform's default build system is preselected");
    check(has(cfg, "-DENGINE_DEV_TOOLS=OFF") && has(cfg, "-DCMAKE_BUILD_TYPE=Release") && has(dev.commands[0], "-DENGINE_DEV_TOOLS=ON") &&
              has(dev.commands[0], "-DCMAKE_BUILD_TYPE=RelWithDebInfo"),
          "Shipping builds without dev tools; Development keeps them");
    check(has(cfg, "-DENGINE_PROJECT=" + project.string()) && has(ship.commands[1], "dist"), "it builds this project's dist target");
    editor::PackageSettings withPlugins;
    withPlugins.plugins = {"Terrain", "Mine"};
    check(has(cfg, "-DENGINE_PLUGINS=NONE") && has(editor::planPackage(project, withPlugins, tools).commands[0], "-DENGINE_PLUGINS=Terrain;Mine"),
          "only the project's enabled plugins are built into the game");
    check(ship.build != dev.build && ship.build.parent_path() == project / ".engine" / "build", "a build folder per setup, kept in the project's .engine/");
    check(std::ranges::any_of(cfg, [](const std::string& a) { return a.starts_with("-DFETCHCONTENT_SOURCE_DIR_"); }),
          "libraries this editor already downloaded are reused (no downloads)");
    const auto clang = editor::planPackage(project, {.compiler = editor::compilers().back().label}, tools);
    check(editor::compilers().size() == 1 || clang.build != ship.build, "another compiler gets its own build folder");

    if (std::getenv("ENGINE_TEST_PACKAGE")) { // the real thing, into a temp folder
        const fs::path out = fs::temp_directory_path() / "eng_package_test";
        fs::remove_all(out);
        auto plan = editor::planPackage(project, {.output = out}, tools);
        editor::Packager pk;
        pk.start(plan, "Demo");
        while (pk.busy()) {
            pk.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        for (size_t i = pk.log().size() > 8 ? pk.log().size() - 8 : 0; i < pk.log().size(); ++i) std::printf("     | %s\n", pk.log()[i].c_str());
        std::printf("     packaged in %.0f s\n", pk.seconds());
        check(pk.state() == editor::Packager::State::Done && fs::exists(out / "Demo" / "project.json") && fs::exists(out / "Demo" / "content"),
              "Package: the Demo builds into a folder with the game, its project and the engine content");
    }

    std::printf(failures ? "FAILED (%d failed)\n" : "ALL PASSED\n", failures);
    return failures ? 1 : 0;
}
