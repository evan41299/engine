#pragma once
// Package Game: builds the open project's game into a folder that runs anywhere, by running CMake
// on the engine's source (the project's C++ code/ is compiled into its game). The editor's Package
// Game window (File menu) drives it: tools first (CMake, a generator, a compiler, with each
// platform's defaults), then configure, build the `dist` target, and copy the result out.
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "Process.hpp"

namespace editor {

/// A build system CMake can write (cmake -G), with what it needs.
struct GeneratorInfo {
    const char* name;  // what -G takes
    const char* label; // shown in the window
    bool multiConfig;  // Visual Studio, Xcode: the configuration is picked at build time
    const char* note;  // shown under it when picked ("" for none)
};
/// A compiler, as CMake is told about it.
struct CompilerInfo {
    const char* label;
    const char* cCompiler;   // CMAKE_C_COMPILER ("" = the generator's own)
    const char* cxxCompiler; // CMAKE_CXX_COMPILER
    const char* toolset;     // -T for Visual Studio ("" = none)
    const char* probe;       // run with --version to see if it's installed ("" = comes with the generator)
};
/// This platform's choices; the first of each is the default.
[[nodiscard]] std::span<const GeneratorInfo> generators();
[[nodiscard]] std::span<const CompilerInfo> compilers();

struct PackageSettings {
    std::string cmake = {};     // "" = find it (PATH, then the CMake that built this editor)
    std::string generator = {}; // "" = this platform's default
    std::string compiler = {};  // its label; "" = the default
    bool shipping = true;       // Shipping: release, no dev tools. Development: optimized, with dev tools (Shift+F2)
    std::filesystem::path output = {};       // "" = <project>/Packaged/<platform>
    std::filesystem::path engineSource = {}; // "" = the source this editor was built from
    std::vector<std::string> plugins = {};   // the project's enabled plugins: only these are built in and packaged
};

/// What's on this machine. Slow (runs each tool's --version): call it off the UI thread.
struct ToolCheck {
    bool found = false;
    std::string path;    // what will be run
    std::string version; // first line of --version, or why it wasn't found
};
struct Toolchain {
    ToolCheck cmake, ninja, visualStudio;
    std::vector<std::pair<std::string, ToolCheck>> compilers; // by label
    bool engineSource = false; // CMakeLists.txt there
};
[[nodiscard]] Toolchain detectTools(const PackageSettings& s);

/// The settings with their blanks filled in for this platform and project.
struct PackagePlan {
    const GeneratorInfo* generator;
    const CompilerInfo* compiler;
    std::string cmake, config; // "Release" or "RelWithDebInfo"
    std::filesystem::path source, build, output, project;
    std::vector<std::vector<std::string>> commands; // configure, then build
};
[[nodiscard]] PackagePlan planPackage(const std::filesystem::path& project, const PackageSettings& s, const Toolchain& tools);
/// "Demo" -> "Demo", "My Game!" -> "My_Game_": the executable's and dist folder's name (CMake's MAKE_C_IDENTIFIER).
[[nodiscard]] std::string gameId(std::string_view projectName);
/// [n/m] (Ninja) or [ nn%] (Makefiles) in a build line: progress 0..1.
[[nodiscard]] std::optional<float> buildProgress(std::string_view line);

/// One packaging run: the commands one after another, then the copy. Poll update() every frame.
class Packager {
public:
    enum class State { Idle, Configuring, Building, Copying, Done, Failed, Cancelled };
    void start(PackagePlan plan, std::string gameName);
    void update();
    void cancel();
    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] bool busy() const noexcept { return state_ == State::Configuring || state_ == State::Building || state_ == State::Copying; }
    [[nodiscard]] float progress() const noexcept { return progress_; } // < 0: unknown
    [[nodiscard]] const std::vector<std::string>& log() const noexcept { return log_; }
    [[nodiscard]] const std::filesystem::path& result() const noexcept { return result_; } // the packaged folder, once Done
    [[nodiscard]] double seconds() const noexcept;

private:
    void runStep();
    void fail(std::string why);
    PackagePlan plan_;
    std::string game_;
    size_t step_ = 0;
    State state_ = State::Idle;
    float progress_ = -1.0f;
    std::vector<std::string> log_;
    std::filesystem::path result_;
    std::unique_ptr<Process> process_;
    double started_ = 0, finished_ = 0;
};

} // namespace editor
