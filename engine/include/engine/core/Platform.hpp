#pragma once
#include <filesystem>
#include <string>

/// The few things that differ between Windows, macOS and Linux, in one place.
namespace eng::platform {

/// Per-user settings (editor layouts, style): %APPDATA%, ~/Library/Application Support, or
/// $XDG_CONFIG_HOME / ~/.config.
[[nodiscard]] std::filesystem::path configDir();
/// Per-user data (game saves): %APPDATA%, ~/Library/Application Support, or $XDG_DATA_HOME /
/// ~/.local/share.
[[nodiscard]] std::filesystem::path dataDir();
/// Logs and other state: %LOCALAPPDATA%, ~/Library/Logs, or $XDG_STATE_HOME / ~/.local/state.
[[nodiscard]] std::filesystem::path stateDir();

/// `path` quoted for the shell launchDetached uses.
[[nodiscard]] std::string shellQuote(const std::string& path);
/// Starts `command` (a shell command line) without waiting for it. False if it couldn't start.
bool launchDetached(const std::string& command);

} // namespace eng::platform

namespace eng {

/// A path as UTF-8 text, for logs, ImGui and other char* APIs: path::c_str() is wchar_t* on Windows.
[[nodiscard]] inline std::string utf8(const std::filesystem::path& p) {
    const auto s = p.u8string();
    return {s.begin(), s.end()};
}

/// A path from UTF-8 text: path(std::string) uses the ANSI code page on Windows.
[[nodiscard]] inline std::filesystem::path fromUtf8(std::string_view s) {
    return std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size());
}

/// utf8() with '/' separators on every OS: the form keys and saved paths use.
[[nodiscard]] inline std::string utf8Generic(const std::filesystem::path& p) {
    const auto s = p.generic_u8string();
    return {s.begin(), s.end()};
}

} // namespace eng
