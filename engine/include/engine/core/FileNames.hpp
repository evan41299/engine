#pragma once
#include <cstddef>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

/// File names that work on every OS a project may be opened on. Windows is the strict one (reserved
/// characters and device names, no case sensitivity); Linux is the one that notices wrong case.
namespace eng::files {

/// Why `name` (one path component) can't exist on some OS, or "" if it's portable.
[[nodiscard]] std::string_view nameProblem(std::string_view name);

/// `rel` ('/'-separated, relative to `root`) spelled the way it is on disk: exact matches first, then
/// matches that differ only in ASCII case. "" if some component isn't there in any case.
[[nodiscard]] std::string onDiskSpelling(const std::filesystem::path& root, std::string_view rel);

/// Resolves project-relative paths the way they're spelled on disk, so a reference whose case is wrong
/// (unnoticed on Windows) still loads on Linux. Found spellings are cached; thread-safe.
class CaseFix {
public:
    /// root / rel, re-spelled to match the disk. The first time `rel` differs from the disk only in
    /// case, `misspelled` gets the disk spelling (to warn once); otherwise it's left alone.
    [[nodiscard]] std::filesystem::path resolve(const std::filesystem::path& root, std::string_view rel,
                                                std::string* misspelled = nullptr);
    void clear();

private:
    struct Hash : std::hash<std::string_view> { using is_transparent = void; };
    std::mutex mutex_;
    std::unordered_map<std::string, std::filesystem::path, Hash, std::equal_to<>> found_;
};

struct Issue {
    std::string path;    ///< relative to the audited root, '/'-separated
    std::string problem; ///< what goes wrong, and where
};

/// Every name under `root` that breaks on another OS: bad names, names that differ only in case
/// (one overwrites the other on Windows and macOS), and paths longer than `maxRelative` bytes
/// (Windows' 260-character limit leaves room for the project's own location).
[[nodiscard]] std::vector<Issue> audit(const std::filesystem::path& root, std::size_t maxRelative = 200);

} // namespace eng::files
