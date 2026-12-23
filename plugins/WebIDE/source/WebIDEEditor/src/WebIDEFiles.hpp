#pragma once
// The Web IDE's part of the Http plugin's server: the files it can see and the /ide mount.
//
//   GET  /ide/                          the page (content/web/index.html)
//   GET  /ide/api/files                 [{id, name, folder, kind, readOnly}]
//   GET  /ide/api/file?id=              {text, version, readOnly}
//   PUT  /ide/api/file?id=&version=     body: the text. 409 {version} if it changed since (version "new": create)
//   GET  /ide/api/versions?name=&file=  {versions: {id: version}, people: [...]}: polled; says who's here
//   POST /ide/api/assist?id=&action=    body: {text, line, column, prefix}: check | complete | hover | signature (main thread)
//
// Lines and columns are 0-based.
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <http/Server.hpp>

namespace webide {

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

/// The scripts and shaders under the roots. Safe from any thread.
class Files {
public:
    explicit Files(std::vector<Root> roots) : roots_(std::move(roots)) {}
    void setReadOnly(const std::string& root, bool readOnly);
    [[nodiscard]] bool readOnly(const std::string& root) const;

    [[nodiscard]] std::vector<File> files() const;
    /// The file an id names: inside its root, a script or shader. `readOnly`: may it not be saved.
    [[nodiscard]] std::optional<std::filesystem::path> resolve(std::string_view id, bool* readOnly = nullptr) const;
    [[nodiscard]] static std::string version(const std::filesystem::path& file); ///< "" if it doesn't exist
    [[nodiscard]] static bool editable(const std::filesystem::path& file);       ///< a script or shader, by its extension

private:
    mutable std::mutex mutex_;
    std::vector<Root> roots_;
};

/// On the main thread: an assist action for `file` (check, complete, hover, signature).
using Assist = std::function<nlohmann::json(const std::string& action, const std::filesystem::path& file, const nlohmann::json& request)>;

/// The /ide mount: the page from `webDir`, the API over `files`, assist on the main thread.
[[nodiscard]] eng::http::Mount mount(std::shared_ptr<Files> files, std::filesystem::path webDir, Assist assist);

} // namespace webide
