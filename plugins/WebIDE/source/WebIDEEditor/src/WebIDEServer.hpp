#pragma once
// The Web IDE's HTTP server: a browser page (content/web/index.html) for the project's Swag scripts and
// shaders. Files are read and written on the server's threads; anything that needs the editor
// (errors, completion, hover, parameter hints) is queued for the main thread (pump(), once a frame).
//
//   GET  /?t=<token>                      the page
//   GET  /api/files                       [{id, name, folder, kind, readOnly}]
//   GET  /api/file?id=                    {text, version}
//   PUT  /api/file?id=&version=           body: the text. 409 {version} if it changed since (version "new": create)
//   GET  /api/versions?name=&file=        {versions: {id: version}, people: [...]}: polled; says who's here
//   POST /api/assist?id=&action=          body: {text, line, column, prefix}: check | complete | hover | signature
//
// Every /api call needs the token (X-Token header, or ?t=), unless setRequireToken(false). Lines and columns are 0-based.
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

namespace httplib {
class Server;
}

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

/// Someone with the page open.
struct Person {
    std::string name, address, file;
    double seen = 0.0; ///< seconds since the server started
};

/// This computer's address on the local network ("192.168.1.20"), "" if none.
[[nodiscard]] std::string lanAddress();

class Server {
public:
    /// On the main thread: answers an assist action for `file` (check, complete, hover, signature).
    using Assist = std::function<nlohmann::json(const std::string& action, const std::filesystem::path& file, const nlohmann::json& request)>;

    Server(std::vector<Root> roots, std::filesystem::path webDir, Assist assist);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    /// Listens on `port`: on every network interface (`lan`), else this computer only.
    bool start(int port, bool lan, std::string* error = nullptr);
    void stop();
    [[nodiscard]] bool running() const noexcept { return running_; }
    [[nodiscard]] int port() const noexcept { return port_; }
    [[nodiscard]] std::string token() const;
    void newToken(); ///< the old link stops working
    /// Off: anyone who can reach the port may use it, no token (on by default).
    void setRequireToken(bool on) noexcept { requireToken_ = on; }
    [[nodiscard]] bool requireToken() const noexcept { return requireToken_; }

    /// Main thread, once a frame: runs what the server queued, and passes its notes on (`note`, e.g. to the console).
    void pump(const std::function<void(const std::string&)>& note = {});

    [[nodiscard]] std::vector<Person> people() const; ///< seen in the last 10 s
    [[nodiscard]] std::vector<std::string> recent() const; ///< "Ana saved project/scripts/door.swag", newest last

    // What the routes use (public for tests).
    [[nodiscard]] std::vector<File> files() const;
    [[nodiscard]] std::optional<std::filesystem::path> resolve(std::string_view id, bool* readOnly = nullptr) const;
    [[nodiscard]] static std::string version(const std::filesystem::path& file); ///< "" if it doesn't exist
    [[nodiscard]] static bool editable(const std::filesystem::path& file);       ///< a script or shader by its extension

private:
    nlohmann::json onMain(std::function<nlohmann::json()> f);
    void note(std::string text);
    void routes();
    [[nodiscard]] double now() const;

    std::vector<Root> roots_;
    std::filesystem::path webDir_;
    Assist assist_;
    std::unique_ptr<httplib::Server> http_;
    std::thread thread_;
    std::atomic<bool> running_{false}, listening_{false}, requireToken_{true};
    int port_ = 0;
    std::string token_;

    mutable std::mutex mutex_; // jobs_, notes_, people_, recent_
    std::deque<std::function<void()>> jobs_;
    std::vector<std::string> notes_, recent_;
    std::vector<Person> people_;
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
};

} // namespace webide
