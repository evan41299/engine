#pragma once
// The Web Edit's part of the Http plugin's server: the files it can see and the /edit mount.
//
//   GET  /edit/                          the page (content/web/index.html)
//   GET  /edit/api/files                 [{id, name, folder, kind, readOnly}]
//   GET  /edit/api/file?id=              {text, version, readOnly}
//   PUT  /edit/api/file?id=&version=     body: the text. 409 {version} if it changed since (version "new": create)
//   GET  /edit/api/versions?name=&file=&ids=  {versions: {id: version} of ids (the open tabs), list, poll, check, people}:
//                                       polled every `poll` ms; `list` changes when files come or go; says who's here
//   POST /edit/api/assist?id=&action=    body: {text, line, column, prefix}: check | complete | hover | signature (main thread)
//   GET|POST /edit/api/level/<action>    the level: tree, entity, set, add, remove, undo, redo (LevelEdit.hpp; main thread)
//
// Lines and columns are 0-based.
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <http/Server.hpp>

namespace webedit {

/// A folder the page can see: "project" (assets/) or "engine" (the engine's content/).
struct Root {
    std::string name;
    std::filesystem::path dir;
    bool readOnly = false;
};

struct File {
    std::string id;     ///< "project:scripts/player.swag"
    std::string name;   ///< "player.swag"
    std::string folder; ///< "project/scripts"
    std::string kind;   ///< "swag" or "shader"
    bool readOnly = false;
};

/// How hard the page works the editor: a phone polling a big project shouldn't cost frames.
struct Tuning {
    std::atomic<int> pollMs{3000};  ///< the page asks for changes and who's here this often (hidden tabs: 4x less)
    std::atomic<int> checkMs{1200}; ///< problems are checked this long after typing stops; 0: only on save
    std::atomic<int> rescanS{15};   ///< the file list is walked at most this often (saves through the page rescan at once)
};

/// The scripts and shaders under the roots. Safe from any thread.
class Files {
public:
    using List = std::shared_ptr<const std::vector<File>>;
    explicit Files(std::vector<Root> roots) : roots_(std::move(roots)) {}
    void setReadOnly(const std::string& root, bool readOnly);
    [[nodiscard]] bool readOnly(const std::string& root) const;

    /// The list, walked again only when older than tuning.rescanS (or after invalidate()). `stamp`: changes with it.
    [[nodiscard]] List files(unsigned* stamp = nullptr) const;
    void invalidate() noexcept { stale_ = true; }
    Tuning tuning;
    /// The file an id names: inside its root, a script or shader. `readOnly`: may it not be saved.
    [[nodiscard]] std::optional<std::filesystem::path> resolve(std::string_view id, bool* readOnly = nullptr) const;
    [[nodiscard]] static std::string version(const std::filesystem::path& file); ///< "" if it doesn't exist
    [[nodiscard]] static bool editable(const std::filesystem::path& file);       ///< a script or shader, by its extension

private:
    [[nodiscard]] std::vector<File> scan() const;
    mutable std::mutex mutex_;
    std::vector<Root> roots_;
    mutable List list_;
    mutable unsigned stamp_ = 0;
    mutable double scanned_ = 0;
    mutable std::atomic<bool> stale_{true};
};

/// On the main thread: an assist action for `file` (check, complete, hover, signature).
using Assist = std::function<nlohmann::json(const std::string& action, const std::filesystem::path& file, const nlohmann::json& request)>;

/// On the main thread: a level action with its arguments (the query's and the body's, and "name").
/// An answer with "status" is sent with that HTTP status.
using Level = std::function<nlohmann::json(const std::string& action, const nlohmann::json& args)>;

/// The /edit mount: the page from `webDir`, the API over `files`, assist and the level on the main thread.
[[nodiscard]] eng::http::Mount mount(std::shared_ptr<Files> files, std::filesystem::path webDir, Assist assist, Level level = {});

} // namespace webedit
