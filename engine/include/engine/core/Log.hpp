#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

/// Engine log. After init(), everything raylib logs (TraceLog, which the engine uses too) and
/// every Box3D assert goes to stderr, a log file and an in-memory list the editor shows. A crash
/// (segfault, abort, failed assert) appends a stack trace to the file before the process dies.
///
/// The previous run's file is kept as <name>.prev.log, so the log of a crash survives a restart.
namespace eng::log {

enum class Level : uint8_t { Debug, Info, Warning, Error };

struct Entry {
    Level level;
    std::string text;
};

/// ~/.local/state/<app>/<app>.log (XDG_STATE_HOME respected).
[[nodiscard]] std::filesystem::path defaultFile(std::string_view app);

/// Call first thing in main(), before the window opens. Safe to call once only.
void init(const std::filesystem::path& file);

[[nodiscard]] const std::filesystem::path& file();
/// Recent entries (bounded), oldest first. Thread-safe copy.
[[nodiscard]] std::vector<Entry> recent();
/// Increments whenever an entry is added: cheap change detection for UIs.
[[nodiscard]] uint64_t revision();
/// How many entries of `level` were logged since start (not bounded like recent()).
[[nodiscard]] uint64_t count(Level level);

/// While alive, also collects every message logged on this thread (raylib's included), e.g. a
/// shader compiler's errors from LoadShaderFromMemory. Captures nest.
class Capture {
public:
    Capture();
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;
    [[nodiscard]] const std::vector<std::string>& messages() const noexcept { return messages_; }

private:
    friend struct CaptureSink;
    std::vector<std::string> messages_;
    Capture* outer_;
};

} // namespace eng::log
