#include "Packager.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>

#include <engine/core/Platform.hpp>

namespace editor {

namespace fs = std::filesystem;

namespace {

#if defined(_WIN32)
constexpr GeneratorInfo kGenerators[] = {
    {"Visual Studio 17 2022", "Visual Studio 2022", true, ""},
    {"Visual Studio 16 2019", "Visual Studio 2019", true, ""},
    {"Ninja", "Ninja", false, "Needs the compiler's environment: start the editor from a \"Developer Command Prompt for VS\""},
};
constexpr CompilerInfo kCompilers[] = {
    {"MSVC", "", "", "", ""},
    {"Clang (clang-cl)", "clang-cl", "clang-cl", "ClangCL", "clang-cl"},
};
constexpr const char* kPlatform = "Windows";
#elif defined(__APPLE__)
constexpr GeneratorInfo kGenerators[] = {
    {"Ninja", "Ninja", false, ""},
    {"Unix Makefiles", "Makefiles", false, ""},
    {"Xcode", "Xcode", true, ""},
};
constexpr CompilerInfo kCompilers[] = {{"Apple Clang", "", "", "", "clang++"}};
constexpr const char* kPlatform = "Mac";
#else
constexpr GeneratorInfo kGenerators[] = {
    {"Ninja", "Ninja", false, ""},
    {"Unix Makefiles", "Makefiles", false, ""},
};
constexpr CompilerInfo kCompilers[] = {
    {"GCC", "gcc", "g++", "", "g++"},
    {"Clang", "clang", "clang++", "", "clang++"},
};
constexpr const char* kPlatform = "Linux";
#endif

ToolCheck probe(const std::string& exe) {
    if (exe.empty()) return {};
    if (const auto r = Process::run({exe, "--version"}, 10.0); r && r->first == 0) {
        std::string first = r->second.substr(0, r->second.find('\n'));
        return {true, exe, first};
    }
    return {false, exe, "not found"};
}

std::string slug(std::string_view s) {
    std::string out;
    for (const char c : s) out += std::isalnum(static_cast<unsigned char>(c)) ? static_cast<char>(std::tolower(static_cast<unsigned char>(c))) : '-';
    return out;
}

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

} // namespace

std::span<const GeneratorInfo> generators() { return kGenerators; }
std::span<const CompilerInfo> compilers() { return kCompilers; }

std::string gameId(std::string_view name) {
    std::string id;
    for (const char c : name) id += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
    if (id.empty() || std::isdigit(static_cast<unsigned char>(id.front()))) id.insert(id.begin(), '_');
    return id;
}

Toolchain detectTools(const PackageSettings& s) {
    Toolchain t;
    // CMake: the one set, else on PATH, else the one that built this editor.
    if (!s.cmake.empty()) t.cmake = probe(s.cmake);
    else if (t.cmake = probe("cmake"); !t.cmake.found) t.cmake = probe(ENGINE_CMAKE_COMMAND);
    t.ninja = probe("ninja");
#ifdef _WIN32
    if (const char* pf = std::getenv("ProgramFiles(x86)")) {
        const fs::path vswhere = fs::path(pf) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe";
        std::error_code ec;
        if (fs::exists(vswhere, ec))
            if (const auto r = Process::run({vswhere.string(), "-latest", "-products", "*", "-requires",
                                             "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "displayName"});
                r && r->first == 0 && !r->second.empty())
                t.visualStudio = {true, vswhere.string(), r->second.substr(0, r->second.find_first_of("\r\n"))};
    }
    if (!t.visualStudio.found) t.visualStudio.version = "Visual Studio with \"Desktop development with C++\" wasn't found";
#endif
    for (const CompilerInfo& c : kCompilers) {
        ToolCheck check = *c.probe ? probe(c.probe) : ToolCheck{true, "", "comes with the generator"};
#ifdef _WIN32
        if (!*c.probe) check = t.visualStudio.found ? ToolCheck{true, "", t.visualStudio.version} : ToolCheck{false, "", t.visualStudio.version};
#endif
        t.compilers.emplace_back(c.label, check);
    }
    const fs::path src = s.engineSource.empty() ? fs::path(ENGINE_SOURCE_DIR) : s.engineSource;
    std::error_code ec;
    t.engineSource = fs::exists(src / "CMakeLists.txt", ec) && fs::exists(src / "engine", ec);
    return t;
}

PackagePlan planPackage(const fs::path& project, const PackageSettings& s, const Toolchain& tools) {
    PackagePlan p;
    p.generator = &kGenerators[0];
    for (const GeneratorInfo& g : kGenerators)
        if (s.generator == g.name) p.generator = &g;
#if !defined(_WIN32)
    if (s.generator.empty() && !tools.ninja.found) p.generator = &kGenerators[1]; // no Ninja: Makefiles
#endif
    p.compiler = &kCompilers[0];
    for (const CompilerInfo& c : kCompilers)
        if (s.compiler == c.label) p.compiler = &c;
    p.cmake = tools.cmake.found ? tools.cmake.path : (s.cmake.empty() ? std::string("cmake") : s.cmake);
    p.config = s.shipping ? "Release" : "RelWithDebInfo";
    p.project = project;
    p.source = s.engineSource.empty() ? fs::path(ENGINE_SOURCE_DIR) : s.engineSource;
    // One build folder per setup, kept between packages: the next one only rebuilds what changed.
    p.build = project / ".engine" / "build" / ((s.shipping ? "shipping-" : "development-") + slug(p.generator->label) + "-" + slug(p.compiler->label));
    p.output = s.output.empty() ? project / "Packaged" / kPlatform : s.output;

    std::vector<std::string> configure{p.cmake, "-S", eng::utf8(p.source), "-B", eng::utf8(p.build), "-G", p.generator->name,
                                       "-DCMAKE_BUILD_TYPE=" + p.config, "-DENGINE_PROJECT=" + eng::utf8(project),
                                       std::string("-DENGINE_DEV_TOOLS=") + (s.shipping ? "OFF" : "ON"), "-DENGINE_BUILD_TESTS=OFF",
                                       std::string("-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=") + (s.shipping ? "ON" : "OFF")};
    { // only the project's plugins go in the game (cmake/Plugins.cmake); NONE: no plugins at all
        std::string list;
        for (const std::string& name : s.plugins) list += (list.empty() ? "" : ";") + name;
        configure.push_back("-DENGINE_PLUGINS=" + (list.empty() ? std::string("NONE") : list));
    }
    if (p.generator->multiConfig) configure.push_back("-DCMAKE_CONFIGURATION_TYPES=" + p.config);
    if (*p.compiler->toolset && p.generator->multiConfig) configure.insert(configure.begin() + 7, {"-T", p.compiler->toolset});
    else if (*p.compiler->cxxCompiler) {
        configure.push_back(std::string("-DCMAKE_C_COMPILER=") + p.compiler->cCompiler);
        configure.push_back(std::string("-DCMAKE_CXX_COMPILER=") + p.compiler->cxxCompiler);
    }
    // The libraries this editor's build already downloaded: no downloads (and works offline).
    std::error_code ec;
    for (std::string_view deps = ENGINE_DEP_SOURCES; !deps.empty();) { // "RAYLIB=/path|IMGUI=/path"
        const size_t semi = std::min(deps.find('|'), deps.size());
        const std::string_view entry = deps.substr(0, semi);
        deps.remove_prefix(std::min(semi + 1, deps.size()));
        const size_t eq = entry.find('=');
        if (eq != std::string_view::npos && fs::is_directory(fs::path(std::string(entry.substr(eq + 1))), ec))
            configure.push_back("-DFETCHCONTENT_SOURCE_DIR_" + std::string(entry.substr(0, eq)) + "=" + std::string(entry.substr(eq + 1)));
    }
    p.commands.push_back(std::move(configure));
    p.commands.push_back({p.cmake, "--build", eng::utf8(p.build), "--target", "dist", "--config", p.config, "--parallel"});
    return p;
}

std::optional<float> buildProgress(std::string_view line) {
    if (line.starts_with('[')) {
        const size_t slash = line.find('/'), close = line.find(']');
        if (slash != std::string_view::npos && close != std::string_view::npos && slash < close) { // Ninja: [12/160]
            const float done = std::strtof(std::string(line.substr(1, slash - 1)).c_str(), nullptr);
            const float total = std::strtof(std::string(line.substr(slash + 1, close - slash - 1)).c_str(), nullptr);
            if (total > 0) return std::clamp(done / total, 0.0f, 1.0f);
        }
        if (const size_t pct = line.find("%]"); pct != std::string_view::npos && pct < 6) // Makefiles: [ 45%]
            return std::clamp(std::strtof(std::string(line.substr(1, pct - 1)).c_str(), nullptr) / 100.0f, 0.0f, 1.0f);
    }
    return std::nullopt;
}

void Packager::start(PackagePlan plan, std::string gameName) {
    cancel();
    plan_ = std::move(plan);
    game_ = std::move(gameName);
    log_.clear();
    result_.clear();
    step_ = 0;
    progress_ = -1.0f;
    started_ = now();
    finished_ = 0;
    std::error_code ec;
    fs::create_directories(plan_.build, ec);
    runStep();
}

void Packager::runStep() {
    state_ = step_ == 0 ? State::Configuring : State::Building;
    const auto& cmd = plan_.commands[step_];
    std::string line = ">";
    for (const std::string& a : cmd) line += " " + (a.find(' ') == std::string::npos ? a : "\"" + a + "\"");
    log_.push_back(line);
    process_ = std::make_unique<Process>();
    std::string error;
    if (!process_->start(cmd, plan_.build, &error)) fail(error + ". Is CMake's path right?");
}

void Packager::fail(std::string why) {
    log_.push_back("Packaging failed: " + why);
    state_ = State::Failed;
    finished_ = now();
}

void Packager::update() {
    if (!busy() || !process_) return;
    for (std::string& l : process_->takeLines()) {
        if (const auto p = buildProgress(l); p && state_ == State::Building) progress_ = *p;
        log_.push_back(std::move(l));
    }
    if (process_->running()) return;
    for (std::string& l : process_->takeLines()) log_.push_back(std::move(l));
    const int code = process_->exitCode().value_or(-1);
    process_.reset();
    if (code != 0) return fail((step_ == 0 ? "CMake couldn't configure the build" : "the build failed") + std::string(" (exit code ") +
                               std::to_string(code) + "): see the lines above");
    if (++step_ < plan_.commands.size()) return runStep();

    // Copy the packaged folder out of the build.
    state_ = State::Copying;
    const fs::path from = plan_.build / "dist" / gameId(game_), to = plan_.output / gameId(game_);
    std::error_code ec;
    fs::remove_all(to, ec);
    fs::create_directories(plan_.output, ec);
    fs::copy(from, to, fs::copy_options::recursive, ec);
    if (ec) return fail("couldn't copy " + eng::utf8(from) + " to " + eng::utf8(to) + ": " + ec.message());
    result_ = to;
    progress_ = 1.0f;
    state_ = State::Done;
    finished_ = now();
    log_.push_back("Packaged " + game_ + " in " + eng::utf8(to));
}

void Packager::cancel() {
    if (!busy()) return;
    if (process_) process_->kill();
    process_.reset();
    log_.push_back("Cancelled.");
    state_ = State::Cancelled;
    finished_ = now();
}

double Packager::seconds() const noexcept { return (finished_ > 0 ? finished_ : (busy() ? now() : started_)) - started_; }

} // namespace editor
