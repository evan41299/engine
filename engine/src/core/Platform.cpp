#include "engine/core/Platform.hpp"

#include <cstdlib>

namespace eng::platform {

namespace {

std::filesystem::path env(const char* name) {
    const char* v = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read at startup
    return v && *v ? std::filesystem::path(v) : std::filesystem::path{};
}

/// XDG variable, else ~/<fallback>, else the temp folder.
std::filesystem::path xdg(const char* var, const char* fallback) {
    if (auto p = env(var); !p.empty()) return p;
    if (auto home = env("HOME"); !home.empty()) return home / fallback;
    return std::filesystem::temp_directory_path();
}

} // namespace

std::filesystem::path configDir() {
#if defined(_WIN32)
    if (auto p = env("APPDATA"); !p.empty()) return p;
    return std::filesystem::temp_directory_path();
#elif defined(__APPLE__)
    return xdg("XDG_CONFIG_HOME", "Library/Application Support");
#else
    return xdg("XDG_CONFIG_HOME", ".config");
#endif
}

std::filesystem::path dataDir() {
#if defined(_WIN32)
    return configDir(); // %APPDATA%: roams with the user, like saves should
#elif defined(__APPLE__)
    return xdg("XDG_DATA_HOME", "Library/Application Support");
#else
    return xdg("XDG_DATA_HOME", ".local/share");
#endif
}

std::filesystem::path stateDir() {
#if defined(_WIN32)
    if (auto p = env("LOCALAPPDATA"); !p.empty()) return p;
    return std::filesystem::temp_directory_path();
#elif defined(__APPLE__)
    return xdg("XDG_STATE_HOME", "Library/Logs");
#else
    return xdg("XDG_STATE_HOME", ".local/state");
#endif
}

std::string shellQuote(const std::string& path) {
#if defined(_WIN32)
    return "\"" + path + "\""; // Windows paths can't contain '"'
#else
    std::string quoted = "'";
    for (const char c : path) quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return quoted + "'";
#endif
}

bool launchDetached(const std::string& command) {
#if defined(_WIN32)
    return std::system(("start \"\" " + command).c_str()) == 0; // start returns at once; "" is the window title
#else
    return std::system((command + " >/dev/null 2>&1 &").c_str()) == 0;
#endif
}

} // namespace eng::platform
