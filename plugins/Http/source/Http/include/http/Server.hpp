#pragma once
// The Http plugin: one HTTP server for the local network that other plugins mount pages and APIs on
// (the Web Edit at /ide, a phone controller at /pad...). One port, one secret token, one QR code.
//
//     http::server().mount({"/pad", "Controller", "Your phone as a gamepad", [](const http::Request& req, http::Response& res) {
//         if (req.path == "/") return res.page(myHtml);                 // /pad/
//         if (req.path == "/api/press") return res.json(http::server().onMain([&] { ... return nlohmann::json{}; }));
//         res.notFound();
//     }});
//
// Handlers run on the server's threads: touch the scene or scripts only inside onMain(), which runs on
// the main thread (pump(): the editor and the game call it once a frame) and waits for the answer.
// Every request needs the token (?t= or an X-Token header), unless setRequireToken(false). "/" lists
// the mounts. No TLS: plain HTTP, for a LAN; don't expose the port to the internet.
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

namespace eng::http {

struct Request {
    std::string method;  ///< "GET", "PUT", "POST", "DELETE"
    std::string path;    ///< after the mount's prefix: "/" for the mount itself, "/api/files"...
    std::string body;
    std::string remote;  ///< the caller's address
    std::multimap<std::string, std::string> params, headers;
    [[nodiscard]] std::string param(const std::string& name) const;
    [[nodiscard]] std::string header(const std::string& name) const;
};

struct Response {
    int status = 200;
    std::string body, type = "text/plain";
    std::vector<std::pair<std::string, std::string>> headers;
    void json(const nlohmann::json& j, int code = 200);
    void text(std::string s, std::string contentType = "text/plain; charset=utf-8", int code = 200);
    void page(std::string html); ///< an HTML page (no caching: edits show on reload)
    void error(int code, const std::string& message) { json({{"error", message}}, code); }
    void notFound() { error(404, "Not found"); }
};

using Handler = std::function<void(const Request&, Response&)>;

/// A plugin's part of the server: everything under `prefix`.
struct Mount {
    std::string prefix;      ///< "/ide": its page is /ide/, its calls /ide/...
    std::string title;       ///< "Web Edit": on the home page and in the editor's window ("": not listed, e.g. a redirect)
    std::string description; ///< one line under it
    Handler handle;
    std::function<void()> panel = {}; ///< optional: its own settings in the editor's Web Server window (ImGui)
    bool needsHttps = false;          ///< its page uses what browsers only allow over HTTPS (phone sensors): the window offers to switch
};

/// Someone using a mount (it says so: seen()).
struct Person {
    std::string name, address, where;
    double seen = 0.0; ///< seconds since the server was made
};

/// How much the server holds on to. The defaults suit a few people on phones; a heavier use (many
/// players on a party game, uploads) raises them. Applied at the next start().
struct Limits {
    int threads = 2;           ///< always running (a request, or a kept-alive connection, holds one)
    int maxThreads = 16;       ///< more start under load and stop again after a while idle
    int keepAliveSeconds = 3;  ///< a connection with nothing to say is closed after this
    int maxBodyMB = 32;        ///< bigger requests are refused
};

class Server {
public:
    Server();
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    void mount(Mount m); ///< replaces one with the same prefix; works while running
    void unmount(const std::string& prefix);
    [[nodiscard]] std::vector<Mount> mounts() const;

    /// Listens on `port`: on every network interface (`lan`), else this computer only.
    bool start(int port, bool lan, std::string* error = nullptr);
    void setLimits(const Limits& limits);   ///< takes effect at the next start()
    /// HTTPS (Mbed TLS) with a self-signed certificate made for this machine (kept in certDir(), remade
    /// when its network address changes). Phones warn once ("not private": continue). Next start().
    void setHttps(bool on) noexcept { https_ = on; }
    [[nodiscard]] bool https() const noexcept { return https_; }             ///< asked for
    [[nodiscard]] bool serving_https() const noexcept { return running_ && servingHttps_; }
    [[nodiscard]] static bool httpsAvailable() noexcept;                     ///< built with it (ENGINE_HTTP_TLS)
    void setCertDir(std::filesystem::path dir);
    [[nodiscard]] std::filesystem::path certDir() const;
    [[nodiscard]] bool anyNeedsHttps() const;                               ///< a mount wants it
    [[nodiscard]] Limits limits() const;
    void stop();
    [[nodiscard]] bool running() const noexcept { return running_; }
    [[nodiscard]] int port() const noexcept { return port_; }
    [[nodiscard]] bool lan() const noexcept { return lan_; }

    [[nodiscard]] std::string token() const;
    void newToken(); ///< links with the old one stop working
    void setRequireToken(bool on) noexcept { requireToken_ = on; }
    [[nodiscard]] bool requireToken() const noexcept { return requireToken_; }
    /// The address to give people for `prefix` ("http://192.168.1.20:8079/ide/?t=..."): the network
    /// address when listening on the LAN, else localhost.
    [[nodiscard]] std::string url(const std::string& prefix = "/", bool network = true) const;

    /// Handlers: runs `f` on the main thread (next pump()) and returns its answer; after `timeout`, an
    /// {"error"} saying the editor or game is busy.
    nlohmann::json onMain(std::function<nlohmann::json()> f, std::chrono::milliseconds timeout = std::chrono::seconds(4));
    /// Main thread, once a frame: runs what handlers queued and hands their notes to `note` (the console).
    void pump(const std::function<void(const std::string&)>& note = {});
    void note(std::string text);                  ///< "Ana saved scripts/door.swag": the console, the window's Recent
    void seen(const std::string& name, const std::string& address, const std::string& where);
    [[nodiscard]] std::vector<Person> people() const;     ///< seen in the last 10 s
    [[nodiscard]] std::vector<std::string> recent() const; ///< notes, newest last

private:
    void dispatch(const Request& req, Response& res);
    [[nodiscard]] double now() const;

    struct Impl;
    std::unique_ptr<Impl> impl_; // httplib (its headers stay in Server.cpp)
    std::thread thread_;
    std::atomic<bool> running_{false}, listening_{false}, requireToken_{true}, pending_{false}, https_{false}, servingHttps_{false};
    std::filesystem::path certDir_;
    int port_ = 0;
    Limits limits_;
    bool lan_ = false;

    mutable std::mutex mutex_;
    std::string token_;
    std::vector<Mount> mounts_;
    std::vector<std::function<void()>> jobs_;
    std::vector<std::string> notes_, recent_;
    std::vector<Person> people_;
    std::chrono::steady_clock::time_point made_ = std::chrono::steady_clock::now();
};

/// The one the plugins share.
[[nodiscard]] Server& server();

/// This computer's address on the local network ("192.168.1.20"), "" if none.
[[nodiscard]] std::string lanAddress();

} // namespace eng::http
